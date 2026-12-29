// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../TerminalProtocol/PaneEvents.h"
#include <mutex>
#include <winrt/TerminalApp.h>
#include <winrt/Windows.UI.Core.h>

namespace Microsoft::Terminal::Protocol
{
    // The synchronous directory visit borrows the page. A dispatcher callback
    // owns its selected page and message, never a reference to the visitor or
    // a lookup of whatever tab/window happens to be current on delivery.
    class ProtocolPageEvents final : public PaneEventTarget
    {
    public:
        explicit ProtocolPageEvents(const winrt::TerminalApp::TerminalPage& page) noexcept :
            _page{ page } {}

        void Observe(const Publish& publish) const override
        {
            // Subscribe, window insertion and XAML readiness can race. Key the
            // one process-wide VT bridge by weak page identity, not by a host
            // address or a reusable window number. Never pin closed pages.
            static std::mutex mutex;
            static std::vector<winrt::weak_ref<winrt::TerminalApp::TerminalPage>> registered;
            std::lock_guard guard{ mutex };
            std::erase_if(registered, [](const auto& entry) { return !entry.get(); });
            if (std::ranges::any_of(registered, [&](const auto& entry) { return entry.get() == _page; }))
            {
                return;
            }
            registered.emplace_back(winrt::make_weak(_page));
            auto rollback = wil::scope_exit([&]() noexcept { registered.pop_back(); });
            _page.ProtocolVtSequenceReceived([publish](auto&&, const winrt::hstring& json) {
                publish(winrt::to_string(json));
            });
            rollback.release();
        }

        void Post(const Message& message) const override
        {
            if (const auto dispatcher = _page.Dispatcher())
            {
                dispatcher.RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Normal, [page = _page, message] {
                    try
                    {
                        _deliver(page, message);
                    }
                    catch (...)
                    {
                        // A page may have shut down since the asynchronous post.
                        if (message.route == Route::AgentContextMenu)
                        {
                            LOG_CAUGHT_EXCEPTION();
                        }
                    }
                });
            }
        }

    private:
        const winrt::TerminalApp::TerminalPage& _page;

        static void _deliver(const winrt::TerminalApp::TerminalPage& page, const Message& message)
        {
            const auto& json = message.json;
            switch (message.route)
            {
            case Route::AutofixState:
                page.OnAutofixStateChanged(json);
                break;
            case Route::AgentStatus:
                page.OnAgentStatusChanged(json);
                break;
            case Route::AgentAvailability:
                page.OnAgentAvailabilityChanged(json);
                break;
            case Route::AgentSwitch:
                page.OnAgentSwitchRequested(json);
                break;
            case Route::CloseAgentPane:
                page.OnCloseAgentPaneRequested(json);
                break;
            case Route::DefaultPaste:
                page.OnDefaultPasteRequested(json);
                break;
            case Route::AgentContextMenu:
                page.OnAgentContextMenuRequested(json);
                break;
            case Route::AgentState:
                page.OnAgentStateChanged(json);
                break;
            case Route::ResumeInNewAgentTab:
                page.OnResumeInNewAgentTabRequested(json);
                break;
            case Route::PaneAgentSession:
                if (const auto root = message.hook.rootIfLive ? message.hook.rootIfLive() : 0)
                {
                    page.OnVerifiedNativeHook(json, message.hook.paneId, root);
                }
                else
                {
                    page.OnPaneAgentSessionChanged(json);
                }
                break;
            case Route::AgentChipTarget:
                page.OnAgentChipTargetChanged(json);
                break;
            case Route::RestartAgentStack:
                page.OnRestartAgentStackRequested(json);
                break;
            case Route::AgentSessionsRetired:
                page.OnAgentSessionsRetired(json);
                break;
            case Route::SessionRegistryChanged:
                page.OnSessionRegistryChanged(json);
                break;
            default:
                break; // Transport-only routes are never posted directly.
            }
        }
    };
}
