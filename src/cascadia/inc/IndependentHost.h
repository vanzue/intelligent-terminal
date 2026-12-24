// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace Microsoft::Terminal
{
    // Private dispatcher-only boundary between WindowEmperor and the projected
    // ContentManager. No command, session access or executable crosses it.
    struct __declspec(uuid("a6d7655a-84f4-4c53-9c35-1c7a3ad1a2cf")) IIndependentHost : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE EnablePreview() noexcept = 0;
        virtual HRESULT STDMETHODCALLTYPE HasIndependentLifetime() noexcept = 0; // S_OK or S_FALSE
        virtual HRESULT STDMETHODCALLTYPE BeginQuit() noexcept = 0; // S_FALSE if already pending
        virtual HRESULT STDMETHODCALLTYPE FinishQuit(BOOL confirmed) noexcept = 0;
        // Only S_OK authorizes leaving the message loop. An earlier check is
        // not authority to quit after a new window or reservation arrived.
        virtual HRESULT STDMETHODCALLTYPE TryCommitQuit() noexcept = 0;
    };
}
