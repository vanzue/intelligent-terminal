// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../../TerminalApp/ProtocolPageSource.h"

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
        const winrt::TerminalApp::TerminalPage& page;
        const bool live;

        SessionHosts(const winrt::TerminalApp::TerminalPage& source, const bool visible) noexcept :
            page{ source }, live{ visible } {}
        size_t Count() const noexcept override { return live ? 1 : 0; }
        int64_t Activated(size_t) const noexcept override { return 1; }
        bool Describe(const size_t index, Directory::Window& info) const override
        {
            THROW_HR_IF(E_BOUNDS, index >= Count());
            info.WindowId = page.WindowProperties().WindowId();
            info.Title = page.WindowProperties().WindowNameForDisplay();
            info.TabCount = page.TabCount();
            return true;
        }
        void VisitPage(const size_t index, const Directory::Current& visit) const override
        {
            THROW_HR_IF(E_BOUNDS, index >= Count());
            ::Microsoft::Terminal::Protocol::ProtocolPageSource::VisitCurrent(page.WindowProperties().WindowId(), page, visit);
        }
    };

    // Use the actual MTA adapter and projected page methods. The synchronous
    // reader must never wait on the same dispatcher that supplies its answers.
    inline Windows::Foundation::IAsyncAction checkPaneDirectory(winrt::TerminalApp::TerminalPage page, guid id, uint32_t pid, SessionSurface surface = SessionSurface::Live, guid absent = {})
    {
        using Directory = ::Microsoft::Terminal::Protocol::PaneDirectory;
        const auto windowId = page.WindowProperties().WindowId();
        co_await winrt::resume_background();
        const SessionHosts hosts{ page, surface != SessionSurface::Windowless };
        const auto directory = ::Microsoft::Terminal::Protocol::ProtocolPageSource::Bind([&] { return std::array{ page }; }, [&](const auto& visit) { visit(hosts); });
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
        THROW_IF_FAILED(directory.GetProcessStatus(id, status));
        THROW_HR_IF(E_FAIL, status.Pid != pid || status.State != L"running" || status.HasExitCode);
        THROW_IF_FAILED(directory.ReadPaneOutput(id, {}, 3, output));
        THROW_HR_IF(E_FAIL, !output.LineCount || output.LineCount > 3 || std::wstring_view{ output.Content }.find(fmt::format(L"PID {}", pid)) == std::wstring_view::npos);
        THROW_IF_FAILED(directory.ReadPaneOutput(id, L"last_prompt", 0, output));
        THROW_HR_IF(E_FAIL, output.HasMarks || !output.Content.empty());
        THROW_IF_FAILED(directory.GetSessionVariable(id, L"fixture", variable));
        THROW_HR_IF(E_FAIL, !variable.Exists || variable.Name != L"fixture" || variable.Value != L"kept");
        THROW_IF_FAILED(directory.GetSessionVariable(id, L"missing", variable));
        THROW_HR_IF(E_FAIL, variable.Exists || !variable.Value.empty());
        Directory::Windows windows;
        Directory::Pane active;
        Directory::Profiles profiles;
        Directory::ContextResult context;
        Directory::ContextFailure failure;
        THROW_IF_FAILED(directory.ListWindows(windows));
        THROW_IF_FAILED(directory.GetPaneContext({ id, true, 4, 160 }, context, failure));
        const auto kept = surface == SessionSurface::Kept || surface == SessionSurface::Windowless;
        THROW_HR_IF(E_FAIL, context.info.Pane.SessionId != id || context.info.Pane.WindowId != windowId || context.info.Pane.Pid != pid || context.background != kept);
        THROW_HR_IF(E_FAIL, std::wstring_view{ context.info.Content }.find(fmt::format(L"PID {}", pid)) == std::wstring_view::npos);
        if (hosts.live)
        {
            THROW_HR_IF(E_FAIL, windows.size() != 1 || windows.front().WindowId != windowId || !windows.front().IsFocused || !windows.front().TabCount);
            THROW_IF_FAILED(directory.ListProfiles(profiles));
            THROW_HR_IF(E_FAIL, std::ranges::none_of(profiles, [](const auto& profile) { return profile.IsDefault && profile.Id != guid{}; }));
            THROW_IF_FAILED(directory.GetActivePane(active));
            THROW_HR_IF(E_FAIL, active.WindowId != windowId || active.SessionId == guid{});
            THROW_HR_IF(E_FAIL, (kept || surface == SessionSurface::Hidden) && active.SessionId == id);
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
        }
    }

    inline winrt::fire_and_forget ColdBindHost::testSessions(com_ptr<TerminalPage> page)
    {
        using namespace Microsoft::Terminal::Settings::Model;
        using State = Microsoft::Terminal::TerminalConnection::ConnectionState;
        const Windows::UI::Xaml::Controls::TextBlock report;
        Automation::SetAutomationId(report, L"SessionResult");
        page->InfoBarsPanel().Children().Append(report);
        com_ptr<ContentManager> owner;
        owner.copy_from(get_self<ContentManager>(page->_manager));
        const auto stage = [&](const wchar_t* step) { report.Text(step); };
        try
        {
            stage(L"Starting");
            const winrt::apartment_context ui;
            const auto deadline = GetTickCount64() + 18000;
            while (!page->IsLoaded() || !page->_GetFocusedTabImpl() || !page->_GetFocusedTabImpl()->GetActiveTerminalControl() ||
                   page->_GetFocusedTabImpl()->GetActiveTerminalControl().ConnectionState() != State::Connected)
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                co_await winrt::resume_after(std::chrono::milliseconds{ 50 });
                co_await ui;
            }
            THROW_HR_IF(E_UNEXPECTED, page->_tabs.Size() != 1 || owner->HasKeptSessions());
            const auto tab = page->_GetFocusedTabImpl();
            const auto first = tab->GetActiveTerminalControl().Connection().SessionId();
            stage(L"Splitting");
            const auto split = co_await page->SplitProtocolPane(first, SplitDirection::Right, .5f, NewTerminalArgs{}, false);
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
            const auto source = page.as<winrt::TerminalApp::TerminalPage>();
            THROW_HR_IF(E_FAIL, !co_await page->SetProtocolSessionVariable(id, L"fixture", L"kept"));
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

            stage(L"Kept");
            const auto peer = co_await page->CreateProtocolTab(NewTerminalArgs{}, false);
            THROW_HR_IF(E_UNEXPECTED, peer.SessionId == guid{} || page->_tabs.Size() != 2);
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

            stage(L"Restoring");
            THROW_HR_IF(E_FAIL, !page->RestoreKeptGroup(group));
            discard.release();
            const auto restoredTab = page->_GetFocusedTabImpl();
            restoredTab->KeepRunning(false);
            const auto restored = restoredTab->GetRootPane()->FindPaneBySessionId(id);
            THROW_HR_IF(E_UNEXPECTED, owner->HasKeptSessions() || !restored || !restored->IsHidden() || !restored->ContentId());
            THROW_HR_IF(E_NOT_VALID_STATE, restored->GetTerminalControl().Connection() != connection || restored->GetTerminalControl().ContentId() != contentId);
            THROW_HR_IF(E_FAIL, !restoredTab->ApplyPaneVisibility(Tab::PaneAction::Restore, *restored->ContentId()) || restored->IsHidden());
            const auto shown = co_await page->GetProtocolProcessStatus(id);
            verify(shown);
            // Variables belong to the pane, not the connection. Seed the
            // restored leaf independently instead of asserting migration.
            THROW_HR_IF(E_FAIL, !co_await page->SetProtocolSessionVariable(id, L"fixture", L"kept"));
            co_await checkPaneDirectory(source, id, visible.Pid);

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
            report.Text(fmt::format(L"READY visible/hidden/kept/restored pid={} session={} count={}->{} independent={} not a pane early={} exit={:08X} directory=9",
                                    visible.Pid,
                                    to_hstring(id).c_str(),
                                    before,
                                    after,
                                    receipt.launch.rootPid,
                                    early,
                                    code));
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
            owner->DiscardKeptGroup(retained);
            THROW_HR_IF(E_FAIL, owner->HasKeptSessions() || owner->TryGetSessionSnapshot(id));
            passed.SetEvent();
        }
        catch (...)
        {
            report.Text(fmt::format(L"FAIL {} hr={:08X}", report.Text().c_str(), static_cast<unsigned>(wil::ResultFromCaughtException())));
        }
    }
}
