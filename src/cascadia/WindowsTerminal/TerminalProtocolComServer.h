// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <memory>
#include <mutex>
#include <string>

#include <wrl/implements.h>
#include <wrl/client.h>
#include <wil/resource.h>

#include "ITerminalProtocol.h"
#include "../TerminalProtocol/TerminalServices.h"

namespace Json
{
    class Value;
}

// Per-brand CLSIDs — same pattern as CTerminalHandoff. Reused unchanged from the
// previous WinRT/MBM server, so WT_COM_CLSID discovery on the client is identical.
#if defined(WT_BRANDING_RELEASE)
#define __CLSID_TerminalProtocolServer "A2E4F6B8-1C3D-4E5F-A6B7-C8D9E0F1A2B3"
#elif defined(WT_BRANDING_PREVIEW)
#define __CLSID_TerminalProtocolServer "B3F5A7C9-2D4E-4F6A-B7C8-D9E0F1A2B3C4"
#elif defined(WT_BRANDING_CANARY)
#define __CLSID_TerminalProtocolServer "C4A6B8D0-3E5F-4A7B-C8D9-E0F1A2B3C4D5"
#else
#define __CLSID_TerminalProtocolServer "D5B7C9E1-4F6A-4B8C-D9E0-F1A2B3C4D5E6"
#endif

