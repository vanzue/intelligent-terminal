// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../../TerminalApp/ProtocolPageSource.h"
#include "../../TerminalProtocol/TerminalServices.h"

// Opt-in portable Debug host only. Use the real split tree, kept group and
// page dispatcher. The only profile in this fixture runs HeadlessCounter.
namespace winrt::TerminalApp::implementation
{
    enum class SessionSurface
    {
        Live,
        Hidden,
        Kept,
        Windowless
    };

    // Supply just this fixture's host membership. The projected page, profile
    // list, selected source and kept-group membership are the real GUI objects.
    struct SessionHosts final : ::Microsoft::Terminal::Protocol::PaneDirectory::LiveSnapshot
    {
        using Directory = ::Microsoft::Terminal::Protocol::PaneDirectory;
        const winrt::TerminalApp::TerminalPage page;
        bool live;
        winrt::TerminalApp::TerminalPage other{ nullptr };

        SessionHosts(const winrt::TerminalApp::TerminalPage& source, const bool visible) noexcept :
            page{ source }, live{ visible } {}
        size_t Count() const noexcept override { return live ? (other ? 2 : 1) : 0; }
        int64_t Activated(size_t index) const noexcept override { return index == 0 ? 1 : 2; }
        const winrt::TerminalApp::TerminalPage& At(const size_t index) const
        {
            THROW_HR_IF(E_BOUNDS, index >= Count());
            return index == 0 ? page : other;
        }
        uint64_t WindowId(const size_t index) const override { return At(index).WindowProperties().WindowId(); }
        Directory Bind() const
        {
            return ::Microsoft::Terminal::Protocol::ProtocolPageSource::Bind([this] { return std::array{ page, other }; }, [this](const auto& visit) { visit(*this); });
        }
        bool Describe(const size_t index, Directory::Window& info) const override
        {
            const auto& current = At(index);
            info.WindowId = current.WindowProperties().WindowId();
            info.Title = current.WindowProperties().WindowNameForDisplay();
            info.TabCount = current.TabCount();
            return true;
        }
        void VisitPage(const size_t index, const Directory::Current& visit) const override
        {
            const auto& current = At(index);
            ::Microsoft::Terminal::Protocol::ProtocolPageSource::VisitCurrent(current.WindowProperties().WindowId(), current, visit);
        }
    };

    // All work passed here contains only test values and result storage, not
    // controls. Returning to the caller restores the UI apartment on failure too.
    template<typename Work>
    Windows::Foundation::IAsyncAction withPaneCommands(winrt::TerminalApp::TerminalPage page, Work work)
    {
        co_await winrt::resume_background();
        const SessionHosts hosts{ page, true };
        const ::Microsoft::Terminal::Protocol::TerminalServices services{ hosts.Bind() };
        work(services.Commands(), services.Queries());
    }

    // Exercise a real per-tab UI update without starting a helper. Queue a
    // normal-priority fence behind the post, not a timer-based approximation.
    inline Windows::Foundation::IAsyncAction postSessionChip(::Microsoft::Terminal::Protocol::PaneEvents events, Windows::UI::Core::CoreDispatcher dispatcher, hstring tab, guid pane)
    {
        co_await winrt::resume_background();
        events.Observe();
        Json::Value envelope;
        envelope["method"] = "set_agent_chip_target";
        envelope["params"]["tab_id"] = winrt::to_string(tab);
        envelope["params"]["pane_session_id"] = winrt::to_string(winrt::to_hstring(pane));
        const auto json = Json::writeString(Json::StreamWriterBuilder{}, envelope);
        Json::Value parsed;
        const auto route = ::Microsoft::Terminal::Protocol::Parsing::ClassifySendEvent(json, parsed);
        THROW_IF_FAILED(events.Dispatch(route, winrt::to_hstring(json), parsed));
        co_await dispatcher.RunAsync(Windows::UI::Core::CoreDispatcherPriority::Normal, [] {});
    }

