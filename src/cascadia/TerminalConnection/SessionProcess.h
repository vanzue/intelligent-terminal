// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <winrt/Microsoft.Terminal.TerminalConnection.h>

namespace winrt::Microsoft::Terminal::TerminalConnection
{
    // Private, in-process observation. A borrowed RootProcessHandle can be
    // retired by the reader thread before the caller even queries its PID.
    // Sample under the connection's lock and return only values across DLLs.
    struct RootProcessInfo
    {
        DWORD pid{};
        DWORD exitCode{};
        BOOL hasExitCode{};
    };

    struct __declspec(uuid("918af7d9-1e07-4183-bf1b-54a5ca1c3be4")) IConptyProcess : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetRootProcessInfo(RootProcessInfo* info) noexcept = 0;
    };

    // A root may have exited while another client still owns the stream.
    // Neither observation substitutes for the terminal's finalization barrier.
    struct SessionProcess
    {
        ConnectionState state{ ConnectionState::Closed };
        RootProcessInfo root{};

        static SessionProcess Read(const ITerminalConnection& connection)
        {
            SessionProcess result;
            if (connection)
            {
                result.state = connection.State();
                if (const auto process = connection.try_as<IConptyProcess>())
                {
                    check_hresult(process->GetRootProcessInfo(&result.root));
                }
            }
            return result;
        }
    };
}