// Classic-COM server for ITerminalProtocol. Marshaled by the OpenConsoleProxy
// proxy/stub (NOT WinRT Metadata-Based Marshaling), so activation/marshaling
// never goes through the combase WinRT activation catalog
// (CWinRTActivationStoreCatalog) implicated in the 0xc0000005 / 0x80010105
// failures. Complex results cross the wire as JSON (BSTR); the installed
// in-process services route queries, commands and UI event delivery.
struct __declspec(uuid(__CLSID_TerminalProtocolServer))
TerminalProtocolComServer : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::RuntimeClassType::ClassicCom>, ITerminalProtocol, ITerminalProtocolNativeAgent>
{
    ~TerminalProtocolComServer();

    // ── ITerminalProtocol ──
    STDMETHODIMP Authenticate(BSTR token, BSTR* resultJson) override;
    STDMETHODIMP GetCapabilities(BSTR* json) override;
    STDMETHODIMP GetActivePane(BSTR* json) override;
    STDMETHODIMP ListWindows(BSTR* json) override;
    STDMETHODIMP ListTabs(unsigned __int64 windowIdFilter, BSTR* json) override;
    STDMETHODIMP ListPanes(unsigned __int64 windowIdFilter, unsigned long tabIdFilter, BSTR* json) override;
    STDMETHODIMP ReadPaneOutput(GUID sessionId, BSTR source, long maxLines, BSTR* json) override;
    STDMETHODIMP GetProcessStatus(GUID sessionId, BSTR* json) override;
    STDMETHODIMP GetSessionVariable(GUID sessionId, BSTR name, BSTR* json) override;
    STDMETHODIMP GetSettings(BSTR* json) override;
    STDMETHODIMP CreateTab(unsigned __int64 windowId, BSTR profile, BSTR commandline, BSTR title, BSTR startingDirectory, boolean suppressAppTitle, boolean background, BSTR* json) override;
    STDMETHODIMP SplitPane(GUID sessionId, BSTR direction, float size, BSTR profile, BSTR commandline, boolean background, BSTR* json) override;
    STDMETHODIMP ClosePane(GUID sessionId) override;
    STDMETHODIMP SendInput(GUID sessionId, BSTR text) override;
    STDMETHODIMP FocusPane(GUID sessionId) override;
    STDMETHODIMP SetSessionVariable(GUID sessionId, BSTR name, BSTR value) override;
    STDMETHODIMP Subscribe(ITerminalProtocolEventSink* sink) override;
    STDMETHODIMP Unsubscribe() override;
    STDMETHODIMP SendEvent(BSTR eventJson) override;
    STDMETHODIMP GetPaneContext(GUID sourceSessionId, boolean hasExplicitSource, long maxLines, long maxCharacters, BSTR* json) override;
    STDMETHODIMP ListProfiles(BSTR* json) override;
    STDMETHODIMP CreateAgentCliTab(unsigned __int64 windowId, BSTR profile, BSTR commandline, BSTR title, BSTR startingDirectory, boolean suppressAppTitle, boolean background, BSTR providerId, BSTR* json) override;
    STDMETHODIMP SplitAgentCliPane(GUID sessionId, BSTR direction, float size, BSTR profile, BSTR commandline, boolean background, BSTR providerId, BSTR* json) override;
    STDMETHODIMP CreateNativeProfileResumeTab(unsigned __int64 windowId, BSTR eventJson, BSTR* json) override;

    // Static setup — must be called before s_StartListening().
    static void s_InstallServices(Microsoft::Terminal::Protocol::PaneDirectory panes, Microsoft::Terminal::Protocol::PaneEvents::Track track);

    static HRESULT s_StartListening();
    [[nodiscard]] static HRESULT s_StopHookListening() noexcept;
    static HRESULT s_StopListening();

    // Retry VT registration on window insertion and UI readiness.
    static void s_OnWindowAdded();

    // Deliver an event to all connected COM clients.
    static void s_NotifyEventToComClients(const std::string& eventJson);

private:
    HRESULT _CreateTab(unsigned __int64 windowId, BSTR profile, BSTR commandline, BSTR title, BSTR startingDirectory, boolean suppressAppTitle, boolean background, const winrt::hstring& nativeAgentProviderId, BSTR* json);
    HRESULT _SplitPane(GUID sessionId, BSTR direction, float size, BSTR profile, BSTR commandline, boolean background, const winrt::hstring& nativeAgentProviderId, BSTR* json);
    // ── Per-subscriber asynchronous event delivery (issue #239) ──
    //
    // Each connected client (= one instance) owns a bounded FIFO queue drained
    // by a dedicated MTA worker thread. The subscriptions service only
    // enqueues, from either the UI/STA or a COM MTA producer. The
    // worker resolves the agile sink reference and makes the SYNCHRONOUS
    // cross-process OnEvent call on its own thread — so a slow or blocked
    // subscriber (e.g. wtcli's stdout pipe full because wta isn't draining it)
    // can no longer stall the terminal UI thread, and subscribers are isolated
    // from one another (one stuck client only backs up its own bounded queue).
    //
    // The queue + sink live in a ref-counted _DeliveryState shared between the
    // instance and a DETACHED worker thread. Teardown (Unsubscribe/destructor)
    // only signals stop() and drops the instance's reference — it NEVER joins.
    // This is deliberate: joining could deadlock if a subscriber re-enters the
    // server (e.g. calls Unsubscribe) from inside its own OnEvent handler, and
    // would otherwise block on a stuck OnEvent. The detached worker holds its
    // own reference, touches only the shared state (never `this`), and frees the
    // state when it returns — so the COM object can be destroyed immediately.
    //
    // The bounded-queue / back-pressure / subscribe-gate logic lives in the
    // dependency-free Microsoft::Terminal::BoundedDispatchQueue (unit-tested in
    // ut_app); only the COM resolve + OnEvent + thread shell lives here.
    struct _DeliveryState
    {
        const Microsoft::Terminal::Protocol::EventSubscriptions::Listener queue{ Microsoft::Terminal::Protocol::EventSubscriptions::CreateListener() };
        std::mutex mutex; // guards sinkRef + workerStarted
        Microsoft::WRL::ComPtr<IAgileReference> sinkRef;
        bool workerStarted{ false };
    };

    std::mutex _deliveryMutex; // serializes subscription and retirement of this client's queue
    std::shared_ptr<_DeliveryState> _delivery{ std::make_shared<_DeliveryState>() };

    void _retireDelivery(std::shared_ptr<_DeliveryState> replacement) noexcept;
    static void _runDeliveryWorker(std::shared_ptr<_DeliveryState> state);

    struct NativeHookOrigin
    {
        wil::unique_handle root;
        wil::unique_handle agent;
    };
    static std::shared_ptr<NativeHookOrigin> _verifyNativeHookOrigin(const Json::Value& params) noexcept;

    static Microsoft::Terminal::Protocol::TerminalServices s_services;
};