    // Give the second host the newer activation stamp. An explicit tab
    // creation on the first host must not follow that implicit selection.
    inline Windows::Foundation::IAsyncOperation<Microsoft::Terminal::Protocol::TabCreationResult> checkSessionWindows(::Microsoft::Terminal::Protocol::TerminalServices services, uint64_t windowId, guid hidden, guid other)
    {
        co_await winrt::resume_background();
        const auto& directory = services.Queries();
        const auto commands = services.Commands();
        SessionHosts::Directory::Windows windows;
        THROW_IF_FAILED(directory.ListWindows(windows));
        THROW_HR_IF(E_FAIL, windows.size() != 2 || windows[0].WindowId != windowId || windows[0].IsFocused || !windows[1].IsFocused || windows[1].WindowId == windowId);
        SessionHosts::Directory::Pane active;
        THROW_IF_FAILED(directory.GetActivePane(active));
        THROW_HR_IF(E_FAIL, active.WindowId != windows[1].WindowId || active.SessionId != other);
        SessionHosts::Directory::Variable variable;
        THROW_IF_FAILED(commands.SetSessionVariable(other, L"fixture", L"peer"));
        THROW_IF_FAILED(directory.GetSessionVariable(other, L"fixture", variable));
        THROW_HR_IF(E_FAIL, variable.Value != L"peer");
        THROW_IF_FAILED(directory.GetSessionVariable(hidden, L"fixture", variable));
        THROW_HR_IF(E_FAIL, variable.Value != L"kept");
        Microsoft::Terminal::Protocol::TabCreationResult created{};
        THROW_HR_IF(E_FAIL, commands.CreateTab({ UINT64_MAX }, created) != E_FAIL);
        THROW_IF_FAILED(commands.CreateTab({ windowId }, created));
        co_return created;
    }

    inline Windows::Foundation::IAsyncAction checkSessionInput(winrt::TerminalApp::TerminalPage page, guid id, guid sibling, wchar_t phase)
    {
        using Commands = ::Microsoft::Terminal::Protocol::PaneCommands;
        co_await winrt::resume_background();
        const SessionHosts hosts{ page, phase != L'Z' };
        const auto directory = hosts.Bind();
        const Commands commands{ directory };
        if (!hosts.live)
        {
            THROW_HR_IF(E_FAIL, commands.FocusPane(id) != E_FAIL);
            Commands::Target::Creation ignored{};
            THROW_HR_IF(E_FAIL, commands.SplitPane({ id }, ignored) != E_FAIL);
        }
        const hstring marker{ &phase, 1 };
        THROW_IF_FAILED(commands.SetSessionVariable(id, L"phase", marker));
        SessionHosts::Directory::Variable variable;
        THROW_IF_FAILED(directory.GetSessionVariable(id, L"phase", variable));
        THROW_HR_IF(E_FAIL, !variable.Exists || variable.Value != marker);
        THROW_IF_FAILED(commands.SetSessionVariable(id, L"phase", {}));
        THROW_IF_FAILED(directory.GetSessionVariable(id, L"phase", variable));
        THROW_HR_IF(E_FAIL, variable.Exists);

        const auto ack = fmt::format(L"ACK-{}", phase);
        THROW_IF_FAILED(commands.SendInput(id, hstring{ fmt::format(L"{}\n", phase) }));
        SessionHosts::Directory::Output output;
        const auto deadline = GetTickCount64() + 5000;
        for (;;)
        {
            THROW_IF_FAILED(directory.ReadPaneOutput(id, L"screen", 1, output));
            if (std::wstring_view{ output.Content }.find(ack) != std::wstring_view::npos)
            {
                break;
            }
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
            co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
        }
        THROW_IF_FAILED(directory.ReadPaneOutput(sibling, L"screen", 1, output));
        THROW_HR_IF(E_FAIL, std::wstring_view{ output.Content }.find(L"ACK-") != std::wstring_view::npos);
    }

