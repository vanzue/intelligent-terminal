// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ColdBindTrace.h"
#include "../../TerminalApp/BasicPaneEvents.h"
#include "../../TerminalApp/Tab.h"

extern "C" {
ColdBindTrace ColdBindObservations;
}

namespace winrt::TerminalApp::implementation
{
    // One ordinary TerminalPage, one native fixture, one fixed-size destination.
    // Not TerminalPaneContent: neither tab shutdown nor a failed activation may
    // close the borrowed client. No command handling or input delegation.
    struct ColdBindHost
    {
        using Control = Microsoft::Terminal::Control::TermControl;
        using Content = Microsoft::Terminal::Control::ControlInteractivity;
        using Trace = ColdBindTrace;
        using Queue = Windows::System::DispatcherQueue;
        using Button = Windows::UI::Xaml::Controls::Button;
        using Automation = Windows::UI::Xaml::Automation::AutomationProperties;
        using Settings = Microsoft::Terminal::Settings::Model::CascadiaSettings;

        struct Leaf : implements<Leaf, IPaneContent>, BasicPaneEvents
        {
            guid id{ ::Microsoft::Console::Utils::CreateGuid() };
            Windows::UI::Xaml::Controls::Grid root;
            Windows::UI::Xaml::FrameworkElement GetRoot() const { return root; }
            void UpdateSettings(const Settings&) {}
            Windows::Foundation::Size MinimumSize() const { return {}; }
            void Focus(Windows::UI::Xaml::FocusState) {}
            void Close() { root.Children().Clear(); }
            Microsoft::Terminal::Settings::Model::INewContentArgs GetNewTerminalArgs(BuildStartupKind) const { return nullptr; }
            hstring Title() const { return L"Cold bind"; }
            uint64_t TaskbarState() const { return 0; }
            uint64_t TaskbarProgress() const { return 0; }
            bool ReadOnly() const { return false; }
            hstring Icon() const { return {}; }
            Windows::Foundation::IReference<Windows::UI::Color> TabColor() const { return nullptr; }
            Windows::UI::Xaml::Media::Brush BackgroundBrush() const { return nullptr; }
        };

