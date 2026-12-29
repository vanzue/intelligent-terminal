// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "precomp.h"
#include "../TerminalProtocol/PaneStatus.h"

using namespace WEX::TestExecution;
namespace PaneStatus = Microsoft::Terminal::Protocol::PaneStatus;
using winrt::Microsoft::Terminal::TerminalConnection::ConnectionState;
using winrt::Microsoft::Terminal::TerminalConnection::SessionProcess;

namespace TerminalAppUnitTests
{
    class PaneStatusTests
    {
        TEST_CLASS(PaneStatusTests);
        TEST_METHOD(OnlyTheRequestedPaneCanAnswer);
        TEST_METHOD(ConnectionStateIsNotRootOrStreamCompletion);
        TEST_METHOD(AbsentExitCodeIsNotSuccess);
    };

    void PaneStatusTests::OnlyTheRequestedPaneCanAnswer()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        const winrt::guid other{ L"{0771c815-f421-42a1-a2c5-a381c07ce842}" };
        PaneStatus::Status result{};
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, PaneStatus::Query({}, id, result));
        unsigned calls{};
        PaneStatus::Status reply{};
        const PaneStatus::Source source = [&](const winrt::guid target) {
            ++calls;
            VERIFY_ARE_EQUAL(id, target);
            return reply;
        };
        VERIFY_ARE_EQUAL(E_FAIL, PaneStatus::Query(source, id, result));
        reply = PaneStatus::Project(other, SessionProcess{});
        VERIFY_ARE_EQUAL(E_FAIL, PaneStatus::Query(source, id, result));
        VERIFY_ARE_EQUAL(winrt::guid{}, result.SessionId);
        reply = PaneStatus::Project(id, std::nullopt);
        VERIFY_ARE_EQUAL(S_OK, PaneStatus::Query(source, id, result));
        VERIFY_ARE_EQUAL(id, result.SessionId);
        VERIFY_ARE_EQUAL(winrt::hstring{ L"unknown" }, result.State);
        VERIFY_ARE_EQUAL(3u, calls);
    }

    void PaneStatusTests::ConnectionStateIsNotRootOrStreamCompletion()
    {
        SessionProcess process{ ConnectionState::Connected, { 47, 37, TRUE } };
        const auto running = PaneStatus::Project({}, process);
        VERIFY_ARE_EQUAL(winrt::hstring{ L"running" }, running.State);
        VERIFY_ARE_EQUAL(47u, running.Pid);
        VERIFY_IS_FALSE(running.HasExitCode);

        for (const auto state : { ConnectionState::NotConnected, ConnectionState::Connecting, ConnectionState::Closing, ConnectionState::Closed, ConnectionState::Failed })
        {
            process.state = state;
            const auto exited = PaneStatus::Project({}, process);
            VERIFY_ARE_EQUAL(winrt::hstring{ L"exited" }, exited.State);
            VERIFY_IS_TRUE(exited.HasExitCode);
            VERIFY_ARE_EQUAL(37, exited.ExitCode);
        }
    }

    void PaneStatusTests::AbsentExitCodeIsNotSuccess()
    {
        const auto missing = PaneStatus::Project({}, SessionProcess::Read(nullptr));
        VERIFY_ARE_EQUAL(winrt::hstring{ L"exited" }, missing.State);
        VERIFY_IS_FALSE(missing.HasExitCode);
        VERIFY_ARE_EQUAL(0u, missing.Pid);
        SessionProcess process{ ConnectionState::Closed, { 47, STILL_ACTIVE, TRUE } };
        VERIFY_IS_FALSE(PaneStatus::Project({}, process).HasExitCode);
        process.root.exitCode = 0;
        VERIFY_IS_TRUE(PaneStatus::Project({}, process).HasExitCode);
        process.root.exitCode = 0xffffffff;
        VERIFY_ARE_EQUAL(-1, PaneStatus::Project({}, process).ExitCode);
    }
}
