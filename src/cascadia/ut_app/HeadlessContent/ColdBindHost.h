// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ColdBindTrace.h"
#include "ColdBindInteraction.h"
#include "../../TerminalApp/IndependentSplit.h"
#include "../../TerminalApp/Tab.h"

extern "C" {
ColdBindTrace ColdBindObservations;
}

namespace winrt::TerminalApp::implementation
{
    // One native fixture and one or two fixed-size destinations on the same dispatcher.
    // Not TerminalPaneContent: neither tab shutdown nor a failed activation may
    // close the borrowed client. No command handling or input delegation.
    struct ColdBindHost : std::enable_shared_from_this<ColdBindHost>
    {
        using Control = Microsoft::Terminal::Control::TermControl;
        using Content = Microsoft::Terminal::Control::ControlInteractivity;
        using Trace = ColdBindTrace;
        using Queue = Windows::System::DispatcherQueue;
        using Button = Windows::UI::Xaml::Controls::Button;
        using Automation = Windows::UI::Xaml::Automation::AutomationProperties;
        using Leaf = IndependentPaneContent;

        explicit ColdBindHost(Trace& observations = ColdBindObservations) :
            trace{ observations } {}

        enum class Lifecycle
        {
            None,
            CloseWindow,
            Exit,
            Retry
        };
        static constexpr unsigned retryCycles = 6;

        struct Manual;
        struct Workspace;
        struct Background;
        static bool installManual(TerminalPage& page);
        static winrt::fire_and_forget testSessions(com_ptr<TerminalPage> page);