        static void Install(TerminalPage& page)
        {
            const auto probe = std::make_shared<ColdBindHost>();
            static std::weak_ptr<ColdBindHost> current;
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, probe->trace.validate != nullptr);
            current = probe;
            probe->pageRef = page.get_weak();
            probe->trace.validate = []() noexcept -> HRESULT {
                try
                {
                    const auto self = current.lock();
                    RETURN_HR_IF(RO_E_CLOSED, !self || !self->binding.generation);
                    const auto host = self->pageRef.get();
                    RETURN_HR_IF(RO_E_CLOSED, !host || host->_windowPanesShutdown);
                    self->verifyTarget(*host);
                    bool readOnly{};
                    const auto content = get_self<ContentManager>(host->_manager)->ResolveIndependentView(self->binding, readOnly);
                    return content && content == self->original && !readOnly ? S_OK : RO_E_CLOSED;
                }
                CATCH_RETURN()
            };
            Automation::SetAutomationId(probe->status, L"ColdResult");
            probe->status.Text(L"Starting cold-bind test");
            probe->next.IsEnabled(false);
            probe->next.Click([weak = std::weak_ptr{ probe }](auto&&, auto&&) {
                if (const auto self = weak.lock())
                {
                    self->inspected = true;
                }
            });
            page.InfoBarsPanel().Children().Append(IndependentPreview::Line(probe->status, probe->next));
            probe->timer.Interval(std::chrono::milliseconds{ 40 });
            probe->timer.Tick([weak = page.get_weak(), probe](auto&&, auto&&) {
                const auto host = weak.get();
                try
                {
                    THROW_HR_IF(RO_E_CLOSED, !host || host->_windowPanesShutdown);
                    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() > probe->deadline);
                    if (!probe->step(*host, *get_self<ContentManager>(host->_manager)))
                    {
                        return;
                    }
                }
                catch (...)
                {
                    const auto hr = wil::ResultFromCaughtException();
                    if (host)
                    {
                        probe->cleanup(*host);
                    }
                    probe->status.Text(fmt::format(L"FAIL stage={} hr={:08X} {}", probe->stage, static_cast<unsigned>(hr), probe->report()));
                }
                probe->timer.Stop();
                probe->timer = nullptr;
            });
            probe->timer.Start();
        }

        void launch(TerminalPage& page, ContentManager& owner)
        {
            const auto nonce = ::Microsoft::Console::Utils::GuidToPlainString(::Microsoft::Console::Utils::CreateGuid());
            const auto prefix = L"Local\\WT.Grid." + nonce;
            ack.create(wil::EventOptions::None, (prefix + L".ack").c_str());
            resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
            const auto dir = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) }.parent_path();
            mismatch = std::filesystem::exists(dir / L".cold-bind-mismatch");
            const auto settings = Microsoft::Terminal::Settings::TerminalSettings::CreateWithNewTerminalArgs(page._settings, nullptr).DefaultSettings();
            const Windows::Foundation::Collections::ValueSet recipe;
            const hstring args[]{ L"owner fixture" };
            const hstring env[]{ L"GRID_PROBE=120x40", L"GRID_LITERAL=%SystemRoot%", L"GRID_EMPTY=", L"tmp", hstring{ L"GRID_OWNER_BARRIER=" + nonce } };
            recipe.Insert(L"applicationOutputOnly", box_value(true));
            recipe.Insert(L"nativeExecutable", box_value(hstring{ (dir / L"HeadlessConptyClient.exe").c_str() }));
            recipe.Insert(L"nativeArguments", Windows::Foundation::PropertyValue::CreateStringArray(args));
            recipe.Insert(L"nativeEnvironment", Windows::Foundation::PropertyValue::CreateStringArray(env));
            recipe.Insert(L"startingDirectory", box_value(hstring{ dir.c_str() }));
            recipe.Insert(L"initialCols", box_value(120u));
            recipe.Insert(L"initialRows", box_value(40u));
            receipt = owner.StartIndependent(*settings, recipe, 120, 40);
            THROW_IF_FAILED(receipt.launch.result);
            original = owner.TryLookupIndependent(receipt.launch.sessionId);
            connection = original.Core().Connection();
            THROW_IF_FAILED(connection.as<Microsoft::Terminal::TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(process.addressof()));
        }

        void verifyLive(ContentManager& owner)
        {
            const auto core = original.Core();
            const auto cursor = core.CursorPosition();
            THROW_HR_IF(RO_E_CLOSED, owner.TryLookupIndependent(receipt.launch.sessionId) != original || original.Id() != receipt.contentId);
            THROW_HR_IF(E_UNEXPECTED, core.Connection() != connection || connection.SessionId() != receipt.launch.sessionId);
            THROW_HR_IF(E_ABORT, GetProcessId(process.get()) != receipt.launch.rootPid || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT);
            THROW_HR_IF(E_BOUNDS, core.ViewWidth() != 120 || core.ViewHeight() != 40 || cursor.X != 8 || cursor.Y != 2);
            THROW_HR_IF(E_FAIL, std::wstring_view{ core.ReadEntireBuffer() }.find(L"ABxyE") == std::wstring_view::npos);
            THROW_HR_IF(E_UNEXPECTED, trace.starts != 1 || trace.grids != 1 || trace.resizes != 1 || trace.focus || trace.inputs || trace.writes != writes);
        }

        void verifyTarget(TerminalPage& page)
        {
            DWORD pid{};
            THROW_HR_IF(RO_E_CLOSED, page._hostingHwnd != hwnd || !GetWindowThreadProcessId(hwnd, &pid) || pid != GetCurrentProcessId());
            THROW_HR_IF(RO_E_CLOSED, page._WindowProperties.WindowId() != number || !page.IsLoaded());
            THROW_HR_IF(E_BOUNDS, page._tabs.Size() != 2 || page._GetTabIndex(*tab) != 1u || tab->GetRootPane() != pane || tab->GetLeafPaneCount() != 1);
            THROW_HR_IF(E_UNEXPECTED, pane->GetContent() != *leaf || guid{ tab->StableId() } != target.tabId || leaf->id != target.leafId);
        }

        void remove(TerminalPage& page, ContentManager& owner)
        {
            if (binding.generation)
            {
                THROW_HR_IF(E_UNEXPECTED, owner.DetachIndependent(binding) != S_OK);
                binding = {};
            }
            if (view)
            {
                view.CursorVisibility(Microsoft::Terminal::Control::CursorDisplayState::Default);
                view.OwningHwnd(0);
                view.Detach();
                view.Close();
                view = nullptr;
            }
            if (tab && page._GetTabIndex(*tab))
            {
                page._RemoveTab(*tab, true);
            }
            tab = nullptr;
            pane.reset();
            leaf = nullptr;
        }

        void cleanup(TerminalPage& page) noexcept
        try
        {
            const auto owner = get_self<ContentManager>(page._manager);
            LOG_IF_FAILED(owner->AbortIndependent(claim));
            remove(page, *owner);
            if (receipt.contentId)
            {
                owner->CloseIndependent(receipt.launch.sessionId);
            }
        }
        CATCH_LOG()

        std::wstring report() const
        {
            const auto presented = trace.presented.load();
            const auto ready = presented != E_PENDING;
            return fmt::format(L"pid={} id={} start={} grid={} resize={} input={} focus={} tabs={} views={} layout={:08X} panel={:08X} present={:08X} {}x{} glyphs={:X} ink={:X} cursor={},{}",
                               receipt.launch.rootPid,
                               to_hstring(receipt.launch.sessionId).c_str(),
                               trace.starts.load(),
                               trace.grids.load(),
                               trace.resizes.load(),
                               trace.inputs.load(),
                               trace.focus.load(),
                               trace.tabs.load(),
                               trace.controls.load(),
                               static_cast<unsigned>(trace.layout.load()),
                               static_cast<unsigned>(trace.panel.load()),
                               static_cast<unsigned>(presented),
                               ready ? trace.width : 0,
                               ready ? trace.height : 0,
                               ready ? trace.glyphs : 0,
                               ready ? trace.ink : 0,
                               ready ? trace.cursorX : 0,
                               ready ? trace.cursorY : 0);
        }

        bool step(TerminalPage& page, ContentManager& owner)
        {
            const auto id = receipt.launch.sessionId;
            switch (stage)
            {
            case 0:
                if (!page.IsLoaded() || !page._hostingHwnd || !page._GetFocusedTabImpl() || !page._WindowProperties.WindowId())
                {
                    return false;
                }
                THROW_HR_IF(E_UNEXPECTED, page._tabs.Size() != 1 || trace.tabs != 1);
                hwnd = *page._hostingHwnd;
                number = page._WindowProperties.WindowId();
                window = owner.CreateIndependentWindow(number);
                shell = page._GetFocusedTabImpl();
                launch(page, owner);
                break;
            case 1:
                if (!ack.wait(0))
                {
                    THROW_HR_IF(E_ABORT, WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT);
                    return false;
                }
                deadline = GetTickCount64() + 7500; // Fail before the fixture's own 10 s barrier.
                writes = trace.writes.load();
                verifyLive(owner);
                // Abandon a real candidate before insertion. No live control,
                // selection, HWND ownership, redraw or tab startup work.
                for (const auto abort : { true, false })
                {
                    leaf = make_self<Leaf>();
                    target = { window, window->Revision(), ::Microsoft::Console::Utils::CreateGuid(), leaf->id };
                    THROW_IF_FAILED(owner.ClaimIndependent(id, target, claim));
                    pane = std::make_shared<Pane>(*leaf, true);
                    tab = make_self<Tab>(pane, to_hstring(target.tabId));
                    if (abort)
                    {
                        THROW_HR_IF(E_UNEXPECTED, owner.AbortIndependent(claim) != S_OK);
                        remove(page, owner);
                        THROW_HR_IF(E_UNEXPECTED, trace.tabs != 1 || page._GetFocusedTabImpl() != shell || page._tabs.Size() != 1);
                    }
                }
                // Skip _CreateNewTabFromPane's shell integration work. Insert
                // only the empty IPaneContent, in the background, before commit.
                page._InitializeTab(tab, 1, true);
                break;
            case 2:
            {
                verifyTarget(page);
                verifyLive(owner);
                const auto core = original.Core();
                THROW_HR_IF(E_UNEXPECTED, trace.controls || trace.atlas.load() || core.SwapChainHandle() || core.OwningHwnd());
                THROW_HR_IF(E_UNEXPECTED, page._GetFocusedTabImpl() != shell || trace.tabs != 2);
                if (!leaf->root.IsLoaded())
                {
                    return false;
                }
                const auto dpi = GetDpiForWindow(hwnd);
                const auto pixels = Control::GetProposedDimensions(core.Settings(), dpi, mismatch ? 119 : 120, 40);
                THROW_HR_IF(E_BOUNDS, !dpi || pixels.Width <= 0 || pixels.Height <= 0);
                verifyTarget(page);
                THROW_IF_FAILED(owner.CommitIndependent(claim, target, binding));
                bool readOnly{};
                const auto active = owner.ResolveIndependentView(binding, readOnly);
                THROW_HR_IF(E_UNEXPECTED, !active || active != original || readOnly);
                view = Control{ active };
                view.IsTabStop(false);
                view.IsHitTestVisible(false);
                // Do not fake focus to observe a visible cursor. Remove the host
                // inhibitor only; the client's VT visibility still takes priority.
                view.CursorVisibility(Microsoft::Terminal::Control::CursorDisplayState::Shown);
                view.Width(pixels.Width * 96.0 / dpi);
                view.Height(pixels.Height * 96.0 / dpi);
                view.OwningHwnd(reinterpret_cast<uint64_t>(hwnd));
                Automation::SetAutomationId(view, L"ColdTerminal");
                leaf->root.Children().Append(view);
                THROW_HR_IF(E_UNEXPECTED, !page._SelectTab(1));
                break;
            }
            case 3:
            {
                THROW_IF_FAILED(trace.validate());
                verifyLive(owner);
                THROW_HR_IF(E_UNEXPECTED, trace.controls != 1 || view.Connection() != connection || view.ContentId() != receipt.contentId);
                THROW_HR_IF(E_UNEXPECTED, view.OwningHwnd() != reinterpret_cast<uint64_t>(hwnd));
                if (trace.layout == E_PENDING)
                {
                    return false;
                }
                if (mismatch)
                {
                    // This is a failed presentation AFTER commit, not a failed
                    // claim. Explicitly detach, then test the same client.
                    THROW_HR_IF(E_FAIL, trace.layout != HRESULT_FROM_WIN32(ERROR_BAD_LENGTH) || trace.atlas.load() || trace.panels || trace.attempts);
                    remove(page, owner);
                    break;
                }
                THROW_IF_FAILED(trace.layout.load());
                if (trace.panel == E_PENDING || trace.presented == E_PENDING || !view.IsLoaded() || page._GetFocusedTabImpl() != tab)
                {
                    return false;
                }
                THROW_IF_FAILED(trace.readback);
                THROW_HR_IF(E_FAIL, trace.presented != S_OK || trace.panel != S_OK || trace.panels != 1 || !original.Core().SwapChainHandle() || tab->Content().Opacity() != 1 || view.ActualWidth() <= 0 || view.ActualHeight() <= 0);
                if (!inspected)
                {
                    status.Text(L"FRAME " + report());
                    next.IsEnabled(true);
                    return false;
                }
                next.IsEnabled(false);
                const auto previous = binding;
                remove(page, owner);
                bool readOnly{};
                THROW_HR_IF(E_FAIL, owner.ResolveIndependentView(previous, readOnly) || owner.DetachIndependent(previous) != S_FALSE);
                break;
            }
            case 4:
                THROW_HR_IF(E_FAIL, trace.validate() != RO_E_CLOSED);
                verifyLive(owner);
                THROW_HR_IF(E_FAIL, original.Core().OwningHwnd() || original.Core().SwapChainHandle() || original.Core().ForceCursorVisible());
                THROW_HR_IF(E_FAIL, page._tabs.Size() != 1 || page._GetFocusedTabImpl() != shell);
                resume.SetEvent(); // Only now may the client send the second CPR and END-42.
                deadline = GetTickCount64() + 12000;
                break;
            case 5:
            {
                const auto core = original.Core();
                const auto grid = core.as<Microsoft::Terminal::Control::IHeadlessControl>();
                if (!grid->FinalizedAtMs() || WaitForSingleObject(process.get(), 0) != WAIT_OBJECT_0)
                {
                    return false;
                }
                DWORD code{};
                THROW_IF_WIN32_BOOL_FALSE(GetExitCodeProcess(process.get(), &code));
                THROW_HR_IF(E_FAIL, code || grid->HeadlessDrainStatus() != Microsoft::Terminal::TerminalConnection::DrainStatus::Complete);
                THROW_HR_IF(E_FAIL, std::wstring_view{ core.ReadEntireBuffer() }.find(L"END-42") == std::wstring_view::npos || owner.IndependentCharges().peakCells != 12000);
                THROW_HR_IF(E_FAIL, !owner.CloseIndependent(id));
                original = nullptr;
                connection = nullptr;
                break;
            }
            case 6:
                if (!receipt.released.wait(0))
                {
                    return false;
                }
                THROW_HR_IF(E_FAIL, owner.IndependentCharges().records || owner.IndependentCharges().cells);
                status.Text((mismatch ? L"PASS rejected END-42 closed " : L"PASS detached END-42 closed ") + report());
                return true;
            }
            ++stage;
            return false;
        }

        weak_ref<TerminalPage> pageRef;
        Trace& trace{ ColdBindObservations };
        Windows::System::DispatcherQueueTimer timer{ Queue::GetForCurrentThread().CreateTimer() };
        Windows::UI::Xaml::Controls::TextBlock status;
        Button next{ IndependentPreview::Action(L"Release", L"ColdRelease") };
        bool inspected{}, mismatch{};
        unsigned stage{}, writes{};
        uint64_t deadline{ GetTickCount64() + 18000 };
        HWND hwnd{};
        uint64_t number{};
        wil::unique_event ack, resume;
        wil::unique_handle process;
        ContentManager::IndependentStart receipt;
        ContentManager::IndependentClaim claim;
        ContentManager::IndependentBinding binding;
        ContentManager::IndependentTarget target;
        std::shared_ptr<ContentManager::IndependentWindow> window;
        com_ptr<Tab> shell, tab;
        std::shared_ptr<Pane> pane;
        com_ptr<Leaf> leaf;
        Content original{ nullptr };
        Microsoft::Terminal::TerminalConnection::ITerminalConnection connection{ nullptr };
        Control view{ nullptr };
    };
}
