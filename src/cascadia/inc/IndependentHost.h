// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace Microsoft::Terminal
{
    // The host knows the original image and the owner of the handoff window.
    // Only S_OK is positive evidence. The tray is never a prerequisite.
    struct __declspec(uuid("fc68112c-8870-419a-a86f-294858a99e5a")) IIndependentRoute : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE CheckRoute() noexcept = 0;
    };

    // Private dispatcher-only boundary. The emergency UI is a presentation
    // of the owner's list, not a route to commands or a terminal view.
    struct __declspec(uuid("caf53a4a-1d8f-4939-a5cd-6c4a77094da0")) IIndependentHost : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE EnablePreview(IIndependentRoute* route) noexcept = 0;
        virtual HRESULT STDMETHODCALLTYPE NeedsRecoveryWindow() noexcept = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateRecoveryPanel(::IUnknown** panel) noexcept = 0;
        virtual HRESULT STDMETHODCALLTYPE HasIndependentLifetime() noexcept = 0; // S_OK or S_FALSE
        virtual HRESULT STDMETHODCALLTYPE BeginQuit() noexcept = 0; // S_FALSE if already pending
        virtual HRESULT STDMETHODCALLTYPE FinishQuit(BOOL confirmed) noexcept = 0;
        // Only S_OK authorizes leaving the message loop. An earlier check is
        // not authority to quit after a new window or reservation arrived.
        virtual HRESULT STDMETHODCALLTYPE TryCommitQuit() noexcept = 0;
    };
}
