// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ConptyDrain.h"

namespace winrt::Microsoft::Terminal::TerminalConnection::implementation
{
    // The next read overlaps publication of the previous decoded chunk. Keep
    // the buffer and OVERLAPPED alive through cancellation and completion.
    template<typename Accept, typename Publish>
    [[nodiscard]] DrainStatus ReadConptyOutput(HANDLE pipe, HANDLE readEvent, Accept&& accept, Publish&& publish, HANDLE stopEvent = nullptr) noexcept
    {
        OVERLAPPED overlapped{ .hEvent = readEvent };
        char buffer[128 * 1024];
        til::u8state decoder;
        std::wstring text;

        for (;;)
        {
            DWORD read{};
            auto error = ReadFile(pipe, buffer, sizeof(buffer), &read, &overlapped) ? ERROR_SUCCESS : GetLastError();

            // Even synchronous EOF belongs to the *next* read. Publish the
            // staged prefix exactly once before interpreting that result.
            const auto delivered = text.empty() || publish(std::wstring_view{ text });
            if (error == ERROR_IO_PENDING)
            {
                const HANDLE events[]{ readEvent, stopEvent };
                if (!delivered || (stopEvent && WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, INFINITE) != WAIT_OBJECT_0))
                {
                    CancelIoEx(pipe, &overlapped);
                }
                // Use the Win32 result so immediate and deferred disconnects
                // are classified against the same error codes.
                error = GetOverlappedResult(pipe, &overlapped, &read, TRUE) ? ERROR_SUCCESS : GetLastError();
            }
            if (!delivered)
            {
                return DrainStatus::DeliveryFailed;
            }
            if (error == ERROR_OPERATION_ABORTED || (stopEvent && WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0))
            {
                return DrainStatus::Cancelled;
            }
            if (error == ERROR_BROKEN_PIPE || (error == ERROR_SUCCESS && !read))
            {
                return decoder.have ? DrainStatus::TruncatedUtf8 : DrainStatus::TransportEof;
            }
            if (error != ERROR_SUCCESS)
            {
                return DrainStatus::ReadFailed;
            }
            const std::string_view bytes{ buffer, read };
            if (!accept(bytes))
            {
                return DrainStatus::Cancelled;
            }
            if (FAILED_LOG(til::u8u16(bytes, text, decoder)))
            {
                return DrainStatus::DecodeFailed;
            }
        }
    }
}
