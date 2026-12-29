// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "precomp.h"
#include "../TerminalProtocol/PaneStatus.h"
#include "../TerminalProtocol/PaneDirectory.h"

using namespace WEX::TestExecution;
namespace PaneStatus = Microsoft::Terminal::Protocol::PaneStatus;
using winrt::Microsoft::Terminal::TerminalConnection::ConnectionState;
using winrt::Microsoft::Terminal::TerminalConnection::SessionProcess;

namespace TerminalAppUnitTests
{
    using Directory = Microsoft::Terminal::Protocol::PaneDirectory;

    namespace
    {
        struct TestPage final : Directory::Reader
        {
            uint64_t window{};
            Directory::Tabs tabs;
            Directory::Panes panes;
            Directory::Output output{};
            Directory::Status status{};
            Directory::Variable variable{};
            mutable uint32_t windowsRead{}, tabsRead{}, panesRead{}, statusRead{}, outputsRead{}, variablesRead{};
            mutable uint32_t tabFilter{};
            mutable winrt::guid requested{};
            mutable winrt::hstring argument;
            mutable int32_t lines{};
            HRESULT error{ S_OK };

            uint64_t WindowId() const override
            {
                ++windowsRead;
                return window;
            }

            Directory::Tabs ListTabs() const override
            {
                ++tabsRead;
                THROW_IF_FAILED(error);
                return tabs;
            }

            Directory::Panes ListPanes(const uint32_t tabId) const override
            {
                ++panesRead;
                tabFilter = tabId;
                return panes;
            }

            Directory::Output ReadOutput(const winrt::guid id, const winrt::hstring& source, const int32_t maxLines) const override
            {
                ++outputsRead;
                requested = id;
                argument = source;
                lines = maxLines;
                THROW_IF_FAILED(error);
                return output;
            }

            Directory::Status ProcessStatus(const winrt::guid id) const override
            {
                ++statusRead;
                requested = id;
                return status;
            }

            Directory::Variable SessionVariable(const winrt::guid id, const winrt::hstring& name) const override
            {
                ++variablesRead;
                requested = id;
                argument = name;
                return variable;
            }
        };
    }

    class PaneStatusTests
    {
        TEST_CLASS(PaneStatusTests);
        TEST_METHOD(OnlyTheRequestedPaneCanAnswer);
        TEST_METHOD(DirectoryFiltersBeforeReading);
        TEST_METHOD(DirectoryWithoutAnyPages);
        TEST_METHOD(DirectoryReadsFreshPages);
        TEST_METHOD(DirectoryFailureIsNotAMiss);
        TEST_METHOD(ConnectionStateIsNotRootOrStreamCompletion);
        TEST_METHOD(AbsentExitCodeIsNotSuccess);
    };