        static void Install(TerminalPage& page)
        {
            const auto dir = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) }.parent_path();
            if (std::filesystem::is_regular_file(dir / L".cold-bind-session-smoke") && std::filesystem::is_regular_file(dir / L".cold-bind-test"))
            {
                testSessions(page.get_strong());
                return;
            }
            if (installManual(page))
            {
                return;
            }
            static std::weak_ptr<ColdBindHost> current;
            if (const auto existing = current.lock())
            {
                // The explicit in-process request is the only permitted second
                // window. Do not start a second client, timer or owner.
                THROW_HR_IF(E_ILLEGAL_METHOD_CALL, !existing->dispatcher.HasThreadAccess() || !existing->waitingForWindow);
                const auto first = existing->pageRef.get();
                THROW_HR_IF(RO_E_CLOSED, !first || first.get() == &page || page._manager != first->_manager);
                existing->waitingForWindow = false;
                existing->destination = page.get_weak();
                existing->addHeader(page);
                return;
            }
            const auto probe = std::make_shared<ColdBindHost>();
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, probe->trace.validate != nullptr);
            current = probe;
            probe->trace.ownerThread = GetCurrentThreadId();
            probe->pageRef = page.get_weak();
            probe->trace.validate = [](const uint64_t generation) noexcept -> HRESULT {
                try
                {
                    const auto self = current.lock();
                    RETURN_HR_IF(RO_E_CLOSED, !self || !generation || self->binding.generation != generation);
                    const auto host = self->pageRef.get();
                    RETURN_HR_IF(RO_E_CLOSED, !host || host->_windowPanesShutdown);
                    self->verifyTarget(*host);
                    bool readOnly{};
                    const auto content = get_self<ContentManager>(host->_manager)->ResolveIndependentView(self->binding, readOnly);
                    return content && content == self->original && !readOnly ? S_OK : RO_E_CLOSED;
                }
                CATCH_RETURN()
            };
            probe->addHeader(page);
            probe->timer.Interval(std::chrono::milliseconds{ 40 });
            probe->timer.Tick([probe](auto&&, auto&&) {
                const auto host = probe->pageRef.get();
                try
                {
                    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() > probe->deadline);
                    if (probe->resize && probe->resize.Status() == Windows::Foundation::AsyncStatus::Started)
                    {
                        if (probe->trace.resizePaused && probe->stage == Stage::Resizing)
                        {
                            probe->duringResize();
                        }
                        return;
                    }
                    THROW_HR_IF(RO_E_CLOSED, !host || host->_windowPanesShutdown);
                    if (!probe->step(*host, *get_self<ContentManager>(host->_manager)))
                    {
                        return;
                    }
                }
                catch (...)
                {
                    const auto hr = wil::ResultFromCaughtException();
                    if (probe->trace.resumeResize)
                    {
                        probe->trace.resumeResize.SetEvent();
                    }
                    if (const auto live = host && !host->_windowPanesShutdown ? host : probe->survivor.get())
                    {
                        probe->cleanup(*live);
                    }
                    probe->status.Text(fmt::format(L"FAIL stage={} hr={:08X} {}", static_cast<unsigned>(probe->stage), static_cast<unsigned>(hr), probe->report()));
                }
                probe->timer.Stop();
                probe->timer = nullptr;
            });
            probe->timer.Start();
        }

        void addHeader(TerminalPage& page)
        {
            status = Windows::UI::Xaml::Controls::TextBlock{};
            Automation::SetAutomationId(status, L"ColdResult");
            status.Text(L"Waiting for retained terminal");
            next = IndependentPreview::Action(L"Release", L"ColdRelease");
            next.IsEnabled(false);
            next.Click([weak = weak_from_this()](const auto& sender, auto&&) {
                if (const auto self = weak.lock(); self && self->next == sender && self->next.IsEnabled())
                {
                    self->inspected = true;
                }
            });
            page.InfoBarsPanel().Children().Append(IndependentPreview::Line(status, next));
        }

        void launch(TerminalPage& page, ContentManager& owner)
        {
            const auto nonce = ::Microsoft::Console::Utils::GuidToPlainString(::Microsoft::Console::Utils::CreateGuid());
            const auto prefix = L"Local\\WT.Grid." + nonce;
            ack.create(wil::EventOptions::None, (prefix + L".ack").c_str());
            resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
            const auto dir = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) }.parent_path();
            if (std::filesystem::exists(dir / L".cold-bind-closewindow"))
            {
                lifecycle = Lifecycle::CloseWindow;
            }
            else if (std::filesystem::exists(dir / L".cold-bind-exit"))
            {
                lifecycle = Lifecycle::Exit;
            }
            else if (std::filesystem::exists(dir / L".cold-bind-retry"))
            {
                lifecycle = Lifecycle::Retry;
            }
            mismatch = std::filesystem::exists(dir / L".cold-bind-mismatch");
            reflow = std::filesystem::exists(dir / L".cold-bind-reflow");
            rebind = reflow || std::filesystem::exists(dir / L".cold-bind-rebind");
            interaction.enabled = std::filesystem::exists(dir / L".cold-bind-interaction");
            interaction.focus.enabled = std::filesystem::exists(dir / L".cold-bind-focus");
            THROW_HR_IF(E_INVALIDARG, interaction.focus.enabled && !interaction.enabled);
            THROW_HR_IF(E_INVALIDARG, interaction.enabled && (!rebind || mismatch || lifecycle != Lifecycle::None));
            const auto settings = Microsoft::Terminal::Settings::TerminalSettings::CreateWithNewTerminalArgs(page._settings, nullptr).DefaultSettings();
            const Windows::Foundation::Collections::ValueSet recipe;
            const auto role = lifecycle == Lifecycle::Exit ? L"resize exit" : reflow ? L"reflow fixture" : rebind ? L"rebind fixture" : L"owner fixture";
            const auto interactiveRole = interaction.focus.enabled ? (reflow ? L"focus reflow" : L"focus fixture") : (reflow ? L"interaction reflow" : L"interaction fixture");
            const hstring args[]{ interaction.enabled ? interactiveRole : role };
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
            const auto longRow = reflow && trace.returning;
            const auto cursorX = longRow && !trace.reflowed ? 89 : trace.returning ? 9 : 8;
            const auto cursorY = longRow ? (trace.reflowed ? 6 : 5) : trace.returning ? 3 : 2;
            THROW_HR_IF(E_BOUNDS, core.ViewWidth() != (trace.reflowed ? 80 : 120) || core.ViewHeight() != (trace.reflowed ? 25 : 40));
            THROW_HR_IF(E_BOUNDS, cursor.X != cursorX || cursor.Y != cursorY);
            const auto text = core.ReadEntireBuffer();
            THROW_HR_IF(E_FAIL, std::wstring_view{ text }.find(L"ABxyE") == std::wstring_view::npos);
            THROW_HR_IF(E_FAIL, (std::wstring_view{ text }.find(L"NEW42") != std::wstring_view::npos) != trace.returning);
            THROW_HR_IF(E_FAIL, (std::wstring_view{ text }.find(L"WRAP5") != std::wstring_view::npos) != longRow);
            interaction.verify(trace, text);
            THROW_HR_IF(E_UNEXPECTED, trace.starts != 1 || trace.grids != 1 || trace.resizes != (trace.reflowed ? 2u : 1u) || trace.writes != writes);
        }

        // Split/close may promote a surviving leaf into a different Pane.
        // Resolve by the layout's content key and the original IPaneContent.
        std::shared_ptr<Pane> installedLeaf() const
        {
            if (!tab || !leaf || !tab->GetRootPane())
            {
                return nullptr;
            }
            if (layoutId)
            {
                // An initially single-pane tab can subsequently be split.
                return IndependentSplit::Find(tab, layoutId, leaf);
            }
            const auto current = tab->GetRootPane();
            return current->GetContent() == *leaf ? current : nullptr;
        }

        bool hidden() const
        {
            const auto current = installedLeaf();
            return current && current->IsHidden();
        }

        void verifyTarget(TerminalPage& page)
        {
            DWORD pid{};
            THROW_HR_IF(RO_E_CLOSED, page._hostingHwnd != hwnd || !GetWindowThreadProcessId(hwnd, &pid) || pid != GetCurrentProcessId());
            THROW_HR_IF(RO_E_CLOSED, page._WindowProperties.WindowId() != number || !page.IsLoaded());
            const auto index = page._GetTabIndex(*tab);
            THROW_HR_IF(E_BOUNDS, !index || tab->GetRootPane() != pane || tab->GetLeafPaneCount() != 1);
            // The exact two-tab topology is a B2–B7 test assertion, not an
            // admission rule for interactive windows or the background list.
            THROW_HR_IF(E_BOUNDS, !trace.manual && (page._tabs.Size() != 2 || *index != 1u));
            THROW_HR_IF(E_UNEXPECTED, pane->GetContent() != *leaf || guid{ tab->StableId() } != target.tabId || leaf->id != target.leafId);
        }

        // B4 uses a real, empty XAML leaf with no padding or scrollbar. Only
        // its measured size, not the proposed dimensions, may drive reflow.
        std::pair<uint32_t, uint32_t> measureDestination(TerminalPage& page)
        {
            THROW_IF_FAILED(trace.validate(binding.generation));
            THROW_HR_IF(E_UNEXPECTED, page._GetFocusedTabImpl() != tab || !leaf->root.IsLoaded() || view || trace.atlas.load() || trace.controls != 1);
            const auto dpi = GetDpiForWindow(hwnd);
            THROW_HR_IF(E_BOUNDS, !dpi);
            const auto cell = Control::GetProposedDimensions(original.Core().Settings(), dpi, 1, 1);
            const auto width = std::lround(leaf->root.ActualWidth() * dpi / 96.0);
            const auto height = std::lround(leaf->root.ActualHeight() * dpi / 96.0);
            THROW_HR_IF(E_BOUNDS, cell.Width <= 0 || cell.Height <= 0 || width != 80 * cell.Width || height != 25 * cell.Height);
            return { static_cast<uint32_t>(width / cell.Width), static_cast<uint32_t>(height / cell.Height) };
        }

        void remove(TerminalPage& page, ContentManager& owner, const bool focusedDetach = false, const bool closingWindow = false)
        {
            if (focusedDetach)
            {
                THROW_IF_FAILED(trace.validate(binding.generation));
                THROW_HR_IF(E_FAIL, !ColdBindFocus::focused(view) || !ColdBindFocus::textOwner(view, true));
            }
            if (binding.generation)
            {
                THROW_HR_IF(E_UNEXPECTED, owner.DetachIndependent(binding) != S_OK);
                binding = {};
            }
            if (leaf)
            {
                leaf->Disarm();
                if (leaf->Closed())
                {
                    view = nullptr; // Explicit pane close already released this presentation.
                }
            }
            if (view)
            {
                view.CursorVisibility(Microsoft::Terminal::Control::CursorDisplayState::Default);
                view.OwningHwnd(0);
                view.Detach();
                if (focusedDetach)
                {
                    // Check before Close: destruction must not be what removes
                    // the TSF provider or sends the last focus-out report.
                    THROW_HR_IF(E_FAIL, !ColdBindFocus::textOwner(view, false));
                    ++interaction.focus.reports;
                    ++writes;
                    verifyLive(owner);
                }
                view.Close();
                view = nullptr;
            }
            // During window close leave the inert leaf to normal tab shutdown.
            // Removing a last tab here could reenter the window-close path.
            if (closingWindow && leaf)
            {
                leaf->root.Children().Clear();
            }
            else if (tab && page._GetTabIndex(*tab))
            {
                if (layoutId)
                {
                    // A deliberate last-view detach must not look like the
                    // user closing the final tab. Window X skips this branch.
                    if (beforeLastDetach && page._tabs.Size() == 1 && installedLeaf() == tab->GetRootPane())
                    {
                        beforeLastDetach(page);
                    }
                    IndependentSplit::Remove(page, tab, layoutId, leaf);
                }
                else
                {
                    page._RemoveTab(*tab, true);
                }
            }
            layoutId = 0;
            tab = nullptr;
            pane.reset();
            leaf = nullptr;
        }

        void cleanup(TerminalPage& page) noexcept
        try
        {
            const auto owner = get_self<ContentManager>(page._manager);
            LOG_IF_FAILED(owner->AbortIndependent(claim));
            if (!resize)
            {
                remove(page, *owner);
            }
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
            return fmt::format(L"pid={} id={} window={} binding={} start={} grid={} resize={} input={} focus={} tabs={} views={} reflow={} sync={} writes={}/{} engines={} retired={} retries={} layout={:08X} panel={:08X} present={:08X} {}x{} {}glyphs={:X} ink={:X} cursor={},{}",
                               receipt.launch.rootPid,
                               to_hstring(receipt.launch.sessionId).c_str(),
                               number,
                               trace.binding,
                               trace.starts.load(),
                               trace.grids.load(),
                               trace.resizes.load(),
                               trace.inputs.load(),
                               trace.focus.load(),
                               trace.tabs.load(),
                               trace.controls.load(),
                               trace.reflowed ? 1 : 0,
                               syncWrites,
                               trace.writes.load(),
                               writes,
                               trace.engines.load(),
                               trace.retired.load(),
                               retries,
                               static_cast<unsigned>(trace.layout.load()),
                               static_cast<unsigned>(trace.panel.load()),
                               static_cast<unsigned>(presented),
                               ready ? trace.width : 0,
                               ready ? trace.height : 0,
                               interaction.focus.enabled ? fmt::format(L"reports={} restored={} ", interaction.focus.reports, interaction.focus.restored) : std::wstring{},
                               ready ? trace.glyphs : 0,
                               ready ? trace.ink : 0,
                               ready ? trace.cursorX : 0,
                               ready ? trace.cursorY : 0);
        }

        void challengePrevious(ContentManager& owner)
        {
            bool readOnly{};
            THROW_HR_IF(E_FAIL, trace.validate(previousBinding.generation) != RO_E_CLOSED || owner.ResolveIndependentView(previousBinding, readOnly));
            THROW_HR_IF(E_FAIL, owner.DetachIndependent(previousBinding) != S_FALSE || binding.generation != previousBinding.generation + 2);
            // Exercise calls on the actual retired control, not a synthesized
            // generation. They must never reach B's core, HWND or writer.
            const auto reject = [](auto action) {
                try
                {
                    action();
                }
                catch (const hresult_error& error)
                {
                    return error.code() == RO_E_CLOSED;
                }
                return false;
            };
            const auto ownerRejected = reject([&] { previousView.OwningHwnd(0); });
            const auto inputRejected = reject([&] { previousView.SendInput(L"stale"); });
            const auto rawRejected = reject([&] { previousView.RawWriteString(L"stale"); });
            const auto previewRejected = reject([&] { previousView.PreviewInput(L"stale"); });
            const auto charRejected = !previousView.RawWriteChar(L'X', 0, {});
            const auto keyRejected = !previousView.RawWriteKeyEvent(VK_RETURN, 0x1c, {}, true);
            const auto pasteRejected = reject([&] { previousPaste.HandleClipboardData(L"stale"); });
            if (interaction.enabled)
            {
                const auto top = view.ScrollOffset();
                previousView.ScrollViewport(0);
                const auto wheel = previousView.as<Microsoft::Terminal::Control::IMouseWheelListener>();
                THROW_HR_IF(E_FAIL, wheel.OnMouseWheel({}, { 0, WHEEL_DELTA }, false, false, false) || view.ScrollOffset() != top);
            }
            previousPaste = nullptr;
            previousView.CursorVisibility(Microsoft::Terminal::Control::CursorDisplayState::Default);
            previousView.Detach();
            previousView.Close();
            previousView = nullptr;
            THROW_HR_IF(E_ACCESSDENIED, !ownerRejected || !inputRejected || !rawRejected || !previewRejected || !charRejected || !keyRejected || !pasteRejected);
            THROW_HR_IF(E_FAIL, !original.Core().ForceCursorVisible() || view.OwningHwnd() != reinterpret_cast<uint64_t>(hwnd));
            THROW_IF_FAILED(trace.validate(binding.generation));
            verifyLive(owner);
        }

        enum class Stage
        {
            Launch,
            Prepare,
            Commit,
            Inspect,
            Detached,
            Finish,
            Released,
            AwaitOutput,
            AwaitDestination,
            Measure,
            Resizing,
            AwaitSize,
            AwaitCursor,
            Present,
            WindowClosed,
            ClientExited,
            AwaitInteraction,
            RequestFocus,
            AwaitFocus,
            Selection,
            AwaitShell
        };

        // The worker is parked after submitting the signal, without holding
        // the grid lock. Never wait on a process, window or pipe on this thread.
        void duringResize()
        {
            const auto first = survivor.get();
            THROW_HR_IF(RO_E_CLOSED, !first || first->_windowPanesShutdown);
            const auto owner = get_self<ContentManager>(first->_manager);
            THROW_HR_IF(E_UNEXPECTED, trace.controls != 1 || trace.resizes != 2 || trace.atlas.load() || trace.panels || trace.attempts);
            if (!raceStarted)
            {
                // A committed binding is not ready to present while its size
                // is unsettled. No second resize or detach can overtake it.
                bool readOnly{};
                THROW_HR_IF(E_FAIL, owner->ResolveIndependentView(binding, readOnly));
                THROW_HR_IF(E_FAIL, owner->DetachIndependent(binding) != HRESULT_FROM_WIN32(ERROR_BUSY));
                bool busy{};
                try
                {
                    (void)owner->ResizeIndependent(binding, 120, 40);
                }
                catch (const wil::ResultException& error)
                {
                    busy = error.GetErrorCode() == HRESULT_FROM_WIN32(ERROR_BUSY);
                }
                THROW_HR_IF(E_FAIL, !busy);
                raceStarted = true;
                if (lifecycle == Lifecycle::Exit)
                {
                    resume.SetEvent(); // The fixture exits without waiting for a CPR.
                }
                else
                {
                    status.Text(L"RESIZING " + report()); // Driver closes only B.
                }
                return;
            }
            if (lifecycle == Lifecycle::CloseWindow)
            {
                if (IsWindow(hwnd))
                {
                    return;
                }
                // B's HWND really disappeared. Its committed leaf follows the
                // ordinary explicit-close policy. Report via A, not the dead UI.
                pageRef = survivor;
                status = survivorStatus;
                next = nullptr;
                tab = shell = nullptr;
                pane.reset();
                leaf = nullptr;
                owner->InvalidateIndependentLayout(window, true);
                bool readOnly{};
                const auto id = receipt.launch.sessionId;
                THROW_HR_IF(E_FAIL, owner->TryLookupIndependent(id) || owner->ResolveIndependentView(binding, readOnly) || owner->IndependentViewGeneration(id));
                THROW_HR_IF(E_FAIL, owner->CloseIndependent(id) || owner->DetachIndependent(binding) != S_FALSE);
                THROW_HR_IF(E_FAIL, receipt.released.wait(0) || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT || owner->IndependentCharges().cells != 5600);
                binding = {};
                stage = Stage::WindowClosed;
            }
            else
            {
                const auto grid = original.Core().as<Microsoft::Terminal::Control::IHeadlessControl>();
                if (!grid->FinalizedAtMs() || WaitForSingleObject(process.get(), 0) != WAIT_OBJECT_0)
                {
                    return;
                }
                stage = Stage::ClientExited;
            }
            THROW_HR_IF(E_FAIL, !trace.resizePaused || resize.Status() != Windows::Foundation::AsyncStatus::Started);
            trace.resumeResize.SetEvent();
        }

        void verifyInterruptedResize(ContentManager& owner)
        {
            const HRESULT result = resize.GetResults();
            resize = nullptr;
            trace.resumeResize.reset();
            THROW_HR_IF(E_FAIL, !raceStarted || result != RO_E_CLOSED || trace.resizePaused || trace.controls != 1 || trace.resizes != 2 || trace.inputs || trace.focus);
            THROW_HR_IF(E_FAIL, trace.atlas.load() || trace.panels || trace.attempts || trace.layout != E_PENDING || trace.engines != 1 || trace.retired != 1);
            if (stage == Stage::ClientExited)
            {
                using namespace Microsoft::Terminal;
                DWORD code{};
                THROW_IF_WIN32_BOOL_FALSE(GetExitCodeProcess(process.get(), &code));
                const auto core = original.Core();
                const auto grid = core.as<Microsoft::Terminal::Control::IHeadlessControl>();
                com_ptr<Microsoft::Terminal::Control::IFinalScreen> screen;
                bool readOnly{};
                THROW_HR_IF(E_FAIL, code || connection.as<TerminalConnection::IConptyDrain>()->TransportEnd() != TerminalConnection::DrainStatus::TransportEof);
                THROW_HR_IF(E_FAIL, grid->HeadlessDrainStatus() != TerminalConnection::DrainStatus::DeliveryFailed || grid->GetFinalScreen(screen.put()) != HRESULT_FROM_WIN32(ERROR_NO_DATA) || screen);
                THROW_HR_IF(E_FAIL, owner.ResolveIndependentView(binding, readOnly) || owner.TryLookupIndependent(receipt.launch.sessionId) != original);
                THROW_HR_IF(E_FAIL, core.ViewWidth() != 80 || core.ViewHeight() != 25 || core.OwningHwnd() || core.SwapChainHandle() || std::wstring_view{ core.ReadEntireBuffer() }.find(L"EXIT-42") == std::wstring_view::npos);
            }
        }

        bool step(TerminalPage& page, ContentManager& owner)
        {
            const auto id = receipt.launch.sessionId;
            auto& focus = interaction.focus;
            switch (stage)
            {
            case Stage::Launch:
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
                stage = Stage::Prepare;
                break;
            case Stage::Prepare:
                if (!trace.returning && !ack.wait(0))
                {
                    THROW_HR_IF(E_ABORT, WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT);
                    return false;
                }
                if (!trace.returning)
                {
                    deadline = GetTickCount64() + 7500; // Before the client's first barrier expires.
                    writes = trace.writes.load();
                }
                verifyLive(owner);
                if (focus.enabled)
                {
                    focus.shell = make_weak(shell->GetActiveTerminalControl());
                }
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
                        THROW_HR_IF(E_UNEXPECTED, trace.tabs != (trace.returning ? 3u : 1u) + retries || page._GetFocusedTabImpl() != shell || page._tabs.Size() != 1);
                    }
                }
                // Skip _CreateNewTabFromPane's shell integration work. Insert
                // only the empty IPaneContent, in the background, before commit.
                page._InitializeTab(tab, 1, true);
                stage = Stage::Commit;
                break;
            case Stage::Commit:
            {
                verifyTarget(page);
                verifyLive(owner);
                const auto core = original.Core();
                THROW_HR_IF(E_UNEXPECTED, trace.controls != (trace.returning ? 1u : 0u) + retries || trace.atlas.load() || core.SwapChainHandle() || core.OwningHwnd());
                THROW_HR_IF(E_UNEXPECTED, page._GetFocusedTabImpl() != shell || trace.tabs != (trace.returning ? 4u : 2u) + retries);
                if (!leaf->root.IsLoaded())
                {
                    return false;
                }
                THROW_IF_FAILED(owner.CommitIndependent(claim, target, binding));
                if (trace.binding)
                {
                    const ContentManager::IndependentBinding stale{ id, receipt.contentId, trace.binding };
                    THROW_HR_IF(E_FAIL, binding.generation != trace.binding + 2 || owner.DetachIndependent(stale) != S_FALSE);
                }
                trace.binding = binding.generation;
                THROW_IF_FAILED(trace.validate(binding.generation));
                if (reflow && trace.returning && !trace.reflowed)
                {
                    const auto dpi = GetDpiForWindow(hwnd);
                    THROW_HR_IF(E_BOUNDS, !dpi);
                    const auto pixels = Control::GetProposedDimensions(core.Settings(), dpi, 80, 25);
                    leaf->root.Width(pixels.Width * 96.0 / dpi);
                    leaf->root.Height(pixels.Height * 96.0 / dpi);
                    THROW_HR_IF(E_UNEXPECTED, !page._SelectTab(1));
                    stage = Stage::Measure;
                    break;
                }
                stage = Stage::Present;
                break;
            }
            case Stage::Measure:
            {
                verifyLive(owner);
                const auto [columns, rows] = measureDestination(page);
                if (lifecycle == Lifecycle::CloseWindow || lifecycle == Lifecycle::Exit)
                {
                    trace.resumeResize.create();
                }
                resize = owner.ResizeIndependent(binding, columns, rows);
                stage = Stage::Resizing;
                break;
            }
            case Stage::WindowClosed:
            case Stage::ClientExited:
                verifyInterruptedResize(owner);
                if (stage == Stage::ClientExited)
                {
                    remove(page, owner);
                    THROW_HR_IF(E_FAIL, !owner.CloseIndependent(id));
                }
                original = nullptr;
                connection = nullptr;
                deadline = GetTickCount64() + 12000;
                stage = Stage::Released;
                break;
            case Stage::Resizing:
            {
                THROW_HR_IF(E_FAIL, trace.resumeResize); // The forced race must win.
                const HRESULT result = resize.GetResults();
                resize = nullptr;
                THROW_IF_FAILED(result);
                THROW_HR_IF(E_UNEXPECTED, result != S_OK || trace.resizes != 2 || trace.writes != writes);
                measureDestination(page);
                const auto charge = owner.IndependentCharges();
                THROW_HR_IF(E_FAIL, charge.cells != 5600 || charge.peakCells != 12800);
                // Submission alone is not confirmation. Ask the client to
                // observe its own console size before querying the cursor.
                resume.SetEvent();
                stage = Stage::AwaitSize;
                break;
            }
            case Stage::AwaitSize:
            case Stage::AwaitCursor:
                THROW_IF_FAILED(trace.validate(binding.generation));
                if (!ack.wait(0))
                {
                    THROW_HR_IF(E_ABORT, WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT);
                    return false;
                }
                if (stage == Stage::AwaitSize)
                {
                    // A resize marks ConPTY's cursor dirty. The console size
                    // read can synchronize it with a DSR of its own. Count it
                    // separately so it cannot satisfy the client's later DSR.
                    syncWrites = trace.writes.load() - writes;
                    // A may already have an acknowledged input batch. No
                    // additional view input is permitted during the resize.
                    THROW_HR_IF(E_UNEXPECTED, syncWrites > 1 || trace.inputs != interaction.expectedInputs() || trace.focus != focus.gains());
                    writes += syncWrites;
                    measureDestination(page);
                    resume.SetEvent();
                    stage = Stage::AwaitCursor;
                    break;
                }
                ++writes; // Exactly one client CPR, no repaint.
                trace.reflowed = true;
                if (lifecycle == Lifecycle::Retry)
                {
                    deadline = GetTickCount64() + 25000;
                }
                verifyLive(owner);
                stage = Stage::Present;
                break;
            case Stage::Present:
            {
                THROW_IF_FAILED(trace.validate(binding.generation));
                verifyLive(owner);
                if (trace.reflowed && !retries)
                {
                    measureDestination(page);
                }
                else
                {
                    THROW_HR_IF(E_UNEXPECTED, page._GetFocusedTabImpl() != shell);
                }
                const auto dpi = GetDpiForWindow(hwnd);
                const auto columns = (trace.reflowed ? 80 : 120) - (rejectSize() ? 1 : 0);
                const auto pixels = Control::GetProposedDimensions(original.Core().Settings(), dpi, columns, trace.reflowed ? 25 : 40);
                THROW_HR_IF(E_BOUNDS, !dpi || pixels.Width <= 0 || pixels.Height <= 0);
                THROW_IF_FAILED(trace.validate(binding.generation));
                view = Control{ original };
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
                if (!trace.reflowed || retries)
                {
                    THROW_HR_IF(E_UNEXPECTED, !page._SelectTab(1));
                }
                stage = Stage::Inspect;
                break;
            }
            case Stage::RequestFocus:
                THROW_IF_FAILED(trace.validate(binding.generation));
                if (!view.IsLoaded() || page._GetFocusedTabImpl() != tab)
                {
                    return false;
                }
                // This test IPaneContent is not a TerminalPaneContent. Request
                // focus explicitly only for the selected, committed control.
                if (!focus.focused(view))
                {
                    focus.request(view);
                }
                stage = Stage::AwaitFocus;
                break;
            case Stage::AwaitFocus:
                THROW_IF_FAILED(trace.validate(binding.generation));
                THROW_HR_IF(E_FAIL, page._GetFocusedTabImpl() != tab);
                if (!focus.arrived(view, true, interaction.expectedInputs(), writes))
                {
                    return false;
                }
                if (focus.reports % 4 == 1)
                {
                    focus.drag(original, view, trace);
                    verifyLive(owner);
                    focus.arm(binding, L"selection");
                    status.Text(L"SELECTED " + report());
                    stage = Stage::Selection;
                }
                else
                {
                    // Reselecting this same tab must not reset its selection.
                    focus.verifySelection(view, trace);
                    original.Core().ClearSelection();
                    THROW_HR_IF(E_FAIL, view.HasSelection());
                    inspected = true;
                    stage = Stage::Inspect;
                }
                break;
            case Stage::Selection:
                THROW_IF_FAILED(trace.validate(binding.generation));
                verifyLive(owner);
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_STATE), !focus.focused(view));
                THROW_HR_IF(E_UNEXPECTED, !focus.textOwner(view, true));
                focus.verifySelection(view, trace);
                if (!focus.acknowledged())
                {
                    return false;
                }
                THROW_HR_IF(E_FAIL, !page._SelectTab(0));
                stage = Stage::AwaitShell;
                break;
            case Stage::AwaitShell:
                THROW_IF_FAILED(trace.validate(binding.generation));
                if (page._GetFocusedTabImpl() != shell || !focus.shellFocused(shell->GetActiveTerminalControl()) ||
                    !focus.arrived(view, false, interaction.expectedInputs(), writes))
                {
                    return false;
                }
                verifyLive(owner);
                THROW_HR_IF(E_FAIL, !page._SelectTab(1));
                stage = Stage::RequestFocus;
                break;
            case Stage::AwaitInteraction:
                THROW_IF_FAILED(trace.validate(binding.generation));
                THROW_HR_IF(E_ABORT, WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT);
                if (!ack.wait(0))
                {
                    return false;
                }
                // The client read the entire event sequence, printed its own
                // receipt, read the cursor reply and parked again.
                ++interaction.receipts;
                writes += interaction.batchSize() + 1;
                verifyLive(owner);
                if (focus.enabled)
                {
                    focus.arm(binding, L"receipt");
                    status.Text(L"RECEIVED " + report());
                }
                stage = Stage::Inspect;
                break;
            case Stage::Inspect:
            {
                THROW_IF_FAILED(trace.validate(binding.generation));
                verifyLive(owner);
                THROW_HR_IF(E_UNEXPECTED, trace.controls != (trace.returning ? 2u : 1u) + retries || view.Connection() != connection || view.ContentId() != receipt.contentId);
                THROW_HR_IF(E_UNEXPECTED, view.OwningHwnd() != reinterpret_cast<uint64_t>(hwnd));
                if (trace.layout == E_PENDING)
                {
                    return false;
                }
                if (previousView)
                {
                    challengePrevious(owner);
                }
                if (rejectSize())
                {
                    // This is a failed presentation AFTER commit, not a failed
                    // claim. Explicitly detach, then test the same client.
                    THROW_HR_IF(E_FAIL, trace.layout != HRESULT_FROM_WIN32(ERROR_BAD_LENGTH) || trace.atlas.load() || trace.panels || trace.attempts);
                    remove(page, owner);
                    stage = Stage::Detached;
                    break;
                }
                THROW_IF_FAILED(trace.layout.load());
                if (trace.panel == E_PENDING || trace.presented == E_PENDING || !view.IsLoaded() || page._GetFocusedTabImpl() != tab)
                {
                    return false;
                }
                THROW_IF_FAILED(trace.readback);
                THROW_HR_IF(E_FAIL, trace.presented != S_OK || trace.panel != S_OK || trace.panels != 1 || !original.Core().SwapChainHandle() || tab->Content().Opacity() != 1 || view.ActualWidth() <= 0 || view.ActualHeight() <= 0);
                if (focus.enabled && interaction.received(trace))
                {
                    if (!focus.acknowledged())
                    {
                        return false;
                    }
                    inspected = true;
                }
                if (!inspected)
                {
                    status.Text((interaction.received(trace) ? L"RECEIVED " : L"FRAME ") + report());
                    next.IsEnabled(true);
                    return false;
                }
                next.IsEnabled(false);
                if (interaction.enabled && !interaction.received(trace))
                {
                    // UIA has checked this generation's silent first frame.
                    // Keep the view mounted until the native receipt is read.
                    if (focus.enabled && focus.reports % 4 == 0)
                    {
                        inspected = false;
                        stage = Stage::RequestFocus;
                        break;
                    }
                    interaction.exercise(owner, binding, view, trace);
                    inspected = false;
                    stage = Stage::AwaitInteraction;
                    deadline = GetTickCount64() + 12000;
                    resume.SetEvent();
                    break;
                }
                const auto previous = binding;
                if (rebind && !trace.returning && lifecycle == Lifecycle::None)
                {
                    // Park a real paste completion without accessing the system
                    // clipboard. Deliver it only once B owns the same content.
                    const auto revoke = view.PasteFromClipboard(auto_revoke, [this](auto&&, const auto& args) { previousPaste = args; });
                    view.PasteTextFromClipboard();
                    THROW_HR_IF_NULL(E_UNEXPECTED, previousPaste);
                    previousBinding = binding;
                    previousView = view;
                }
                remove(page, owner, focus.enabled);
                bool readOnly{};
                THROW_HR_IF(E_FAIL, owner.ResolveIndependentView(previous, readOnly) || owner.DetachIndependent(previous) != S_FALSE);
                stage = Stage::Detached;
                break;
            }
            case Stage::Detached:
                THROW_HR_IF(E_FAIL, trace.validate(trace.binding) != RO_E_CLOSED);
                verifyLive(owner);
                THROW_HR_IF(E_FAIL, original.Core().OwningHwnd() || original.Core().SwapChainHandle() || original.Core().ForceCursorVisible());
                THROW_HR_IF(E_FAIL, page._tabs.Size() != 1 || page._GetFocusedTabImpl() != shell);
                if (focus.enabled)
                {
                    if (!focus.shellFocused(shell->GetActiveTerminalControl()))
                    {
                        return false;
                    }
                    ++focus.restored;
                }
                THROW_HR_IF(E_FAIL, trace.atlas.load() || trace.engines != trace.retired || owner.IndependentCharges().records != 1);
                if (lifecycle == Lifecycle::Retry && trace.reflowed && retries < retryCycles)
                {
                    // The first B failed at 79 columns. Reclaim the same record
                    // at its actual 80 columns, then cycle without another resize.
                    THROW_HR_IF(E_FAIL, trace.engines != 1 + retries || owner.IndependentCharges().cells != 5600);
                    ++retries;
                    trace.beginRebind();
                    inspected = false;
                    status.Text(L"RETRY");
                    stage = Stage::Prepare;
                    break;
                }
                deadline = GetTickCount64() + 12000;
                if (rebind && !trace.returning)
                {
                    trace.beginRebind();
                    inspected = false;
                    stage = Stage::AwaitOutput;
                }
                else
                {
                    stage = Stage::Finish;
                }
                resume.SetEvent(); // Output advances only in the unbound interval.
                return false;
            case Stage::Finish:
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
                THROW_HR_IF(E_FAIL, std::wstring_view{ core.ReadEntireBuffer() }.find(L"END-42") == std::wstring_view::npos || owner.IndependentCharges().peakCells != (reflow ? 12800u : 12000u));
                THROW_HR_IF(E_FAIL, !owner.CloseIndependent(id));
                original = nullptr;
                connection = nullptr;
                stage = Stage::Released;
                break;
            }
            case Stage::Released:
            {
                if (!receipt.released.wait(0) || WaitForSingleObject(process.get(), 0) != WAIT_OBJECT_0)
                {
                    return false;
                }
                const auto usage = owner.IndependentCharges();
                THROW_HR_IF(E_FAIL, usage.records || usage.cells || usage.rowBytes || usage.imageBytes || trace.engines != trace.retired || trace.atlas.load());
                THROW_HR_IF(E_FAIL, interaction.enabled && (interaction.receipts != 2 || trace.inputs != interaction.expectedInputs() || trace.writes != writes + 1));
                THROW_HR_IF(E_FAIL, focus.enabled && (focus.reports != 8 || focus.restored != 2 || trace.focus != 4));
                const auto result = focus.enabled ? L"PASS focus END-42 closed " :
                                    interaction.enabled ? L"PASS interaction END-42 closed " :
                                    lifecycle == Lifecycle::CloseWindow ? L"PASS window closed " :
                                    lifecycle == Lifecycle::Exit ? L"PASS exit incomplete " :
                                    lifecycle == Lifecycle::Retry ? L"PASS retried END-42 closed " :
                                    mismatch ? L"PASS rejected END-42 closed " : L"PASS detached END-42 closed ";
                status.Text(result + report());
                return true;
            }
            case Stage::AwaitOutput:
                if (!ack.wait(0))
                {
                    return false;
                }
                writes = trace.writes.load();
                verifyLive(owner);
                THROW_HR_IF(E_FAIL, original.Core().OwningHwnd() || original.Core().SwapChainHandle());
                status.Text(L"DETACHED NEW42");
                if (lifecycle == Lifecycle::CloseWindow || lifecycle == Lifecycle::Exit)
                {
                    survivor = pageRef;
                    survivorStatus = status;
                }
                waitingForWindow = true;
                stage = Stage::AwaitDestination;
                page._OpenNewWindow(Microsoft::Terminal::Settings::Model::NewTerminalArgs{});
                break;
            case Stage::AwaitDestination:
            {
                const auto other = destination.get();
                if (waitingForWindow || !other || !other->IsLoaded() || !other->_hostingHwnd || !other->_GetFocusedTabImpl())
                {
                    return false;
                }
                THROW_HR_IF(E_UNEXPECTED, other->_manager != page._manager || other->_hostingHwnd == hwnd || other->_WindowProperties.WindowId() == number);
                THROW_HR_IF(E_FAIL, page._tabs.Size() != 1 || page._GetFocusedTabImpl() != shell || other->_tabs.Size() != 1);
                verifyLive(owner);
                owner.InvalidateIndependentLayout(window, true);
                pageRef = destination;
                hwnd = *other->_hostingHwnd;
                number = other->_WindowProperties.WindowId();
                window = owner.CreateIndependentWindow(number);
                shell = other->_GetFocusedTabImpl();
                stage = Stage::Prepare;
                break;
            }
            }
            return false;
        }

        bool rejectSize() const noexcept { return lifecycle == Lifecycle::Retry ? trace.returning && !retries : mismatch && (!rebind || trace.returning); }

        ColdBindInteraction interaction;
        Lifecycle lifecycle{};
        unsigned retries{};
        bool raceStarted{};
        weak_ref<TerminalPage> pageRef, destination, survivor;
        Windows::UI::Xaml::Controls::TextBlock survivorStatus{ nullptr };
        Trace& trace;
        const Queue dispatcher{ Queue::GetForCurrentThread() };
        Windows::System::DispatcherQueueTimer timer{ dispatcher.CreateTimer() };
        Windows::UI::Xaml::Controls::TextBlock status{ nullptr };
        Button next{ nullptr };
        Windows::Foundation::IAsyncOperation<int32_t> resize{ nullptr };
        bool inspected{}, mismatch{}, rebind{}, reflow{}, waitingForWindow{};
        Stage stage{ Stage::Launch };
        unsigned writes{}, syncWrites{};
        uint64_t deadline{ GetTickCount64() + 18000 };
        HWND hwnd{};
        uint64_t number{};
        wil::unique_event ack, resume;
        wil::unique_handle process;
        ContentManager::IndependentStart receipt;
        ContentManager::IndependentClaim claim;
        ContentManager::IndependentBinding binding, previousBinding;
        ContentManager::IndependentTarget target;
        uint32_t layoutId{};
        std::shared_ptr<ContentManager::IndependentWindow> window;
        com_ptr<Tab> shell, tab;
        std::shared_ptr<Pane> pane;
        com_ptr<Leaf> leaf;
        std::function<void(TerminalPage&)> beforeLastDetach;
        Content original{ nullptr };
        Microsoft::Terminal::TerminalConnection::ITerminalConnection connection{ nullptr };
        Control view{ nullptr }, previousView{ nullptr };
        Microsoft::Terminal::Control::PasteFromClipboardEventArgs previousPaste{ nullptr };
    };
}

#include "ColdBindManual.h"
#include "ColdBindWorkspace.h"
#include "ColdBindBackground.h"
#include "ColdBindActions.h"
#include "ColdBindRecovery.h"
#include "ColdBindSessions.h"
