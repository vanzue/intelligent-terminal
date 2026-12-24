// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace winrt::Microsoft::Terminal::TerminalConnection
{
    // Private in-process evidence, not a public WinRT contract. Only the parser
    // owner can promote a transport EOF to a complete output prefix.
    enum class DrainStatus : uint32_t
    {
        Pending,
        Unverified,
        TransportEof,
        Cancelling,
        DeadlineExpired,
        Cancelled,
        LaunchFailed,
        ReadFailed,
        WriteFailed,
        DeliveryFailed,
        DecodeFailed,
        TruncatedUtf8,
        TruncatedVt,
        Complete,
        SequenceLimitExceeded,
        HyperlinkLimitExceeded,
        PageStorageFailed,
        ImageStorageFailed,
        RowStorageFailed,
    };

    struct __declspec(uuid("0919f988-73ab-4ed0-b00f-fbcf5e1c8137")) IConptyDrain : ::IUnknown
    {
        virtual DrainStatus STDMETHODCALLTYPE TransportEnd() noexcept = 0;

        // Owner-only, serialized with Start and Close. A timed-out owner must
        // retain the connection and callbacks until join succeeds, then Close.
        virtual HRESULT STDMETHODCALLTYPE CancelAndWait(DWORD timeout) noexcept = 0;
    };
}
