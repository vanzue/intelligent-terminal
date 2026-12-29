// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Opt-in portable Debug host only. Use the real split tree, kept group and
// page dispatcher. The only profile in this fixture runs HeadlessCounter.
namespace winrt::TerminalApp::implementation
{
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
            report.Text(fmt::format(L"READY visible/hidden/kept/restored pid={} session={} count={}->{} independent={} not a pane early={} exit={:08X}",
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
