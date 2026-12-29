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
            Directory::Pane active{};
            Directory::Profiles profiles;
            Directory::Context context{};
            bool kept{};
            mutable Directory::ContextRequest contextRequest{};
            mutable winrt::guid membershipId{};
            mutable uint32_t profilesRead{}, activeRead{}, contextsRead{}, membershipRead{};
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

            Directory::Profiles ListProfiles() const override
            {
                ++profilesRead;
                return profiles;
            }

            Directory::Pane ActivePane() const override
            {
                ++activeRead;
                return active;
            }

            Directory::Context ReadContext(const Directory::ContextRequest& request) const override
            {
                ++contextsRead;
                contextRequest = request;
                THROW_IF_FAILED(error);
                return context;
            }

            bool IsBackground(const winrt::guid id) const override
            {
                ++membershipRead;
                membershipId = id;
                return kept;
            }
        };

        struct TestWindows final : Directory::LiveSnapshot
        {
            struct Host
            {
                uint64_t id;
                int64_t activated;
                const TestPage* page;
                bool hasLogic{ true };
            };
            std::vector<Host> hosts;
            mutable size_t descriptions{}, visits{};

            size_t Count() const noexcept override { return hosts.size(); }
            int64_t Activated(size_t index) const noexcept override { return hosts[index].activated; }
            bool Describe(size_t index, Directory::Window& info) const override
            {
                ++descriptions;
                const auto& host = hosts.at(index);
                info.WindowId = host.id;
                info.TabCount = 3;
                info.Title = L"window";
                return host.hasLogic;
            }
            void VisitPage(size_t index, const Directory::Current& visit) const override
            {
                ++visits;
                const auto& host = hosts.at(index);
                visit(host.id, host.page);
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
        TEST_METHOD(LiveWindowSelection);
        TEST_METHOD(ExplicitContextUsesProtocolPages);
        TEST_METHOD(ImplicitContextUsesOnlyRecent);
        TEST_METHOD(ContextLimitsAndFailures);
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

    void PaneStatusTests::LiveWindowSelection()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage a, b;
        a.active.SessionId = id;
        a.profiles.resize(1);
        a.profiles[0].Name = L"effective";
        a.profiles[0].AgentId = L"provider";
        a.profiles[0].IsDefault = true;
        TestWindows hosts;
        const Directory directory{ {}, [&](const auto& visit) { visit(hosts); } };
        Directory::Windows rows;
        Directory::Profiles profiles;
        Directory::Pane active{};
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, Directory{}.ListWindows(rows));
        VERIFY_ARE_EQUAL(S_OK, directory.ListWindows(rows));
        VERIFY_IS_TRUE(rows.empty());
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetActivePane(active));
        VERIFY_ARE_EQUAL(E_FAIL, directory.ListProfiles(profiles));
        hosts.hosts = { { 44, INT64_MIN, &a }, { 55, INT64_MIN, &b } };
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetActivePane(active));
        VERIFY_ARE_EQUAL(0u, hosts.visits);
        hosts.hosts = { { 44, 5, &a }, { 55, 5, &b }, { 66, 1, nullptr, false } };
        VERIFY_ARE_EQUAL(S_OK, directory.ListWindows(rows));
        VERIFY_ARE_EQUAL(2u, rows.size());
        VERIFY_ARE_EQUAL(44ull, rows.at(0).WindowId);
        VERIFY_IS_TRUE(rows.at(0).IsFocused);
        VERIFY_IS_FALSE(rows.at(1).IsFocused);
        VERIFY_ARE_EQUAL(3u, rows.at(1).TabCount);
        VERIFY_ARE_EQUAL(S_OK, directory.ListProfiles(profiles));
        VERIFY_ARE_EQUAL(1u, profiles.size());
        VERIFY_IS_TRUE(profiles.at(0).IsDefault);
        VERIFY_ARE_EQUAL(winrt::hstring{ L"provider" }, profiles.at(0).AgentId);
        VERIFY_ARE_EQUAL(S_OK, directory.GetActivePane(active));
        VERIFY_ARE_EQUAL(id, active.SessionId);
        VERIFY_ARE_EQUAL(44ull, active.WindowId);
        hosts.hosts[1].activated = 6;
        VERIFY_ARE_EQUAL(S_OK, directory.ListProfiles(profiles));
        VERIFY_IS_TRUE(profiles.empty());
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetActivePane(active));
        VERIFY_ARE_EQUAL(winrt::guid{}, active.SessionId);
        VERIFY_ARE_EQUAL(1u, a.activeRead);
        VERIFY_ARE_EQUAL(1u, b.activeRead);
        VERIFY_ARE_EQUAL(3u, hosts.descriptions); // Polling the active pane did not read tab counts.
        hosts.hosts[2].activated = 7;
        VERIFY_ARE_EQUAL(E_FAIL, directory.ListProfiles(profiles));
        VERIFY_ARE_EQUAL(S_OK, directory.ListWindows(rows));
        VERIFY_IS_FALSE(rows.at(0).IsFocused || rows.at(1).IsFocused);
    }

    void PaneStatusTests::ExplicitContextUsesProtocolPages()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage live, kept;
        TestWindows hosts;
        kept.window = 91;
        kept.kept = true;
        kept.context.Pane.SessionId = id;
        kept.context.OutputSource = L"metadata_only";
        unsigned hostReads{};
        const auto pages = [&](const auto& visit) {
            if (!visit(live))
            {
                visit(kept);
            }
        };
        const Directory directory{ pages, [&](const auto& visit) {
                                      ++hostReads;
                                      visit(hosts);
                                  } };
        Directory::ContextResult result;
        Directory::ContextFailure failure;
        VERIFY_ARE_EQUAL(S_OK, directory.GetPaneContext({ id, true, 0, 0 }, result, failure));
        VERIFY_IS_NULL(failure.reason);
        VERIFY_IS_TRUE(result.background);
        VERIFY_ARE_EQUAL(91ull, result.info.Pane.WindowId);
        VERIFY_ARE_EQUAL(id, kept.membershipId);
        VERIFY_IS_TRUE(kept.contextRequest.explicitSource);
        VERIFY_ARE_EQUAL(id, kept.contextRequest.source);
        VERIFY_ARE_EQUAL(0u, live.membershipRead);
        VERIFY_ARE_EQUAL(0u, hostReads);
        hosts.hosts.push_back({ 8, 100, &live });
        kept.context = {};
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), directory.GetPaneContext({ id, true, 1, 100 }, result, failure));
        VERIFY_IS_TRUE(failure.reason && std::string_view{ failure.reason } == "explicit_source_unresolved");
        VERIFY_ARE_EQUAL(winrt::guid{}, result.info.Pane.SessionId);
        VERIFY_IS_FALSE(result.background);
        VERIFY_ARE_EQUAL(0u, hostReads);
        live.context.Pane.SessionId = winrt::guid{ L"{0771c815-f421-42a1-a2c5-a381c07ce842}" };
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), directory.GetPaneContext({ id, true, 1, 100 }, result, failure));
        VERIFY_ARE_EQUAL(2u, kept.contextsRead);
        VERIFY_ARE_EQUAL(0u, live.membershipRead);
    }

    void PaneStatusTests::ImplicitContextUsesOnlyRecent()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage older, recent;
        TestWindows hosts;
        unsigned pageReads{};
        const Directory directory{ [&](const auto&) { ++pageReads; }, [&](const auto& visit) { visit(hosts); } };
        Directory::ContextResult result;
        Directory::ContextFailure failure;
        const Directory::ContextRequest implicit{ id, false, 1000, 100000 };
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetPaneContext(implicit, result, failure));
        VERIFY_IS_TRUE(failure.reason && std::string_view{ failure.reason } == "no_recent_host");
        hosts.hosts = { { 4, 10, &older }, { 8, 20, nullptr } };
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetPaneContext(implicit, result, failure));
        VERIFY_IS_TRUE(failure.reason && std::string_view{ failure.reason } == "page_unavailable");
        VERIFY_ARE_EQUAL(8ull, failure.windowId);
        hosts.hosts[1].page = &recent;
        VERIFY_ARE_EQUAL(E_FAIL, directory.GetPaneContext(implicit, result, failure));
        VERIFY_IS_TRUE(failure.reason && std::string_view{ failure.reason } == "page_returned_no_pane");
        recent.context.Pane.SessionId = id;
        recent.context.Content = L"tail";
        recent.context.Truncated = true;
        VERIFY_ARE_EQUAL(S_OK, directory.GetPaneContext(implicit, result, failure));
        VERIFY_IS_NULL(failure.reason);
        VERIFY_ARE_EQUAL(8ull, result.info.Pane.WindowId);
        VERIFY_IS_FALSE(result.background);
        VERIFY_ARE_EQUAL(winrt::hstring{ L"tail" }, result.info.Content);
        VERIFY_IS_TRUE(result.info.Truncated);
        VERIFY_ARE_EQUAL(winrt::guid{}, recent.contextRequest.source);
        VERIFY_IS_FALSE(recent.contextRequest.explicitSource);
        VERIFY_ARE_EQUAL(1000, recent.contextRequest.maxLines);
        VERIFY_ARE_EQUAL(100000, recent.contextRequest.maxCharacters);
        VERIFY_ARE_EQUAL(0u, older.contextsRead);
        VERIFY_ARE_EQUAL(0u, pageReads);
    }

    void PaneStatusTests::ContextLimitsAndFailures()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage page;
        TestWindows hosts;
        hosts.hosts = { { 9, 100, &page } };
        const Directory directory{ [&](const auto& visit) { visit(page); }, [&](const auto& visit) { visit(hosts); } };
        Directory::ContextResult result;
        Directory::ContextFailure failure;
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, Directory{}.GetPaneContext({}, result, failure));
        VERIFY_IS_TRUE(failure.reason && std::string_view{ failure.reason } == "server_not_initialized");
        VERIFY_ARE_EQUAL(E_INVALIDARG, directory.GetPaneContext({ {}, true, 1, 1 }, result, failure));
        VERIFY_ARE_EQUAL(E_INVALIDARG, directory.GetPaneContext({ id, true, -1, 3 }, result, failure));
        VERIFY_ARE_EQUAL(E_INVALIDARG, directory.GetPaneContext({ id, false, 1001, 2 }, result, failure));
        VERIFY_ARE_EQUAL(E_INVALIDARG, directory.GetPaneContext({ id, true, 0, -1 }, result, failure));
        VERIFY_ARE_EQUAL(E_INVALIDARG, directory.GetPaneContext({ id, false, 0, 100001 }, result, failure));
        VERIFY_IS_NULL(failure.reason);
        VERIFY_ARE_EQUAL(0u, page.contextsRead);
        VERIFY_ARE_EQUAL(0u, hosts.visits);
        page.error = E_ABORT;
        for (const auto explicitSource : { true, false })
        {
            VERIFY_ARE_EQUAL(E_ABORT, directory.GetPaneContext({ id, explicitSource, 0, 0 }, result, failure));
            VERIFY_IS_TRUE(failure.reason && std::string_view{ failure.reason } == "page_context_exception");
            VERIFY_ARE_EQUAL(explicitSource ? 0ull : 9ull, failure.windowId);
            VERIFY_ARE_EQUAL(0u, page.membershipRead);
        }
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
