// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "precomp.h"
#include "../TerminalProtocol/PaneStatus.h"
#include "../TerminalProtocol/TerminalServices.h"
#include <array>
#include <thread>

using namespace WEX::TestExecution;
namespace PaneStatus = Microsoft::Terminal::Protocol::PaneStatus;
using winrt::Microsoft::Terminal::TerminalConnection::ConnectionState;
using winrt::Microsoft::Terminal::TerminalConnection::SessionProcess;

namespace TerminalAppUnitTests
{
    using Directory = Microsoft::Terminal::Protocol::PaneDirectory;
    using Commands = Microsoft::Terminal::Protocol::PaneCommands;
    using EventRouter = Microsoft::Terminal::Protocol::PaneEvents;
    using Subscriptions = Microsoft::Terminal::Protocol::EventSubscriptions;
    namespace Parsing = Microsoft::Terminal::Protocol::Parsing;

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
            const Commands::Target* writer{};
            const Commands::Target* Writer() const noexcept override { return writer; }
            const EventRouter::Target* eventTarget{};
            const EventRouter::Target* Events() const noexcept override { return eventTarget; }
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
                std::optional<uint64_t> changedId;
            };
            std::vector<Host> hosts;
            mutable size_t descriptions{}, visits{};

            size_t Count() const noexcept override { return hosts.size(); }
            int64_t Activated(size_t index) const noexcept override { return hosts[index].activated; }
            uint64_t WindowId(size_t index) const override { return hosts.at(index).hasLogic ? hosts.at(index).id : 0; }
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
                visit(host.changedId.value_or(host.id), host.page);
            }
        };

        struct TestEvents final : EventRouter::Target
        {
            TestEvents(TestPage& page, std::string& log, char marker) :
                order{ log }, tag{ marker }
            {
                page.eventTarget = this;
            }

            std::string& order;
            char tag;
            HRESULT error{ S_OK };
            mutable Message last{ Route::Invalid, {} };
            mutable Publish observed;

            void Post(const Message& message) const override
            {
                order += tag;
                THROW_IF_FAILED(error);
                last = message;
            }
            void Observe(const Publish& publish) const override
            {
                order += tag;
                observed = publish;
            }
        };

        struct EventFixture
        {
            static constexpr uint64_t high = (1ull << 33) + 9;
            std::string order, published;
            winrt::hstring tracked;
            TestPage a, b, kept;
            TestEvents first{ a, order, 'A' }, second{ b, order, 'B' }, retained{ kept, order, 'K' };
            TestWindows windows;
            std::vector<const TestPage*> pages{ &a, &b, &kept };
            unsigned pageReads{}, hostReads{};
            const Directory directory{
                [this](const auto& visit) {
                    ++pageReads;
                    for (const auto page : pages)
                    {
                        if (visit(*page))
                        {
                            break;
                        }
                    }
                },
                [this](const auto& visit) {
                    ++hostReads;
                    visit(windows);
                }
            };
            const EventRouter::Channels channels{
                [this](const auto& json) {
                    order += 'T';
                    tracked = json;
                },
                [this](const auto& json) {
                    order += 'P';
                    published = json;
                }
            };
            const EventRouter events{ directory, channels };

            EventFixture()
            {
                windows.hosts = { { 9, 20, &a }, { 10, 30, nullptr }, { high, 8, &b } };
            }

            HRESULT dispatch(const std::string& raw)
            {
                order.clear();
                Json::Value parsed;
                const auto route = Parsing::ClassifySendEvent(raw, parsed);
                return events.Dispatch(route, winrt::to_hstring(raw), parsed);
            }
        };

        struct TestCommands final : Commands::Target
        {
            TestCommands(TestPage& page, std::string& log, char marker) :
                order{ log }, tag{ marker }
            {
                page.writer = this;
            }

            std::string& order;
            char tag;
            HRESULT error{ S_OK };
            winrt::guid accepts{};
            Creation creation{};
            winrt::hstring receipt;
            mutable TabRequest tab{};
            mutable SplitRequest split{};
            mutable winrt::guid requested{};
            mutable winrt::hstring name, value;

            void record(const char verb, const winrt::guid id = {}) const
            {
                order += tag;
                order += verb;
                requested = id;
                THROW_IF_FAILED(error);
            }
            Creation CreateTab(const TabRequest& request) const override
            {
                record('T');
                tab = request;
                return creation;
            }
            Creation SplitPane(const SplitRequest& request) const override
            {
                record('S', request.sessionId);
                split = request;
                return accepts == request.sessionId ? creation : Creation{};
            }
            winrt::hstring ResumeTab(const winrt::hstring& eventJson) const override
            {
                record('R');
                value = eventJson;
                return receipt;
            }
            bool ClosePane(const winrt::guid id) const override
            {
                record('C', id);
                return accepts == id;
            }
            bool SendInput(const winrt::guid id, const winrt::hstring& text) const override
            {
                record('I', id);
                value = text;
                return accepts == id;
            }
            bool FocusPane(const winrt::guid id) const override
            {
                record('F', id);
                return accepts == id;
            }
            bool SetVariable(const winrt::guid id, const winrt::hstring& key, const winrt::hstring& data) const override
            {
                record('V', id);
                name = key;
                value = data;
                return accepts == id;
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
        TEST_METHOD(CommandValidationBeforeDispatch);
        TEST_METHOD(TabCreationUsesOneWindow);
        TEST_METHOD(NativeResumeRequiresAnExactHost);
        TEST_METHOD(SplitAndFocusUseDistinctLiveOrders);
        TEST_METHOD(KeptCommandsUsePaneIdentity);
        TEST_METHOD(CommandFailureNeverRetries);
        TEST_METHOD(NotificationsUseProtocolPages);
        TEST_METHOD(OnlyLiveWindowsReceiveUiRequests);
        TEST_METHOD(ResumeEventNeverRetargets);
        TEST_METHOD(RestartHasOneIdPerFanout);
        TEST_METHOD(BroadcastPreservesAssociationOrder);
        TEST_METHOD(SubscriptionsIsolateBacklogAndRetirement);
        TEST_METHOD(ConcurrentPublishersHaveOneOrder);
        TEST_METHOD(ReplayIsOrderedAndMasterOnly);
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

    void PaneStatusTests::CommandValidationBeforeDispatch()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        const Directory uninstalled;
        const Commands absent{ uninstalled };
        Commands::Target::Creation created{};
        winrt::hstring receipt{ L"old" };
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, absent.CreateTab({}, created));
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, absent.SplitPane({}, created));
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, absent.ResumeTab(0, {}, receipt));
        VERIFY_IS_TRUE(receipt.empty());
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, absent.ClosePane({}));
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, absent.SendInput({}, {}));
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, absent.FocusPane({}));
        VERIFY_ARE_EQUAL(E_NOT_VALID_STATE, absent.SetSessionVariable({}, {}, {}));
        unsigned visits{};
        const Directory directory{ [&](const auto&) { ++visits; }, [&](const auto&) { ++visits; } };
        const Commands commands{ directory };
        VERIFY_ARE_EQUAL(E_INVALIDARG, commands.ResumeTab(0, {}, receipt));
        VERIFY_ARE_EQUAL(E_INVALIDARG, commands.SplitPane({}, created));
        VERIFY_ARE_EQUAL(E_INVALIDARG, commands.ClosePane({}));
        VERIFY_ARE_EQUAL(E_INVALIDARG, commands.SendInput({}, {}));
        VERIFY_ARE_EQUAL(E_INVALIDARG, commands.FocusPane({}));
        VERIFY_ARE_EQUAL(E_INVALIDARG, commands.SetSessionVariable(id, {}, L"x"));
        VERIFY_ARE_EQUAL(E_INVALIDARG, commands.SetSessionVariable({}, L"x", {}));
        VERIFY_ARE_EQUAL(S_OK, commands.SendInput(id, {}));
        VERIFY_ARE_EQUAL(0u, visits);
    }

    void PaneStatusTests::TabCreationUsesOneWindow()
    {
        TestPage a, b;
        std::string log;
        TestCommands first{ a, log, 'A' }, second{ b, log, 'B' };
        TestWindows windows;
        constexpr uint64_t high = (1ull << 33) + 9;
        windows.hosts = { { 9, 20, &a }, { high, 8, &b } };
        const Directory directory{ {}, [&](const auto& visit) { visit(windows); } };
        const Commands commands{ directory };
        Commands::Target::Creation result{};
        Commands::Target::TabRequest request{ high, { L"profile", L"fixture", L"provider", true }, L"title", L"folder", true };
        second.creation.SessionId = winrt::guid{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        second.creation.TabId = 3;
        second.creation.Pid = 74;
        VERIFY_ARE_EQUAL(S_OK, commands.CreateTab(request, result));
        VERIFY_ARE_EQUAL(high, result.WindowId);
        VERIFY_ARE_EQUAL(3u, result.TabId);
        VERIFY_ARE_EQUAL(74u, result.Pid);
        VERIFY_ARE_EQUAL(second.creation.SessionId, result.SessionId);
        VERIFY_ARE_EQUAL(request.launch.profile, second.tab.launch.profile);
        VERIFY_ARE_EQUAL(request.launch.commandline, second.tab.launch.commandline);
        VERIFY_ARE_EQUAL(request.launch.nativeAgentProviderId, second.tab.launch.nativeAgentProviderId);
        VERIFY_IS_TRUE(second.tab.launch.background && second.tab.suppressAppTitle);
        VERIFY_ARE_EQUAL(request.title, second.tab.title);
        VERIFY_ARE_EQUAL(request.startingDirectory, second.tab.startingDirectory);
        // The recent host returned no receipt. Do not try the other host.
        VERIFY_ARE_EQUAL(E_FAIL, commands.CreateTab({}, result));
        VERIFY_ARE_EQUAL(winrt::guid{}, result.SessionId);
        VERIFY_IS_TRUE(log == "BTAT");
        windows.hosts[1].changedId = 10;
        VERIFY_ARE_EQUAL(E_FAIL, commands.CreateTab(request, result));
        request.windowId = 44;
        VERIFY_ARE_EQUAL(E_FAIL, commands.CreateTab(request, result));
        VERIFY_IS_TRUE(log == "BTAT");
        VERIFY_ARE_EQUAL(0u, windows.descriptions);
    }

    void PaneStatusTests::NativeResumeRequiresAnExactHost()
    {
        TestPage page;
        std::string log;
        TestCommands endpoint{ page, log, 'A' };
        TestWindows windows;
        windows.hosts = { { 31, 10, nullptr }, { 32, 20, &page } };
        const Directory directory{ {}, [&](const auto& visit) { visit(windows); } };
        const Commands commands{ directory };
        const winrt::hstring event{ L"{\"test\":1}" };
        endpoint.receipt = L"{\"result\":\"fixture\"}";
        winrt::hstring receipt;
        VERIFY_ARE_EQUAL(E_FAIL, commands.ResumeTab(31, event, receipt));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), commands.ResumeTab(33, event, receipt));
        VERIFY_IS_TRUE(log.empty());
        VERIFY_ARE_EQUAL(S_OK, commands.ResumeTab(32, event, receipt));
        VERIFY_ARE_EQUAL(event, endpoint.value);
        VERIFY_ARE_EQUAL(endpoint.receipt, receipt);
        VERIFY_IS_TRUE(log == "AR");
    }

    void PaneStatusTests::SplitAndFocusUseDistinctLiveOrders()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage a, b, c;
        std::string log;
        TestCommands first{ a, log, 'A' }, second{ b, log, 'B' }, recent{ c, log, 'C' };
        TestWindows windows;
        windows.hosts = { { 1, 5, &a }, { 2, 9, nullptr }, { 3, 7, &b }, { 4, 12, &c } };
        const Directory directory{ {}, [&](const auto& visit) { visit(windows); } };
        const Commands commands{ directory };
        second.accepts = id;
        second.creation.SessionId = winrt::guid{ L"{0771c815-f421-42a1-a2c5-a381c07ce842}" };
        const Commands::Target::SplitRequest request{ id, Microsoft::Terminal::Protocol::Parsing::SplitDirection::Down, .375f, { L"profile", L"fixture", L"provider", true } };
        Commands::Target::Creation result{};
        VERIFY_ARE_EQUAL(S_OK, commands.SplitPane(request, result));
        VERIFY_IS_TRUE(log == "ASBS");
        VERIFY_ARE_EQUAL(3ull, result.WindowId);
        VERIFY_ARE_EQUAL(second.creation.SessionId, result.SessionId);
        VERIFY_ARE_EQUAL(id, second.split.sessionId);
        VERIFY_IS_TRUE(second.split.direction == request.direction);
        VERIFY_ARE_EQUAL(request.size, second.split.size);
        VERIFY_ARE_EQUAL(request.launch.nativeAgentProviderId, second.split.launch.nativeAgentProviderId);
        VERIFY_IS_TRUE(second.split.launch.background);
        log.clear();
        VERIFY_ARE_EQUAL(S_OK, commands.FocusPane(id));
        VERIFY_IS_TRUE(log == "CFAFBF");
        log.clear();
        windows.hosts[0].activated = 15;
        first.accepts = id;
        VERIFY_ARE_EQUAL(S_OK, commands.FocusPane(id));
        VERIFY_IS_TRUE(log == "AF");
        VERIFY_ARE_EQUAL(0u, windows.descriptions);
        VERIFY_ARE_EQUAL(0u, a.activeRead + b.activeRead + c.activeRead);
    }

    void PaneStatusTests::KeptCommandsUsePaneIdentity()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage a, b, c;
        std::string log;
        TestCommands first{ a, log, 'A' }, kept{ b, log, 'B' }, last{ c, log, 'C' };
        kept.accepts = last.accepts = id;
        TestWindows noWindows;
        const auto pages = [&](const auto& visit) {
            if (!visit(a) && !visit(b))
            {
                visit(c);
            }
        };
        const Directory directory{ pages, [&](const auto& visit) { visit(noWindows); } };
        const Commands commands{ directory };
        VERIFY_ARE_EQUAL(E_FAIL, commands.FocusPane(id));
        Commands::Target::Creation result{};
        VERIFY_ARE_EQUAL(E_FAIL, commands.SplitPane({ id }, result));
        VERIFY_IS_TRUE(log.empty());
        VERIFY_ARE_EQUAL(S_OK, commands.SendInput(id, L"\u4e2d\u6587\n"));
        VERIFY_ARE_EQUAL(winrt::hstring{ L"\u4e2d\u6587\n" }, kept.value);
        VERIFY_ARE_EQUAL(S_OK, commands.SetSessionVariable(id, L"test", L"value"));
        VERIFY_ARE_EQUAL(winrt::hstring{ L"value" }, kept.value);
        VERIFY_ARE_EQUAL(S_OK, commands.SetSessionVariable(id, L"test", {}));
        VERIFY_IS_TRUE(kept.value.empty());
        VERIFY_ARE_EQUAL(winrt::hstring{ L"test" }, kept.name);
        VERIFY_ARE_EQUAL(S_OK, commands.ClosePane(id));
        VERIFY_ARE_EQUAL(id, kept.requested);
        VERIFY_IS_TRUE(log == "AIBIAVBVAVBVACBC");
    }

    void PaneStatusTests::CommandFailureNeverRetries()
    {
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        TestPage a, b;
        std::string log;
        TestCommands first{ a, log, 'A' }, last{ b, log, 'B' };
        first.error = E_ABORT;
        last.accepts = id;
        TestWindows hosts;
        hosts.hosts = { { 1, 9, &a }, { 2, 3, &b } };
        const auto pages = [&](const auto& visit) {
            if (!visit(a))
            {
                visit(b);
            }
        };
        const Directory directory{ pages, [&](const auto& visit) { visit(hosts); } };
        const Commands commands{ directory };
        Commands::Target::Creation result{};
        VERIFY_ARE_EQUAL(E_ABORT, commands.CreateTab({}, result));
        VERIFY_ARE_EQUAL(E_ABORT, commands.SplitPane({ id }, result));
        VERIFY_ARE_EQUAL(E_ABORT, commands.SendInput(id, L"test"));
        VERIFY_ARE_EQUAL(E_ABORT, commands.ClosePane(id));
        VERIFY_ARE_EQUAL(E_ABORT, commands.FocusPane(id));
        VERIFY_ARE_EQUAL(E_ABORT, commands.SetSessionVariable(id, L"name", L"test"));
        VERIFY_IS_TRUE(log == "ATASAIACAFAV");
        a.writer = nullptr;
        VERIFY_ARE_EQUAL(E_NOTIMPL, commands.ClosePane(id));
        VERIFY_ARE_EQUAL(winrt::guid{}, last.requested);
    }

    void PaneStatusTests::NotificationsUseProtocolPages()
    {
        using Route = EventRouter::Route;
        EventFixture fixture;
        for (const auto& [method, route] : { std::pair{ "autofix_state", Route::AutofixState },
                                             { "agent_status", Route::AgentStatus },
                                             { "agent_availability_changed", Route::AgentAvailability },
                                             { "switch_agent", Route::AgentSwitch },
                                             { "close_agent_pane", Route::CloseAgentPane },
                                             { "agent_state_changed", Route::AgentState },
                                             { "set_agent_chip_target", Route::AgentChipTarget },
                                             { "agent_sessions_retired", Route::AgentSessionsRetired } })
        {
            const auto raw = std::string{ R"({ "method": ")" } + method + R"(", "params":{"tab_id":"tab-a"}})";
            VERIFY_ARE_EQUAL(S_OK, fixture.dispatch(raw));
            VERIFY_IS_TRUE(fixture.order == "ABK");
            VERIFY_ARE_EQUAL(route, fixture.retained.last.route);
            VERIFY_ARE_EQUAL(winrt::to_hstring(raw), fixture.retained.last.json);
        }
        const std::string install{ R"({ "method":"agent_availability_changed", "params":{"installation_completed":true}})" };
        VERIFY_ARE_EQUAL(S_OK, fixture.dispatch(install));
        VERIFY_IS_TRUE(fixture.order == "ABKP");
        VERIFY_ARE_EQUAL(Route::AgentAvailability, fixture.first.last.route);
        VERIFY_ARE_EQUAL(install, fixture.published);
        fixture.pages = { &fixture.kept };
        VERIFY_ARE_EQUAL(S_OK, fixture.dispatch(R"({"method":"pane_agent_session_changed","params":{"pane_id":"p"}})"));
        VERIFY_IS_TRUE(fixture.order == "TK");
        VERIFY_ARE_EQUAL(fixture.tracked, fixture.retained.last.json);
        VERIFY_ARE_EQUAL(0u, fixture.hostReads);
        VERIFY_ARE_EQUAL(10u, fixture.pageReads);
        fixture.pages = { &fixture.a, &fixture.b };
        fixture.first.error = E_ABORT;
        VERIFY_ARE_EQUAL(E_ABORT, fixture.dispatch(install));
        VERIFY_IS_TRUE(fixture.order == "A");
        VERIFY_ARE_EQUAL(E_INVALIDARG, fixture.dispatch("[]"));
        VERIFY_IS_TRUE(fixture.order.empty());
    }

    void PaneStatusTests::OnlyLiveWindowsReceiveUiRequests()
    {
        EventFixture fixture;
        fixture.events.Observe();
        VERIFY_IS_TRUE(fixture.order == "AB");
        VERIFY_IS_FALSE(static_cast<bool>(fixture.retained.observed));
        fixture.second.observed("vt");
        VERIFY_IS_TRUE(fixture.order == "ABP" && fixture.published == "vt");
        for (const auto raw : { R"({"method":"request_default_paste"})", R"({"method":"agent_context_menu"})", R"({"method":"session_registry_changed"})" })
        {
            VERIFY_ARE_EQUAL(S_OK, fixture.dispatch(raw));
            VERIFY_IS_TRUE(fixture.order == "AB");
            VERIFY_ARE_EQUAL(winrt::to_hstring(raw), fixture.second.last.json);
        }
        fixture.windows.hosts.clear();
        VERIFY_ARE_EQUAL(S_OK, fixture.dispatch(R"({"method":"session_registry_changed"})"));
        fixture.events.Observe();
        VERIFY_IS_TRUE(fixture.order.empty());
        VERIFY_ARE_EQUAL(0u, fixture.pageReads);
        VERIFY_ARE_EQUAL(6u, fixture.hostReads);
        VERIFY_ARE_EQUAL(0u, fixture.windows.descriptions);
    }

    void PaneStatusTests::ResumeEventNeverRetargets()
    {
        EventFixture fixture;
        const auto resume = [&](const std::string& id) {
            return fixture.dispatch(R"({"method":"resume_in_new_agent_tab","params":{"window_id":)" + id + "}}");
        };
        for (const auto window : { "null", "9", R"("bad")", R"("0")", R"("18446744073709551616")" })
        {
            VERIFY_ARE_EQUAL(S_OK, resume(window));
            VERIFY_IS_TRUE(fixture.order.empty());
        }
        VERIFY_ARE_EQUAL(0u, fixture.hostReads);
        for (const auto window : { R"("10")", R"("11")" })
        {
            VERIFY_ARE_EQUAL(S_OK, resume(window));
            VERIFY_IS_TRUE(fixture.order.empty());
        }
        const auto high = '"' + std::to_string(EventFixture::high) + '"';
        VERIFY_ARE_EQUAL(S_OK, resume(high));
        VERIFY_IS_TRUE(fixture.order == "B");
        fixture.windows.hosts.back().changedId = 9;
        VERIFY_ARE_EQUAL(S_OK, resume(high));
        VERIFY_IS_TRUE(fixture.order.empty());
        VERIFY_ARE_EQUAL(0u, fixture.pageReads);
    }

    void PaneStatusTests::RestartHasOneIdPerFanout()
    {
        EventFixture fixture;
        const auto restart = [&](const std::string& raw) {
            VERIFY_ARE_EQUAL(S_OK, fixture.dispatch(raw));
            VERIFY_IS_TRUE(fixture.order == "AB");
            VERIFY_ARE_EQUAL(fixture.first.last.json, fixture.second.last.json);
            Json::Value parsed;
            VERIFY_IS_TRUE(Parsing::ParseJson(winrt::to_string(fixture.first.last.json), parsed));
            return parsed["params"]["request_id"].asString();
        };
        const auto raw = R"({"method":"restart_agent_stack"})";
        const auto first = restart(raw);
        VERIFY_IS_TRUE(!first.empty() && first != restart(raw));
        VERIFY_IS_TRUE(restart(R"({"method":"restart_agent_stack","params":{"request_id":"provided"}})") == "provided");
        VERIFY_ARE_EQUAL(0u, fixture.pageReads);
    }

    void PaneStatusTests::BroadcastPreservesAssociationOrder()
    {
        EventFixture fixture;
        const std::string normalized{ R"({"method":"agent_event","params":{"event":"agent.session.start"},"type":"event"})" };
        VERIFY_ARE_EQUAL(E_INVALIDARG, fixture.dispatch(normalized)); // The direct path cannot broadcast.
        VERIFY_ARE_EQUAL(S_OK, fixture.events.Broadcast(normalized, {}));
        VERIFY_IS_TRUE(fixture.order == "TABKP");
        VERIFY_ARE_EQUAL(normalized, fixture.published);
        VERIFY_ARE_EQUAL(winrt::to_hstring(normalized), fixture.tracked);
        VERIFY_ARE_EQUAL(fixture.tracked, fixture.second.last.json);
        VERIFY_IS_FALSE(static_cast<bool>(fixture.second.last.hook.rootIfLive));
        fixture.order.clear();
        const winrt::guid pane{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        unsigned calls{};
        VERIFY_ARE_EQUAL(S_OK, fixture.events.Broadcast(normalized, { pane, [&] { return ++calls == 1 ? 7ull : 0ull; } }));
        VERIFY_IS_TRUE(fixture.order == "PTABK");
        VERIFY_ARE_EQUAL(0u, calls); // Recheck on delivery, not during fan-out.
        VERIFY_ARE_EQUAL(pane, fixture.first.last.hook.paneId);
        VERIFY_ARE_EQUAL(7ull, fixture.first.last.hook.rootIfLive());
        VERIFY_ARE_EQUAL(0ull, fixture.retained.last.hook.rootIfLive());
        VERIFY_ARE_EQUAL(0u, fixture.hostReads);
    }

    void PaneStatusTests::SubscriptionsIsolateBacklogAndRetirement()
    {
        Subscriptions subscriptions;
        const auto slow = std::make_shared<Subscriptions::Queue>(1);
        const auto fast = Subscriptions::CreateListener();
        subscriptions.Subscribe(slow, false);
        subscriptions.Subscribe(fast, false);
        subscriptions.Subscribe(fast, false);
        subscriptions.Publish("a");
        subscriptions.Publish("b");
        VERIFY_ARE_EQUAL(1u, slow->size());
        VERIFY_ARE_EQUAL(1ull, slow->dropped_count());
        VERIFY_ARE_EQUAL(2u, fast->size());
        std::string received;
        VERIFY_IS_TRUE(fast->wait_pop(received) && received == "a");
        subscriptions.Unsubscribe(slow);
        VERIFY_IS_FALSE(slow->is_active());
        VERIFY_IS_FALSE(slow->wait_pop(received));
        const auto fresh = Subscriptions::CreateListener();
        subscriptions.Subscribe(fresh, false);
        subscriptions.Publish("c");
        VERIFY_ARE_EQUAL(0u, slow->size());
        VERIFY_ARE_EQUAL(1u, fresh->size());
        VERIFY_IS_TRUE(fresh->wait_pop(received) && received == "c");
        VERIFY_ARE_EQUAL(2u, fast->size());
        VERIFY_IS_TRUE(fast->wait_pop(received) && received == "b");
        VERIFY_IS_TRUE(fast->wait_pop(received) && received == "c");
    }

    void PaneStatusTests::ConcurrentPublishersHaveOneOrder()
    {
        Subscriptions subscriptions;
        const auto a = Subscriptions::CreateListener();
        const auto b = Subscriptions::CreateListener();
        subscriptions.Subscribe(a, false);
        subscriptions.Subscribe(b, false);
        const auto publish = [&](unsigned parity) {
            for (auto i = parity; i < 4098; i += 2)
            {
                subscriptions.Publish(std::to_string(i));
            }
        };
        {
            std::jthread even{ publish, 0u };
            std::jthread odd{ publish, 1u };
        }
        VERIFY_ARE_EQUAL(4096u, a->size());
        VERIFY_ARE_EQUAL(4096u, b->size());
        VERIFY_ARE_EQUAL(2ull, a->dropped_count());
        VERIFY_ARE_EQUAL(2ull, b->dropped_count());
        std::string first, second;
        std::array<bool, 4098> seen{};
        while (a->size() && b->size())
        {
            if (!a->wait_pop(first) || !b->wait_pop(second) || first != second || std::exchange(seen.at(std::stoul(first)), true))
            {
                VERIFY_FAIL(L"Independent listeners disagreed on the order or received a duplicate.");
                break;
            }
        }
        VERIFY_ARE_EQUAL(0u, a->size() + b->size());
    }

    void PaneStatusTests::ReplayIsOrderedAndMasterOnly()
    {
        Subscriptions subscriptions;
        const auto ordinary = Subscriptions::CreateListener();
        const auto master = Subscriptions::CreateListener();
        const auto replacement = Subscriptions::CreateListener();
        const std::string start{ R"({"method":"agent_event","params":{"event":"agent.session.start","pane_id":"a"}})" };
        const std::string end{ R"({"method":"connection_state","params":{"state":"closed","pane_id":"a"}})" };
        subscriptions.Publish(start);
        subscriptions.Publish(R"({"method":"connection_state","params":{"state":"closed","pane_id":"other"}})");
        subscriptions.Publish(end);
        subscriptions.Subscribe(ordinary, false);
        VERIFY_ARE_EQUAL(0u, ordinary->size());
        subscriptions.Subscribe(master, true);
        subscriptions.Subscribe(master, true);
        subscriptions.Publish("live");
        VERIFY_ARE_EQUAL(3u, master->size());
        VERIFY_ARE_EQUAL(1u, ordinary->size());
        std::string received;
        VERIFY_IS_TRUE(master->wait_pop(received) && received == start);
        VERIFY_IS_TRUE(master->wait_pop(received) && received == end);
        VERIFY_IS_TRUE(master->wait_pop(received) && received == "live");
        subscriptions.Subscribe(replacement, true);
        subscriptions.Unsubscribe(master);
        subscriptions.Publish(start);
        subscriptions.Subscribe(replacement, true);
        VERIFY_ARE_EQUAL(1u, replacement->size()); // Old teardown did not reopen replay.
        subscriptions.Unsubscribe(replacement);
        subscriptions.Publish(start);
        const auto next = Subscriptions::CreateListener();
        subscriptions.Subscribe(next, true);
        VERIFY_ARE_EQUAL(1u, next->size());
        VERIFY_IS_TRUE(next->wait_pop(received) && received == start);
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
