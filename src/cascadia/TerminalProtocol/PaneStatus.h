// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <optional>
#include <winrt/Microsoft.Terminal.Protocol.h>
#include "../TerminalConnection/SessionProcess.h"

namespace Microsoft::Terminal::Protocol::PaneStatus
{
    using Status = winrt::Microsoft::Terminal::Protocol::ProcessStatus;

    // Preserve the legacy connection-based projection even if the root has
    // already exited. No control and a control without a connection differ.
    inline Status Project(const winrt::guid sessionId, const std::optional<winrt::Microsoft::Terminal::TerminalConnection::SessionProcess>& process)
    {
        Status result{};
        result.SessionId = sessionId;
        if (!process)
        {
            result.State = L"unknown";
            return result;
        }

        const auto connected = process->state == winrt::Microsoft::Terminal::TerminalConnection::ConnectionState::Connected;
        result.State = connected ? L"running" : L"exited";
        result.Pid = process->root.pid;
        if (!connected && process->root.hasExitCode && process->root.exitCode != STILL_ACTIVE)
        {
            result.ExitCode = static_cast<int32_t>(process->root.exitCode);
            result.HasExitCode = true;
        }
        return result;
    }
}