    // Use the actual MTA adapter and projected page methods. The synchronous
    // reader must never wait on the same dispatcher that supplies its answers.
    inline Windows::Foundation::IAsyncAction checkPaneDirectory(winrt::TerminalApp::TerminalPage page, guid id, uint32_t pid, SessionSurface surface = SessionSurface::Live, guid absent = {}, const wchar_t** detail = nullptr)
    {
        using Directory = ::Microsoft::Terminal::Protocol::PaneDirectory;
        const auto mark = [detail](const wchar_t* step) {
            if (detail)
            {
                *detail = step;
            }
        };
        mark(L"enumeration");
        const auto windowId = page.WindowProperties().WindowId();
        co_await winrt::resume_background();
        const SessionHosts hosts{ page, surface != SessionSurface::Windowless };
        const auto directory = hosts.Bind();
        Directory::Tabs tabs;
        Directory::Panes panes;
        THROW_IF_FAILED(directory.ListTabs(windowId, tabs));
        THROW_IF_FAILED(directory.ListPanes(windowId, UINT32_MAX, panes));
        const auto found = std::ranges::find(panes, id, &Microsoft::Terminal::Protocol::PaneInfo::SessionId);
        THROW_HR_IF(E_FAIL, found == panes.end() || found->Pid != pid || found->WindowId != windowId || found->Rows <= 0 || found->Columns <= 0);
        const auto tabId = found->TabId;
        const auto tab = std::ranges::find(tabs, tabId, &Microsoft::Terminal::Protocol::TabInfo::TabId);
        THROW_HR_IF(E_FAIL, tab == tabs.end() || tab->WindowId != windowId || tab->PaneCount != 2);
        THROW_IF_FAILED(directory.ListPanes(windowId, tabId, panes));
        THROW_HR_IF(E_FAIL, panes.size() != 2 || std::ranges::any_of(panes, [&](const auto& pane) { return pane.TabId != tabId; }));

        Directory::Status status;
        Directory::Output output;
        Directory::Variable variable;
        mark(L"status");
        THROW_IF_FAILED(directory.GetProcessStatus(id, status));
        THROW_HR_IF(E_FAIL, status.Pid != pid || status.State != L"running" || status.HasExitCode);
        mark(L"output");
        THROW_IF_FAILED(directory.ReadPaneOutput(id, {}, 3, output));
        THROW_HR_IF(E_FAIL, !output.LineCount || output.LineCount > 3 || std::wstring_view{ output.Content }.find(fmt::format(L"PID {}", pid)) == std::wstring_view::npos);
        THROW_IF_FAILED(directory.ReadPaneOutput(id, L"last_prompt", 0, output));
        THROW_HR_IF(E_FAIL, output.HasMarks || !output.Content.empty());
        mark(L"variable");
        THROW_IF_FAILED(directory.GetSessionVariable(id, L"fixture", variable));
        THROW_HR_IF(E_FAIL, !variable.Exists || variable.Name != L"fixture" || variable.Value != L"kept");
        THROW_IF_FAILED(directory.GetSessionVariable(id, L"missing", variable));
        THROW_HR_IF(E_FAIL, variable.Exists || !variable.Value.empty());
        Directory::Windows windows;
        Directory::Pane active;
        Directory::Profiles profiles;
        Directory::ContextResult context;
        Directory::ContextFailure failure;
        mark(L"explicit context");
        THROW_IF_FAILED(directory.ListWindows(windows));
        THROW_IF_FAILED(directory.GetPaneContext({ id, true, 4, 160 }, context, failure));
        const auto kept = surface == SessionSurface::Kept || surface == SessionSurface::Windowless;
        THROW_HR_IF(E_FAIL, context.info.Pane.SessionId != id || context.info.Pane.WindowId != windowId || context.info.Pane.Pid != pid || context.background != kept);
        THROW_HR_IF(E_FAIL, std::wstring_view{ context.info.Content }.find(fmt::format(L"PID {}", pid)) == std::wstring_view::npos);
        if (hosts.live)
        {
            THROW_HR_IF(E_FAIL, windows.size() != 1 || windows.front().WindowId != windowId || !windows.front().IsFocused || !windows.front().TabCount);
            mark(L"profiles");
            THROW_IF_FAILED(directory.ListProfiles(profiles));
            THROW_HR_IF(E_FAIL, std::ranges::none_of(profiles, [](const auto& profile) { return profile.IsDefault && profile.Id != guid{}; }));
            mark(L"active");
            THROW_IF_FAILED(directory.GetActivePane(active));
            THROW_HR_IF(E_FAIL, active.WindowId != windowId || active.SessionId == guid{});
            THROW_HR_IF(E_FAIL, (kept || surface == SessionSurface::Hidden) && active.SessionId == id);
            mark(L"implicit context");
            THROW_IF_FAILED(directory.GetPaneContext({ id, false, 0, 0 }, context, failure));
            THROW_HR_IF(E_FAIL, context.info.Pane.SessionId != active.SessionId || context.info.OutputSource != L"metadata_only" || context.background || !context.info.Content.empty());
        }
        else
        {
            THROW_HR_IF(E_FAIL, !windows.empty() || directory.ListProfiles(profiles) != E_FAIL || directory.GetActivePane(active) != E_FAIL);
            THROW_HR_IF(E_FAIL, directory.GetPaneContext({}, context, failure) != E_FAIL || !failure.reason || std::string_view{ failure.reason } != "no_recent_host");
        }
        if (absent != guid{})
        {
            THROW_HR_IF(E_FAIL, directory.GetPaneContext({ absent, true, 0, 0 }, context, failure) != HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            THROW_HR_IF(E_FAIL, directory.GetProcessStatus(absent, status) != E_FAIL);
            THROW_HR_IF(E_FAIL, directory.GetSessionVariable(absent, L"fixture", variable) != E_FAIL);
            THROW_HR_IF(E_FAIL, directory.ReadPaneOutput(absent, L"screen", 1, output) != E_FAIL);
            const ::Microsoft::Terminal::Protocol::PaneCommands commands{ directory };
            THROW_HR_IF(E_FAIL, commands.SendInput(absent, {}) != S_OK || commands.SendInput(absent, L"unmapped") != E_FAIL);
            THROW_HR_IF(E_FAIL, commands.FocusPane(absent) != E_FAIL || commands.ClosePane(absent) != E_FAIL);
            THROW_HR_IF(E_FAIL, commands.SetSessionVariable(absent, L"fixture", L"wrong") != E_FAIL);
            ::Microsoft::Terminal::Protocol::PaneCommandTarget::Creation ignored{};
            THROW_HR_IF(E_FAIL, commands.SplitPane({ absent }, ignored) != E_FAIL);
        }
    }

    inline winrt::fire_and_forget ColdBindHost::testSessions(com_ptr<TerminalPage> page)
    {
        using namespace Microsoft::Terminal::Settings::Model;
        using State = Microsoft::Terminal::TerminalConnection::ConnectionState;
        // Only the explicitly requested second page in this disposable
        // process may join the fixture, on the same UI dispatcher and owner.
        static std::weak_ptr<SessionHosts> awaiting;
        if (const auto hosts = awaiting.lock())
        {
            if (!hosts->other && hosts->page.Dispatcher().HasThreadAccess() && get_self<TerminalPage>(hosts->page)->_manager == page->_manager)
            {
                hosts->other = page.as<winrt::TerminalApp::TerminalPage>();
            }
            co_return;
        }
        const Windows::UI::Xaml::Controls::TextBlock report;
        Automation::SetAutomationId(report, L"SessionResult");
        page->InfoBarsPanel().Children().Append(report);
        com_ptr<ContentManager> owner;
        owner.copy_from(get_self<ContentManager>(page->_manager));
        const wchar_t* detail = L"";
        guid focusTarget{};
        unsigned focusPass{};
        const auto stage = [&](const wchar_t* step) {
            detail = L"";
            report.Text(step);
        };
        try
        {
            stage(L"Starting");
            const winrt::apartment_context ui;
            const auto deadline = GetTickCount64() + 18000;
            const auto ready = [](TerminalPage& host) {
                if (!host.IsLoaded() || !host._hostingHwnd || !host._WindowProperties.WindowId())
                {
                    return false;
                }
                const auto tab = host._GetFocusedTabImpl();
                const auto control = tab ? tab->GetActiveTerminalControl() : nullptr;
                return control && control.ConnectionState() == State::Connected;
            };
            while (!ready(*page))
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }
            THROW_HR_IF(E_UNEXPECTED, page->_tabs.Size() != 1 || owner->HasKeptSessions());
            const auto tab = page->_GetFocusedTabImpl();
            const auto first = tab->GetActiveTerminalControl().Connection().SessionId();
            const auto source = page.as<winrt::TerminalApp::TerminalPage>();
            const auto windowId = source.WindowProperties().WindowId();
            const auto dispatcher = source.Dispatcher();
            const auto eventHosts = std::make_shared<SessionHosts>(source, true);
            const ::Microsoft::Terminal::Protocol::TerminalServices services{ eventHosts->Bind() };
            const auto subscriptions = services.Subscriptions();
            const auto detached = std::make_shared<std::atomic<uint32_t>>();
            const auto keptEvents = page->_manager.DetachedSessionEvent(winrt::auto_revoke, [subscriptions, detached](auto&&, const hstring& json) {
                const auto payload = winrt::to_string(json);
                if (payload.find("fixture:ts4d") != std::string::npos)
                {
                    ++*detached;
                }
                subscriptions->Publish(payload);
            });
            const auto checkEvent = [&](TerminalPage& origin, const com_ptr<Tab>& target, const guid pane, const bool kept) {
                THROW_HR_IF(E_FAIL, target->_agentChipOverride != pane);
                // Retry registration on the UI thread after the MTA visit. A
                // duplicate VT bridge would enqueue the same envelope twice.
                services.Events().Observe();
                const auto queue = ::Microsoft::Terminal::Protocol::EventSubscriptions::CreateListener();
                subscriptions->Subscribe(queue, false);
                auto retire = wil::scope_exit([&]() noexcept { subscriptions->Unsubscribe(queue); });
                subscriptions->Subscribe(queue, false);
                const auto previous = detached->load();
                Json::Value params;
                params["tab_id"] = winrt::to_string(target->StableId());
                params["pane_id"] = winrt::to_string(winrt::to_hstring(pane));
                params["sequence"] = "fixture:ts4d";
                THROW_HR_IF(E_FAIL, !origin._RaiseProtocolEvent("vt_sequence", params));
                THROW_HR_IF(E_FAIL, detached->load() != previous + (kept ? 1u : 0u) || queue->size() != 1);
                std::string raw;
                Json::Value result;
                // The queue is local, populated synchronously and has no other consumer.
                THROW_HR_IF(E_FAIL, !queue->wait_pop(raw) || !::Microsoft::Terminal::Protocol::Parsing::ParseJson(raw, result));
                THROW_HR_IF(E_FAIL, result["type"] != "event" || result["method"] != "vt_sequence" || result["params"] != params);
            };
            stage(L"Splitting");
            Microsoft::Terminal::Protocol::TabCreationResult split{};
            co_await withPaneCommands(source, [first, &split](const auto& commands, const auto&) {
                THROW_IF_FAILED(commands.SplitPane({ first }, split));
            });
            THROW_HR_IF(E_FAIL, split.WindowId != windowId || split.TabId != 0);
            const auto id = split.SessionId;
            const auto leaf = tab->GetRootPane()->FindPaneBySessionId(id);
            THROW_HR_IF(E_UNEXPECTED, !leaf || first == id || !leaf->ContentId());
            const auto control = leaf->GetTerminalControl();
            const auto connection = control.Connection();
            const auto counter = [&] {
                const auto text = control.ReadEntireBuffer();
                const auto start = std::wstring_view{ text }.find(L"Counter ");
                return start == std::wstring_view::npos ? 0ul : std::wcstoul(text.c_str() + start + 8, nullptr, 10);
            };
            while (!counter())
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }
            const auto contentId = control.ContentId();
            const auto visible = co_await page->GetProtocolProcessStatus(id);
            const auto verify = [&](const Microsoft::Terminal::Protocol::ProcessStatus& legacy) {
                const auto snapshot = owner->TryGetSessionSnapshot(id);
                THROW_HR_IF(E_UNEXPECTED, !snapshot || snapshot->independent || snapshot->contentId != contentId || snapshot->sessionId != id);
                THROW_HR_IF(E_NOT_VALID_STATE, snapshot->process.state != State::Connected || snapshot->process.root.hasExitCode);
                THROW_HR_IF(E_FAIL, !visible.Pid || visible.Pid != snapshot->process.root.pid || legacy.Pid != visible.Pid);
                THROW_HR_IF(E_FAIL, legacy.SessionId != id || legacy.State != L"running" || legacy.HasExitCode);
            };
            verify(visible);
            const auto seed = [id](const auto& commands, const auto&) {
                THROW_IF_FAILED(commands.SetSessionVariable(id, L"fixture", L"kept"));
            };
            co_await withPaneCommands(source, seed);
            stage(L"Visible directory");
            co_await checkPaneDirectory(source, id, visible.Pid);
            stage(L"Hidden");
            THROW_HR_IF(E_FAIL, !tab->ApplyPaneVisibility(Tab::PaneAction::Hide, *leaf->ContentId()) || !leaf->IsHidden());
            const auto before = counter();
            while (counter() <= before)
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }
            const auto after = counter();
            const auto hidden = co_await page->GetProtocolProcessStatus(id);
            verify(hidden);
            co_await checkPaneDirectory(source, id, visible.Pid, SessionSurface::Hidden);
            THROW_HR_IF(E_FAIL, !leaf->IsHidden() || tab->GetActiveTerminalControl().Connection().SessionId() != first);

