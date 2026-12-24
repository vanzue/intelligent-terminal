// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace winrt::Microsoft::Terminal::Control
{
    // Private, owner-serialized qualification path. S_OK means the grid was
    // resized and the ConPTY signal submitted, not acknowledged by the client.
    struct __declspec(uuid("5512ab67-cfe4-4669-9172-857824034c5b")) IHeadlessResize : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE ResizeGrid(uint32_t columns, uint32_t rows) noexcept = 0;
    };
}
