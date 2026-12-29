// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <functional>
#include <optional>
#include <winrt/Microsoft.Terminal.Protocol.h>
#include "../TerminalConnection/SessionProcess.h"

namespace Microsoft::Terminal::Protocol::PaneStatus
{
    using Status = winrt::Microsoft::Terminal::Protocol::ProcessStatus;
    using Source = std::function<Status(winrt::guid)>;

    // Only the GUI adapter can establish legacy pane membership. In particular
    // an empty lookup must never be retried against a managed session registry.
    inline HRESULT Query(const Source& source, const winrt::guid sessionId, Status& result)
    {
        result = {};
        if (!source)
        {
            return E_NOT_VALID_STATE;
        }
        auto status = source(sessionId);
        if (status.SessionId == winrt::guid{} || status.SessionId != sessionId)
        {
            return E_FAIL;
        }
        result = std::move(status);
        return S_OK;
    }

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