            stage(L"Hidden events");
            co_await postSessionChip(services.Events(), dispatcher, tab->StableId(), id);
            checkEvent(*page, tab, id, false);
            stage(L"Hidden commands");
            co_await withPaneCommands(source, [id](const auto& commands, const auto&) {
                Microsoft::Terminal::Protocol::TabCreationResult ignored{};
                THROW_HR_IF(E_FAIL, commands.SplitPane({ id }, ignored) != E_FAIL);
            });
            THROW_HR_IF(E_FAIL, !leaf->IsHidden() || tab->GetLeafPaneCount() != 2);
            co_await checkSessionInput(source, id, first, L'H');
            THROW_HR_IF(E_FAIL, !leaf->IsHidden() || tab->GetActiveTerminalControl().Connection().SessionId() != first);
            stage(L"Second window");
            awaiting = eventHosts;
            page->_OpenNewWindow(NewTerminalArgs{});
            while (!eventHosts->other || !ready(*get_self<TerminalPage>(eventHosts->other)))
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }
            awaiting.reset();
            const auto other = get_self<TerminalPage>(eventHosts->other);
            const auto otherWindow = other->_WindowProperties.WindowId();
            THROW_HR_IF(E_UNEXPECTED, !page->_hostingHwnd || page->_hostingHwnd == other->_hostingHwnd || !otherWindow || otherWindow == windowId);
            const auto otherTab = other->_GetFocusedTabImpl();
            const auto otherId = otherTab->GetActiveTerminalControl().Connection().SessionId();
            THROW_HR_IF(E_FAIL, otherId == guid{} || otherId == id || otherId == first);
            stage(L"Two-window routing");
            co_await postSessionChip(services.Events(), dispatcher, otherTab->StableId(), otherId);
            checkEvent(*other, otherTab, otherId, false);
            co_await postSessionChip(services.Events(), dispatcher, L"absent-tab", first);
            THROW_HR_IF(E_FAIL, tab->_agentChipOverride != id || otherTab->_agentChipOverride != otherId);
            const auto peer = co_await checkSessionWindows(services, windowId, id, otherId);
            THROW_HR_IF(E_UNEXPECTED, peer.SessionId == guid{} || peer.WindowId != windowId || page->_tabs.Size() != 2 || other->_tabs.Size() != 1);
            stage(L"Kept");
            const guid group{ tab->StableId() };
            tab->KeepRunning(true);
            THROW_HR_IF(E_FAIL, !page->_KeepTabRunning(tab));
            auto discard = wil::scope_exit([&]() noexcept {
                try
                {
                    owner->DiscardKeptGroup(group);
                }
                CATCH_LOG()
            });
            THROW_HR_IF(E_FAIL, page->_tabs.Size() != 1 || owner->KeptGroupForPane(id) != group);
            const auto kept = co_await page->GetProtocolProcessStatus(id);
            verify(kept);
            co_await checkPaneDirectory(source, id, visible.Pid, SessionSurface::Kept);
            stage(L"Kept events");
            const auto foreground = page->_GetFocusedTabImpl();
            co_await postSessionChip(services.Events(), dispatcher, tab->StableId(), first);
            checkEvent(*page, tab, first, true);
            THROW_HR_IF(E_FAIL, !foreground || foreground->_agentChipOverride || page->_GetFocusedTabImpl() != foreground || otherTab->_agentChipOverride != otherId);
            stage(L"Kept commands");
            co_await checkSessionInput(source, id, first, L'K');
            THROW_HR_IF(E_FAIL, owner->KeptGroupForPane(id) != group || page->_tabs.Size() != 1);

            // Ask the driver to identify both real HWNDs before closing just
            // the peer. Do not reuse that page in subsequent snapshots.
            const auto otherHwnd = *other->_hostingHwnd;
            report.Text(fmt::format(L"PEER main={} other={} windows={}/{}", reinterpret_cast<uintptr_t>(*page->_hostingHwnd), reinterpret_cast<uintptr_t>(otherHwnd), windowId, otherWindow));
            while (IsWindow(otherHwnd) || !other->_windowPanesShutdown)
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }
            eventHosts->other = nullptr;
            stage(L"Restoring");
            THROW_HR_IF(E_FAIL, !page->RestoreKeptGroup(group));
            discard.release();
            const auto restoredTab = page->_GetFocusedTabImpl();
            restoredTab->KeepRunning(false);
            const auto restored = restoredTab->GetRootPane()->FindPaneBySessionId(id);
            THROW_HR_IF(E_UNEXPECTED, owner->HasKeptSessions() || !restored || !restored->IsHidden() || !restored->ContentId());
            THROW_HR_IF(E_NOT_VALID_STATE, restored->GetTerminalControl().Connection() != connection || restored->GetTerminalControl().ContentId() != contentId);
            stage(L"Restored events");
            co_await postSessionChip(services.Events(), dispatcher, restoredTab->StableId(), id);
            checkEvent(*page, restoredTab, id, false);
            THROW_HR_IF(E_FAIL, !restored->IsHidden() || foreground->_agentChipOverride);
            stage(L"Focus hidden leaf");
            focusTarget = id;
            const auto target = restored->GetTerminalControl();
            const auto restoredKey = *restored->ContentId();
            // Exercise both the first reveal after transfer and repeated
            // reprojections. No command retries: every pass must select the
            // right leaf immediately and keep it selected across the reads.
            for (focusPass = 1; focusPass <= 3; ++focusPass)
            {
                if (focusPass > 1)
                {
                    detail = L"hide";
                    THROW_HR_IF(E_FAIL, !restoredTab->ApplyPaneVisibility(Tab::PaneAction::Hide, restoredKey));
                    THROW_HR_IF(E_FAIL, !restored->IsHidden() || restoredTab->GetActiveTerminalControl().Connection().SessionId() != first);
                }
                detail = L"dispatch";
                co_await withPaneCommands(source, [id](const auto& commands, const auto&) {
                    THROW_IF_FAILED(commands.FocusPane(id));
                });
                detail = L"selected leaf";
                THROW_HR_IF(E_FAIL, restored->IsHidden() || restoredTab->GetActivePane() != restored);
                detail = L"snapshot";
                const auto shown = co_await page->GetProtocolProcessStatus(id);
                verify(shown);
                if (focusPass == 1)
                {
                    // Variables belong to the pane, not the connection. Seed
                    // the restored leaf once; later reveals must preserve it.
                    detail = L"seed";
                    co_await withPaneCommands(source, seed);
                }
                co_await checkPaneDirectory(source, id, visible.Pid, SessionSurface::Live, {}, &detail);
                detail = L"after reads";
                THROW_HR_IF(E_FAIL, page->_GetFocusedTabImpl() != restoredTab || restoredTab->GetActivePane() != restored || restored->GetTerminalControl().Connection() != connection);
            }
            // Switch A -> B in one UI turn and let the real XAML events
            // drain. When A's GotFocus arrives late, even a temporary switch
            // of the model back to A would misroute a concurrent active read.
            detail = L"queued gain";
            unsigned lateGains{};
            {
                const auto adjacent = restoredTab->GetRootPane()->FindPaneBySessionId(first);
                THROW_HR_IF(E_FAIL, !adjacent || !adjacent->Id() || !restored->Id());
                const auto sibling = adjacent->GetTerminalControl();
                unsigned gainsA{}, gainsB{};
                bool retargeted{};
                const auto gotA = sibling.GotFocus(winrt::auto_revoke, [&](auto&&, auto&&) {
                    ++gainsA;
                    if (sibling.FocusState() == Windows::UI::Xaml::FocusState::Unfocused && ColdBindFocus::focused(target))
                    {
                        ++lateGains;
                        retargeted |= restoredTab->GetActivePane() != restored;
                    }
                });
                const auto gotB = target.GotFocus(winrt::auto_revoke, [&](auto&&, auto&&) { ++gainsB; });
                THROW_HR_IF(E_FAIL, !restoredTab->FocusPane(*adjacent->Id()) || restoredTab->GetActivePane() != adjacent || !ColdBindFocus::focused(sibling));
                THROW_HR_IF(E_FAIL, !restoredTab->FocusPane(*restored->Id()) || restoredTab->GetActivePane() != restored || !ColdBindFocus::focused(target));
                while (!gainsA || !gainsB)
                {
                    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                    co_await winrt::resume_after(std::chrono::milliseconds{ 10 });
                    co_await ui;
                }
                THROW_HR_IF(E_FAIL, retargeted || restoredTab->GetActivePane() != restored || !ColdBindFocus::focused(target));
            }
            focusTarget = {};
            stage(L"Close other tab");
            co_await withPaneCommands(source, [other = peer.SessionId](const auto& commands, const auto&) {
                THROW_IF_FAILED(commands.ClosePane(other));
            });
            while (page->_tabs.Size() != 1)
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }
            THROW_HR_IF(E_FAIL, page->_GetFocusedTabImpl() != restoredTab || restoredTab->GetActiveTerminalControl().Connection() != connection);

            stage(L"Independent");
            const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) }.parent_path();
            const auto early = std::filesystem::is_regular_file(directory / L".cold-bind-startup-close");
            const auto receipt = IndependentPreview::StartCounter(*owner, page->_settings, true);
            THROW_IF_FAILED(receipt.launch.result);
            const auto managed = receipt.launch.sessionId;
            auto close = wil::scope_exit([&]() noexcept { owner->CloseIndependent(managed); });
            wil::unique_handle root;
            {
                // Ready only proves reader setup. Require output from the actual
                // unbound client before testing the running-session lookup.
                const auto core = owner->TryLookupIndependent(managed).Core();
                THROW_IF_FAILED(core.Connection().as<Microsoft::Terminal::TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
                const auto marker = fmt::format(L"PID {}", receipt.launch.rootPid);
                while (!early && std::wstring_view{ core.ReadBufferTail(1, 96) }.find(marker) == std::wstring_view::npos)
                {
                    THROW_HR_IF(E_ABORT, WaitForSingleObject(root.get(), 0) != WAIT_TIMEOUT);
                    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                    co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                    co_await ui;
                }
            }
            const auto snapshot = owner->TryGetSessionSnapshot(managed);
            const auto absent = co_await page->GetProtocolProcessStatus(managed);
            THROW_HR_IF(E_UNEXPECTED, !snapshot || !snapshot->independent || snapshot->process.root.pid != receipt.launch.rootPid);
            THROW_HR_IF(E_FAIL, snapshot->independent->presentation != ContentManager::Presentation::Unbound || absent.SessionId != guid{});
            THROW_HR_IF(E_FAIL, snapshot->process.state != State::Connected || snapshot->process.root.hasExitCode);
            if (!early)
            {
                co_await checkPaneDirectory(source, id, visible.Pid, SessionSurface::Live, managed);
            }
            THROW_HR_IF(E_FAIL, !owner->CloseIndependent(managed));
            close.release();
            THROW_HR_IF(E_UNEXPECTED, owner->TryGetSessionSnapshot(managed).has_value());
            report.Text(fmt::format(L"Closing PID {} early={}", receipt.launch.rootPid, early));
            // Resource release does not mean process exit. The brief counter
            // runs for ten seconds; do not accept its natural expiry as Close.
            const auto stopping = GetTickCount64() + 6000;
            while (!receipt.released.wait(0) || WaitForSingleObject(root.get(), 0) != WAIT_OBJECT_0)
            {
                if (GetTickCount64() >= stopping)
                {
                    report.Text(fmt::format(L"Closing PID {} early={} released={} wait={}", receipt.launch.rootPid, early, receipt.released.wait(0), WaitForSingleObject(root.get(), 0)));
                    THROW_HR(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                }
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }

            DWORD code{};
            THROW_IF_WIN32_BOOL_FALSE(GetExitCodeProcess(root.get(), &code));
            THROW_HR_IF(E_FAIL, code == 0);

            // Now let window close keep the restored tree. The driver signals
            // only after it has counted zero hosting HWNDs for this process.
            const auto prefix = fmt::format(L"Local\\WT.SessionSmoke.{}.", GetCurrentProcessId());
            wil::unique_event zero, passed;
            zero.create(wil::EventOptions::None, (prefix + L"zero").c_str());
            passed.create(wil::EventOptions::None, (prefix + L"passed").c_str());
            const guid retained{ restoredTab->StableId() };
            restoredTab->KeepRunning(true);
            report.Text(fmt::format(L"READY visible/hidden/kept/restored pid={} session={} count={}->{} independent={} not a pane early={} exit={:08X} directory=9 commands=6 events=H/K/R ACK-H ACK-K focus=3 late={}",
                                    visible.Pid,
                                    to_hstring(id).c_str(),
                                    before,
                                    after,
                                    receipt.launch.rootPid,
                                    early,
                                    code,
                                    lateGains));
            const auto closing = GetTickCount64() + 18000;
            while (!zero.wait(0))
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= closing);
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }
            const auto pages = owner->KeptPages();
            THROW_HR_IF(E_FAIL, !page->_windowPanesShutdown || pages.Size() != 1 || owner->KeptGroupForPane(id) != retained);
            THROW_HR_IF(E_FAIL, owner->HasIndependentLifetime() != S_FALSE || owner->TryGetSessionSnapshot(managed));
            const auto windowless = co_await pages.GetAt(0).GetProtocolProcessStatus(id);
            verify(windowless);
            co_await checkPaneDirectory(pages.GetAt(0), id, visible.Pid, SessionSurface::Windowless);
            eventHosts->live = false;
            co_await postSessionChip(services.Events(), dispatcher, restoredTab->StableId(), first);
            checkEvent(*page, restoredTab, first, true);
            co_await checkSessionInput(pages.GetAt(0), id, first, L'Z');
            owner->DiscardKeptGroup(retained);
            THROW_HR_IF(E_FAIL, owner->HasKeptSessions() || owner->TryGetSessionSnapshot(id));
            passed.SetEvent();
        }
        catch (...)
        {
            const auto hr = static_cast<unsigned>(wil::ResultFromCaughtException());
            std::wstring focus;
            if (focusTarget != guid{})
            {
                const auto current = page->_GetFocusedTabImpl();
                const auto root = current ? current->GetRootPane() : nullptr;
                const auto leaf = root ? root->FindPaneBySessionId(focusTarget) : nullptr;
                const auto host = current ? current->Content() : nullptr;
                focus = fmt::format(L" pass={} member={} hidden={} selected={} loaded={} host={}x{}",
                                    focusPass,
                                    !!leaf,
                                    leaf && leaf->IsHidden(),
                                    leaf && current->GetActivePane() == leaf,
                                    leaf && leaf->GetRootElement().IsLoaded(),
                                    host ? host.ActualWidth() : 0,
                                    host ? host.ActualHeight() : 0);
            }
            report.Text(fmt::format(L"FAIL {} {} hr={:08X}{}", report.Text().c_str(), detail, hr, focus));
        }
    }
}