    void PaneStatusTests::OnlyTheRequestedPaneCanAnswer()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        const winrt::guid other{ L"{0771c815-f421-42a1-a2c5-a381c07ce842}" };
        PaneStatus::Status result{};
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, Directory{}.GetProcessStatus(id, result));
        TestPage page;
        const Directory directory{ [&](const auto& visit) { visit(page); } };
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetProcessStatus(id, result));
        page.status = PaneStatus::Project(other, SessionProcess{});
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetProcessStatus(id, result));
        VERIFY_ARE_EQUAL(winrt::guid{}, result.SessionId);
        page.status = PaneStatus::Project(id, std::nullopt);
        VERIFY_ARE_EQUAL(S_OK, directory.GetProcessStatus(id, result));
        VERIFY_ARE_EQUAL(id, result.SessionId);
        VERIFY_ARE_EQUAL(winrt::hstring{ L"unknown" }, result.State);
        VERIFY_ARE_EQUAL(3u, page.statusRead);
        VERIFY_ARE_EQUAL(id, page.requested);
        VERIFY_ARE_EQUAL(0u, page.windowsRead);
    }

    void PaneStatusTests::DirectoryFiltersBeforeReading()
    {
        TestPage live, kept;
        live.window = 7;
        kept.window = (1ull << 33) + 7;
        live.tabs.resize(2);
        kept.tabs.resize(1);
        live.tabs[0].WindowId = 999;
        live.tabs[1].TabId = 1;
        kept.panes.resize(1);
        kept.panes[0].Title = L"kept";
        const Directory directory{ [&](const auto& visit) {
            if (!visit(live))
            {
                visit(kept);
            }
        } };
        Directory::Tabs tabs;
        VERIFY_ARE_EQUAL(S_OK, directory.ListTabs(0, tabs));
        VERIFY_ARE_EQUAL(3u, tabs.size());
        VERIFY_ARE_EQUAL(live.window, tabs.at(0).WindowId);
        VERIFY_ARE_EQUAL(1u, tabs.at(1).TabId);
        VERIFY_ARE_EQUAL(kept.window, tabs.at(2).WindowId);
        VERIFY_ARE_EQUAL(S_OK, directory.ListTabs(9, tabs));
        VERIFY_IS_TRUE(tabs.empty());
        VERIFY_ARE_EQUAL(1u, live.tabsRead);
        VERIFY_ARE_EQUAL(1u, kept.tabsRead);
        Directory::Panes panes;
        VERIFY_ARE_EQUAL(S_OK, directory.ListPanes(kept.window, 0, panes));
        VERIFY_ARE_EQUAL(0u, live.panesRead);
        VERIFY_ARE_EQUAL(0u, kept.tabFilter);
        VERIFY_ARE_EQUAL(1u, panes.size());
        VERIFY_ARE_EQUAL(kept.window, panes.at(0).WindowId);
        VERIFY_ARE_EQUAL(winrt::hstring{ L"kept" }, panes.at(0).Title);
        VERIFY_ARE_EQUAL(S_OK, directory.ListPanes(0, UINT32_MAX, panes));
        VERIFY_ARE_EQUAL(UINT32_MAX, live.tabFilter);
        VERIFY_ARE_EQUAL(UINT32_MAX, kept.tabFilter);
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, Directory{}.ListPanes(0, 0, panes));
        VERIFY_IS_TRUE(panes.empty());
    }

    void PaneStatusTests::DirectoryWithoutAnyPages()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        const Directory directory{ [](const auto&) {} };
        Directory::Tabs tabs(1);
        Directory::Panes panes(1);
        Directory::Status status{};
        Directory::Output output{};
        Directory::Variable variable{};
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, Directory{}.GetSessionVariable(id, {}, variable));
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, Directory{}.ReadPaneOutput(id, {}, 0, output));
        VERIFY_ARE_EQUAL(S_OK, directory.ListTabs(0, tabs));
        VERIFY_ARE_EQUAL(S_OK, directory.ListPanes(0, UINT32_MAX, panes));
        VERIFY_IS_TRUE(tabs.empty());
        VERIFY_IS_TRUE(panes.empty());
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetProcessStatus(id, status));
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetSessionVariable(id, L"key", variable));
        VERIFY_ARE_EQUAL(E_FAIL, directory.ReadPaneOutput(id, L"screen", 10, output));
    }

    void PaneStatusTests::DirectoryReadsFreshPages()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage live, kept;
        bool liveWindow{ true };
        const Directory directory{ [&](const auto& visit) {
            if (!liveWindow || !visit(live))
            {
                visit(kept);
            }
        } };
        live.output.SessionId = id;
        kept.output.SessionId = id;
        kept.output.Content = L"tail";
        kept.output.HasMarks = true;
        Directory::Output output{};
        VERIFY_ARE_EQUAL(S_OK, directory.ReadPaneOutput(id, {}, -1, output));
        VERIFY_IS_TRUE(output.Content.empty());
        VERIFY_ARE_EQUAL(winrt::hstring{ L"scrollback" }, live.argument);
        VERIFY_ARE_EQUAL(-1, live.lines);
        VERIFY_ARE_EQUAL(0u, kept.outputsRead);
        kept.variable.SessionId = id;
        kept.variable.Name = L"key";
        Directory::Variable variable{};
        VERIFY_ARE_EQUAL(S_OK, directory.GetSessionVariable(id, L"key", variable));
        VERIFY_IS_FALSE(variable.Exists);
        VERIFY_ARE_EQUAL(1u, live.variablesRead);
        VERIFY_ARE_EQUAL(winrt::hstring{ L"key" }, kept.argument);
        liveWindow = false;
        VERIFY_ARE_EQUAL(S_OK, directory.ReadPaneOutput(id, L"last_prompt", 42, output));
        VERIFY_ARE_EQUAL(winrt::hstring{ L"tail" }, output.Content);
        VERIFY_IS_TRUE(output.HasMarks);
        VERIFY_ARE_EQUAL(winrt::hstring{ L"last_prompt" }, kept.argument);
        VERIFY_ARE_EQUAL(42, kept.lines);
        VERIFY_ARE_EQUAL(1u, live.outputsRead);
        kept.variable.Exists = true;
        VERIFY_ARE_EQUAL(S_OK, directory.GetSessionVariable(id, L"key", variable));
        VERIFY_IS_TRUE(variable.Exists);
        VERIFY_IS_TRUE(variable.Value.empty());
        kept.variable = {};
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetSessionVariable(id, L"key", variable));
        VERIFY_ARE_EQUAL(winrt::guid{}, variable.SessionId);
    }

    void PaneStatusTests::DirectoryFailureIsNotAMiss()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage one, two;
        one.tabs.resize(1);
        two.error = E_ABORT;
        const Directory directory{ [&](const auto& visit) {
            if (!visit(one))
            {
                visit(two);
            }
        } };
        Directory::Tabs tabs(1);
        VERIFY_ARE_EQUAL(E_ABORT, directory.ListTabs(0, tabs));
        VERIFY_IS_TRUE(tabs.empty());
        Directory::Output output{};
        output.SessionId = id;
        one.error = E_UNEXPECTED;
        VERIFY_ARE_EQUAL(E_UNEXPECTED, directory.ReadPaneOutput(id, {}, 0, output));
        VERIFY_ARE_EQUAL(winrt::guid{}, output.SessionId);
        VERIFY_ARE_EQUAL(0u, two.outputsRead);
        one.error = S_OK;
        one.output.SessionId = winrt::guid{ L"{0771c815-f421-42a1-a2c5-a381c07ce842}" };
        VERIFY_ARE_EQUAL(E_FAIL, directory.ReadPaneOutput(id, {}, 0, output));
        VERIFY_ARE_EQUAL(0u, two.outputsRead);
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
