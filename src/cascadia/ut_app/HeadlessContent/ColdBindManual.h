// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Included by ColdBindHost.h in the instrumented Debug DLL only. This is a
// human-operated test of one fixed pad, not an entry in the counter preview.
namespace winrt::TerminalApp::implementation
{
    struct ColdBindHost::Manual : std::enable_shared_from_this<Manual>
    {
        using TextBlock = Windows::UI::Xaml::Controls::TextBlock;
        using Visibility = Windows::UI::Xaml::Visibility;
        enum class Phase
        {
            Starting,
            Opening,
            Deferred, // Hidden or unselected before its first interactive frame.
            Presenting,
            Active,
            Detached,
            Stopping,
            Done
        };
        enum class Action
        {
            None,
            Detach,
            Here,
            NewWindow,
            Stop,
            Sample
        };

        struct Destination
        {
            weak_ref<TerminalPage> page;
            std::shared_ptr<ContentManager::IndependentWindow> witness;
            TextBlock status{ nullptr };
            Button detach{ nullptr }, here{ nullptr }, other{ nullptr }, stop{ nullptr }, sample{ nullptr };

            com_ptr<TerminalPage> live() const
            {
                const auto p = page.get();
                return p && !p->_windowPanesShutdown ? p : nullptr;
            }
        };

        static constexpr int columns = 88;
        static constexpr int rows = 24;
        explicit Manual(Trace& observations = ColdBindObservations) :
            host{ observations } {}

        ColdBindHost host;
        com_ptr<ContentManager> owner;
        std::array<Destination, 2> windows;
        std::weak_ptr<Workspace> surface;
        bool popupOwnsFocus(TerminalPage& page) const;
        size_t active{};
        Phase phase{ Phase::Starting };
        Action pending{};
        size_t source{};
        weak_ref<TerminalPage> sourcePage;
        uint64_t sourceGeneration{};
        bool smoke{}, needsFocus{}, prepared{}, hiddenSinceFrame{}, staging{}, stagedFrame{};
        Windows::Foundation::Size preferred{};
        Microsoft::Terminal::Control::PanelMeasurement measured{};
        unsigned samples{};
        uint64_t expires{}, transitionDeadline{};
        std::wstring note;

        void addPage(TerminalPage& page, size_t index)
        {
            using namespace Windows::UI::Xaml;
            auto& slot = windows[index];
            slot = {};
            slot.page = page.get_weak();
            slot.status = TextBlock{};
            slot.status.VerticalAlignment(VerticalAlignment::Center);
            slot.status.TextWrapping(TextWrapping::Wrap);
            Automation::SetAutomationId(slot.status, L"B8Status");
            const Controls::StackPanel actions;
            actions.Orientation(Controls::Orientation::Horizontal);
            actions.Spacing(8);
            const auto button = [&](const wchar_t* label, const wchar_t* id, Action action) {
                auto control = IndependentPreview::Action(label, id);
                // A click must not take TSF focus and implicitly finish an IME
                // composition before the detach decision is made.
                control.AllowFocusOnInteraction(false);
                control.IsTabStop(false);
                control.IsEnabled(false);
                control.Click([weak = weak_from_this(), index, action, origin = slot.page](auto&&, auto&&) {
                    if (const auto self = weak.lock(); self && self->pending == Action::None)
                    {
                        const auto from = origin.get();
                        if (from && from == self->windows[index].live())
                        {
                            // Check on click as well as delivery. Never defer a
                            // busy detach until after the user has committed.
                            if (action == Action::Detach && (!self->host.view || self->composing()))
                            {
                                return;
                            }
                            self->source = index;
                            self->sourcePage = origin;
                            self->sourceGeneration = self->host.binding.generation;
                            self->pending = action;
                        }
                    }
                });
                actions.Children().Append(control);
                return control;
            };
            if (smoke)
            {
                slot.sample = button(L"测试输入", L"B8Sample", Action::Sample);
            }
            slot.detach = button(L"解绑", L"B8Detach", Action::Detach);
            slot.here = button(L"在此继续", L"B8Here", Action::Here);
            slot.other = button(L"新窗口继续", L"B8New", Action::NewWindow);
            slot.stop = button(L"结束实验", L"B8Stop", Action::Stop);
            const auto line = IndependentPreview::Line(slot.status, actions);
            line.Margin({ 14, 8, 14, 8 });
            page.InfoBarsPanel().Children().Append(line);
        }

        static ContentManager::IndependentStart startPad(TerminalPage& page, ContentManager& manager, const bool background)
        {
            const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) }.parent_path();
            const auto settings = Microsoft::Terminal::Settings::TerminalSettings::CreateWithNewTerminalArgs(page._settings, nullptr).DefaultSettings();
            const Windows::Foundation::Collections::ValueSet recipe;
            const hstring args[]{ background ? L"background" : L"pad" };
            recipe.Insert(L"applicationOutputOnly", box_value(true));
            recipe.Insert(L"nativeExecutable", box_value(hstring{ (directory / L"ColdBindPad.exe").c_str() }));
            recipe.Insert(L"nativeArguments", Windows::Foundation::PropertyValue::CreateStringArray(args));
            recipe.Insert(L"startingDirectory", box_value(hstring{ directory.c_str() }));
            recipe.Insert(L"initialCols", box_value(static_cast<uint32_t>(columns)));
            recipe.Insert(L"initialRows", box_value(static_cast<uint32_t>(rows)));
            return manager.StartIndependent(*settings, recipe, columns, rows);
        }

        void launch(TerminalPage& page)
        {
            host.receipt = startPad(page, *owner, false);
            THROW_IF_FAILED(host.receipt.launch.result);
            host.original = owner->TryLookupIndependent(host.receipt.launch.sessionId);
            host.connection = host.original.Core().Connection();
            THROW_IF_FAILED(host.connection.as<Microsoft::Terminal::TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(host.process.addressof()));
            expires = GetTickCount64() + 15 * 60 * 1000;
        }

        HRESULT validate(uint64_t cookie) const noexcept
        try
        {
            const auto page = windows[active].live();
            RETURN_HR_IF(RO_E_CLOSED, !page || !host.binding.generation || !cookie || cookie != host.trace.binding || !host.tab || !host.pane || !host.leaf);
            RETURN_HR_IF(RO_E_CLOSED, host.binding.contentId != host.trace.presentingContent);
            RETURN_HR_IF(RO_E_CLOSED, page->_hostingHwnd != host.hwnd || page->_WindowProperties.WindowId() != host.number || !page->_GetTabIndex(*host.tab));
            RETURN_HR_IF(RO_E_CLOSED, host.leaf->Closed() || guid{ host.tab->StableId() } != host.target.tabId || !host.installedLeaf());
            if (host.resize)
            {
                // ResolveIndependentView rejects new consumers during a resize.
                // An already installed view can still receive a swap chain or
                // release its TSF provider. Check its exact interval by value.
                const auto status = owner->TryGetSessionSnapshot(host.binding.sessionId);
                RETURN_HR_IF(RO_E_CLOSED, !status || status->contentId != host.binding.contentId || !status->independent);
                const auto& slot = *status->independent;
                RETURN_HR_IF(RO_E_CLOSED, slot.generation != host.binding.generation || slot.presentation != ContentManager::Presentation::Bound || slot.finalizedAtMs);
                return S_OK;
            }
            bool readOnly{};
            const auto content = owner->ResolveIndependentView(host.binding, readOnly);
            return content && content == host.original && !readOnly ? S_OK : RO_E_CLOSED;
        }
        CATCH_RETURN()

        static bool canAttach(TerminalPage& page)
        {
            return page.IsLoaded() && page._hostingHwnd && page._WindowProperties.WindowId() && page._tabs.Size() != 0 &&
                   !page._windowPanesShutdown && !page._windowCloseAccepted && !page._changingTabLayout &&
                   !page._mutatingTabCollections && !page._removing && !page._rearranging && !page._receivingContentTransfer;
        }

        // A group can stage all of its inert leaves before publishing any
        // of them. Single placements use the same preparation and mounting.
        void prepareLeaf(TerminalPage& page, const hstring& title, std::function<void()> requestDetach, guid tabId, bool minimum)
        {
            THROW_HR_IF(E_UNEXPECTED, host.binding.generation || host.view || host.trace.atlas.load() || !canAttach(page));
            host.hwnd = *page._hostingHwnd;
            host.number = page._WindowProperties.WindowId();
            auto& witness = windows[active].witness;
            if (!witness)
            {
                witness = owner->CreateIndependentWindow(host.number);
            }
            const auto core = host.original.Core();
            const auto dpi = GetDpiForWindow(host.hwnd);
            const auto flexible = host.trace.measurePanel;
            THROW_HR_IF(E_BOUNDS, !dpi || (!flexible && (core.ViewWidth() != columns || core.ViewHeight() != rows)));
            // Only the fixed pads request an exact grid. For a shell this is
            // the split admission minimum, never a request to resize ConPTY.
            const auto pixels = Control::GetProposedDimensions(core.Settings(), dpi, flexible ? 32 : columns, flexible ? 6 : rows);
            host.leaf = make_self<Leaf>();
            host.leaf->title = title;
            host.leaf->requestDetach = std::move(requestDetach);
            host.target = { witness, witness->Revision(), tabId, host.leaf->id };
            preferred = { pixels.Width * 96.0f / dpi, pixels.Height * 96.0f / dpi };
            if (minimum)
            {
                host.leaf->minimum = preferred;
            }
        }

        void claimLeaf(const bool focused)
        {
            THROW_IF_FAILED(owner->ClaimIndependent(host.receipt.launch.sessionId, host.target, host.claim));
            host.pane = std::make_shared<Pane>(*host.leaf, focused);
            host.layoutId = host.pane->ContentId().value();
        }

        void attach(TerminalPage& page, const hstring& title = L"B8 · 输入练习", const hstring& automationId = L"B8Pad", const std::optional<IndependentSplit>& split = std::nullopt, std::function<void()> requestDetach = {}, const bool workspace = false)
        {
            prepareLeaf(page, title, std::move(requestDetach), split ? split->tabId : guid{ ::Microsoft::Console::Utils::CreateGuid() }, split || workspace);
            if (split)
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_RETRY), !split->Matches(page));
                host.target.anchor = split->anchor;
            }
            claimLeaf(true);
            auto staged = host.target;
            if (split)
            {
                host.tab = page._GetFocusedTabImpl();
                staged = split->Stage(page, host.tab, host.target, host.pane, host.leaf, host.trace.measurePanel, workspace);
            }
            else
            {
                host.tab = make_self<Tab>(host.pane, to_hstring(host.target.tabId));
                page._InitializeTab(host.tab, page._tabs.Size(), true);
                host.verifyTarget(page);
            }
            THROW_IF_FAILED(owner->CommitIndependent(host.claim, staged, host.binding));
            mount(automationId, !split);
            if (!split)
            {
                const auto index = page._GetTabIndex(*host.tab);
                THROW_HR_IF(E_FAIL, !index || !page._SelectTab(*index));
            }
        }

        void mount(const hstring& automationId, const bool observeFocus, std::shared_ptr<bool> committed = {})
        {
            // Different records can both be at generation 2. A late callback
            // from the first must never validate against the second one.
            THROW_HR_IF(E_BOUNDS, ColdBindObservations.lastCookie == UINT64_MAX);
            host.trace.presentingContent = host.binding.contentId;
            host.trace.binding = ++ColdBindObservations.lastCookie;
            THROW_IF_FAILED(validate(host.trace.binding));
            host.trace.beginRebind(prepared);
            host.view = Control{ host.original };
            prepared = true;
            host.view.IsTabStop(false);
            host.view.IsHitTestVisible(false);
            if (!host.trace.measurePanel)
            {
                host.view.Width(preferred.Width);
                host.view.Height(preferred.Height);
            }
            host.view.OwningHwnd(reinterpret_cast<uint64_t>(host.hwnd));
            Automation::SetAutomationId(host.view, automationId);
            if (host.trace.measurePanel)
            {
                Automation::SetName(host.view, host.leaf->title);
            }
            host.leaf->Mount(host.view, host.binding.generation, [weak = owner->get_weak(), binding = host.binding, committed = std::move(committed)] {
                // A disappearing staged destination is not a user request
                // to kill a shell which has never been handed to it.
                if (committed && !*committed)
                {
                    return;
                }
                if (const auto manager = weak.get())
                {
                    manager->CloseIndependentView(binding);
                }
            });
            phase = Phase::Presenting;
            transitionDeadline = GetTickCount64() + 15000;
            if (observeFocus)
            {
                host.tab->Focused([weak = weak_from_this(), generation = host.binding.generation] {
                    if (const auto self = weak.lock(); self && self->host.binding.generation == generation)
                    {
                        self->needsFocus = true;
                    }
                });
            }
        }

        void detach(TerminalPage& page, const bool closingWindow = false)
        {
            const auto previous = host.binding;
            LOG_IF_FAILED(owner->AbortIndependent(host.claim));
            host.remove(page, *owner, false, closingWindow);
            host.resize = nullptr; // No completion can target a later view.
            measured = {};
            host.trace.presentingContent = 0;
            needsFocus = false;
            const auto core = host.original.Core();
            THROW_HR_IF(E_FAIL, core.OwningHwnd() || core.SwapChainHandle() || host.trace.atlas.load() || host.trace.engines != host.trace.retired);
            THROW_HR_IF(E_FAIL, previous.generation && owner->DetachIndependent(previous) != S_FALSE);
            phase = Phase::Detached;
        }

        void stop() noexcept
        {
            if (phase == Phase::Stopping || phase == Phase::Done)
            {
                return;
            }
            phase = Phase::Stopping;
            try
            {
                LOG_IF_FAILED(owner->AbortIndependent(host.claim));
                // Confirmed Quit or the recovery UI may already have withdrawn
                // this binding. Still retire the borrowed control and its tab.
                if (host.binding.generation && !owner->TryLookupIndependent(host.receipt.launch.sessionId))
                {
                    host.binding = {};
                }
                if (const auto page = windows[active].live())
                {
                    host.remove(*page, *owner);
                }
                else if (host.view)
                {
                    // Never reach into a page that has already shut down.
                    host.view.Close();
                }
            }
            CATCH_LOG()
            if (host.receipt.contentId)
            {
                owner->CloseIndependent(host.receipt.launch.sessionId);
            }
            host.view = nullptr;
            host.tab = nullptr;
            host.pane.reset();
            host.leaf = nullptr;
            host.original = nullptr;
            host.connection = nullptr;
        }

        bool composing() const
        {
            // Mount and detach both reenter XAML. A display can be in the
            // list without a bound control; it cannot own composition then.
            return host.binding.generation && host.view && host.trace.textInput &&
                   host.trace.textInput(host.view, ColdBindTrace::TextAction::Active) == HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        void handle(Action action)
        {
            auto page = windows[source].live();
            if (!page || page != sourcePage.get() || sourceGeneration != host.binding.generation || phase == Phase::Stopping || phase == Phase::Done)
            {
                return;
            }
            if (action == Action::Stop)
            {
                stop();
            }
            else if (phase == Phase::Active && source == active && page->_GetFocusedTabImpl() == host.tab)
            {
                THROW_IF_FAILED(validate(host.trace.binding));
                if (action == Action::Detach)
                {
                    const auto hr = host.trace.textInput(host.view, ColdBindTrace::TextAction::PrepareDetach);
                    if (hr == HRESULT_FROM_WIN32(ERROR_BUSY))
                    {
                        return; // Never queue a detach for after composition.
                    }
                    THROW_IF_FAILED(hr);
                    detach(*page);
                }
                else if (action == Action::Sample && smoke && samples < 3)
                {
                    // Only the automated layout can exercise this fixed sequence.
                    if (samples == 2)
                    {
                        THROW_HR_IF(E_FAIL, !host.view.RawWriteChar(L'\r', 0x1c, {}));
                    }
                    else
                    {
                        THROW_HR_IF(E_FAIL, host.trace.textInput(host.view, ColdBindTrace::TextAction::FixedCommit) != S_OK);
                    }
                    ++samples;
                }
            }
            else if (phase == Phase::Detached)
            {
                if (action == Action::Here)
                {
                    active = source;
                }
                else if (action == Action::NewWindow && !windows[1 - source].live())
                {
                    active = 1 - source;
                }
                else
                {
                    return;
                }
                phase = Phase::Opening;
                transitionDeadline = GetTickCount64() + 15000;
                if (action == Action::NewWindow)
                {
                    page->_OpenNewWindow(Microsoft::Terminal::Settings::Model::NewTerminalArgs{});
                }
            }
        }

        void step()
        {
            const auto now = GetTickCount64();
            const auto page = windows[active].live();
            if (phase == Phase::Stopping)
            {
                if ((!host.receipt.contentId || host.receipt.released.wait(0)) && (!host.process || WaitForSingleObject(host.process.get(), 0) == WAIT_OBJECT_0))
                {
                    const auto usage = owner->IndependentCharges();
                    if (usage.records || usage.cells || usage.rowBytes || usage.imageBytes || host.trace.engines != host.trace.retired)
                    {
                        note = L"资源未完全释放";
                    }
                    phase = Phase::Done;
                }
                return;
            }
            if ((!page && !windows[1 - active].live()) || (host.process && (now >= expires || WaitForSingleObject(host.process.get(), 0) != WAIT_TIMEOUT)))
            {
                stop();
                return;
            }
            if (host.process)
            {
                const auto id = host.receipt.launch.sessionId;
                THROW_HR_IF(RO_E_CLOSED, owner->TryLookupIndependent(id) != host.original || host.original.Core().Connection() != host.connection || host.connection.SessionId() != id);
                THROW_HR_IF(E_UNEXPECTED, GetProcessId(host.process.get()) != host.receipt.launch.rootPid || host.trace.starts != 1 || host.trace.grids != 1 || host.trace.resizes != 1);
            }
            if (phase == Phase::Starting || phase == Phase::Opening)
            {
                if (now > transitionDeadline && phase == Phase::Opening)
                {
                    phase = Phase::Detached;
                    note = L"窗口未就绪，请重试";
                    return;
                }
                if (!page || !page->IsLoaded() || !page->_hostingHwnd || !page->_WindowProperties.WindowId() || !page->_GetFocusedTabImpl())
                {
                    return;
                }
                if (phase == Phase::Starting)
                {
                    launch(*page);
                }
                note.clear();
                try
                {
                    attach(*page);
                }
                catch (...)
                {
                    const auto hr = wil::ResultFromCaughtException();
                    detach(*page);
                    note = fmt::format(L"挂载失败 {:08X}，请重试", static_cast<unsigned>(hr));
                }
                return;
            }
            if (phase == Phase::Detached)
            {
                return;
            }
            if (!page || !host.tab || !page->_GetTabIndex(*host.tab))
            {
                stop(); // Explicit tab/window close is not a detach.
                return;
            }
            updatePresentation(*page, now);
        }

        bool frameFits() const noexcept
        {
            return !host.trace.measurePanel || (!host.resize && measured.width &&
                                                host.trace.visibleGeometry == Trace::Geometry(measured.width, measured.height, measured.grid.columns, measured.grid.rows));
        }

        // One worker per binding. Do not queue intermediate sizes: once the
        // worker releases the owner slot, sample the actual current panel anew.
        HRESULT fitPanel() noexcept
        try
        {
            if (host.resize)
            {
                if (host.resize.Status() == Windows::Foundation::AsyncStatus::Started)
                {
                    return E_PENDING;
                }
                const auto hr = static_cast<HRESULT>(std::exchange(host.resize, nullptr).GetResults());
                if (hr != HRESULT_FROM_WIN32(ERROR_RETRY) && hr != HRESULT_FROM_WIN32(ERROR_BUSY))
                {
                    RETURN_IF_FAILED(hr);
                }
            }
            RETURN_HR_IF_NULL(E_NOINTERFACE, host.trace.fitPanel);
            const auto result = host.trace.fitPanel(host.view, measured);
            if (result == S_FALSE)
            {
                RETURN_IF_FAILED(validate(host.trace.binding));
                THROW_HR_IF(E_UNEXPECTED, measured.grid.ticket == guid{});
                host.resize = owner->ResizeIndependent(host.binding, measured.grid);
                return E_PENDING;
            }
            return result;
        }
        CATCH_RETURN()

        void updatePresentation(TerminalPage& page, uint64_t now)
        {
            stagedFrame = false;
            THROW_IF_FAILED(validate(host.trace.binding));
            if (host.hidden())
            {
                // Hide is a layout change, not a detach. Keep the same Atlas
                // engine and binding. A restored control must paint again.
                hiddenSinceFrame = true;
                needsFocus = false;
                return;
            }
            if (phase == Phase::Deferred)
            {
                if (page._GetFocusedTabImpl() != host.tab || !host.view.IsLoaded())
                {
                    return;
                }
                phase = Phase::Presenting;
                transitionDeadline = now + 15000;
            }
            if (std::exchange(hiddenSinceFrame, false))
            {
                host.trace.afterPanel = E_PENDING;
                host.trace.visibleGeometry = 0;
                host.view.IsHitTestVisible(false);
                host.view.IsTabStop(false);
                phase = Phase::Presenting;
                transitionDeadline = now + 15000;
            }
            if (host.trace.measurePanel)
            {
                if (page._GetFocusedTabImpl() != host.tab || !host.view.IsLoaded() || !IsWindowVisible(host.hwnd) || IsIconic(host.hwnd) || composing())
                {
                    // An off-screen tab or an intermediate IME composition is
                    // not a destination. Keep the last valid application size.
                    transitionDeadline = now + 15000;
                    return;
                }
                const auto hr = fitPanel();
                if (hr == E_PENDING && (phase == Phase::Active || now <= transitionDeadline))
                {
                    return;
                }
                host.trace.layout = hr;
                if (FAILED(hr))
                {
                    THROW_HR_IF(hr, staging);
                    note = fmt::format(L"调整尺寸失败 {:08X}，请重新打开", static_cast<unsigned>(hr));
                    detach(page);
                    return;
                }
                if (phase == Phase::Active && !frameFits())
                {
                    THROW_IF_FAILED(host.trace.redraw(host.original.Core(), host.trace.binding));
                }
            }
            if (phase == Phase::Presenting)
            {
                const auto& t = host.trace;
                const auto failed = [](HRESULT hr) { return hr != E_PENDING && FAILED(hr); };
                if (failed(t.layout) || failed(t.panel) || failed(t.presented) || failed(t.afterPanel) || now > transitionDeadline)
                {
                    THROW_HR_IF(E_FAIL, staging);
                    // Capture before detach clears the panel and leaves the
                    // visual tree. Report only layout/renderer facts, never text.
                    note = fmt::format(L"显示失败，请重试 · layout={:08X} panel={:08X} first={:08X} visible={:08X}",
                                       static_cast<unsigned>(t.layout.load()), static_cast<unsigned>(t.panel.load()),
                                       static_cast<unsigned>(t.presented.load()), static_cast<unsigned>(t.afterPanel.load()));
                    detach(page);
                    return;
                }
                if (t.layout != S_OK || t.panel != S_OK || !host.view.IsLoaded() || page._GetFocusedTabImpl() != host.tab)
                {
                    return;
                }
                if (t.afterPanel != S_OK || !frameFits())
                {
                    // The first Present1 can be occluded before the panel is
                    // ready. Retry on a later dispatcher tick, not in a render
                    // loop. Never promote an occlusion to a successful frame.
                    if (IsWindowVisible(host.hwnd) && !IsIconic(host.hwnd))
                    {
                        THROW_IF_FAILED(t.redraw(host.original.Core(), t.binding));
                    }
                    return;
                }
                if (staging)
                {
                    stagedFrame = true;
                    return;
                }
                enableInput();
            }
            focusIfNeeded(page);
        }

        void enableInput()
        {
            host.view.IsHitTestVisible(true);
            host.view.IsTabStop(true);
            phase = Phase::Active;
            needsFocus = true;
        }

        void focusIfNeeded(TerminalPage& page)
        {
            if (needsFocus && page._GetFocusedTabImpl() == host.tab && host.view.IsLoaded() && !popupOwnsFocus(page))
            {
                needsFocus = false;
                // A tab-level focus event can wake every retained sibling.
                // Only the currently selected leaf may take keyboard/TSF focus.
                if (!host.trace.measurePanel || host.tab->GetActivePane() == host.installedLeaf())
                {
                    host.view.Focus(Windows::UI::Xaml::FocusState::Programmatic);
                }
            }
        }

        void refresh()
        {
            const auto heartbeat = host.original ? host.original.Core().Title() : hstring{};
            for (size_t i = 0; i < windows.size(); ++i)
            {
                auto& slot = windows[i];
                const auto page = slot.live();
                if (!page)
                {
                    continue;
                }
                const auto selected = phase == Phase::Active && i == active && page->_GetFocusedTabImpl() == host.tab;
                const auto busy = selected && composing();
                const auto detached = phase == Phase::Detached;
                const auto canOpen = detached && !windows[1 - i].live();
                const auto state = phase == Phase::Starting ? L"启动中" : phase == Phase::Stopping ? L"正在结束" : phase == Phase::Done ? L"已结束 · 关闭所有实验窗口后可重开" :
                                   detached ? (canOpen ? L"已解绑 · 进程仍在运行" : L"已解绑 · 在目标窗口点「在此继续」") : phase != Phase::Active ? L"正在挂载" :
                                   busy ? L"请先确认或取消候选词" : selected ? L"已连接" : active == i ? L"切回输入练习标签页" : L"已在另一窗口连接";
                const auto text = fmt::format(L"B8  ·  窗口 {}  |  {}  ·  PID {}  {}  {}", i ? L"B" : L"A", state, host.receipt.launch.rootPid, heartbeat.c_str(), note);
                if (slot.status.Text() != text)
                {
                    slot.status.Text(text);
                }
                const auto show = [](const Button& button, bool visible, bool enabled) {
                    button.Visibility(visible ? Visibility::Visible : Visibility::Collapsed);
                    button.IsEnabled(enabled);
                };
                show(slot.detach, selected, selected && !busy);
                show(slot.here, detached, detached && canAttach(*page));
                show(slot.other, canOpen, canOpen);
                show(slot.stop, selected || detached, !busy);
                if (slot.sample)
                {
                    show(slot.sample, selected, selected && !busy && ColdBindFocus::focused(host.view));
                }
            }
        }

        void tick() noexcept
        {
            try
            {
                if (pending != Action::None)
                {
                    handle(std::exchange(pending, Action::None));
                }
                step();
                refresh();
            }
            catch (...)
            {
                const auto hr = wil::ResultFromCaughtException();
                stop();
                note = fmt::format(L"实验停止 {:08X}", static_cast<unsigned>(hr));
            }
            if (phase == Phase::Done)
            {
                host.timer.Stop();
                host.timer = nullptr;
            }
        }
    };

    inline bool ColdBindHost::installManual(TerminalPage& page)
    {
        const auto dir = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) }.parent_path();
        if (!std::filesystem::is_regular_file(dir / L".cold-bind-manual"))
        {
            return false;
        }
        static std::weak_ptr<Manual> current;
        if (const auto session = current.lock())
        {
            if (session->owner.get() == get_self<ContentManager>(page._manager) && session->host.dispatcher.HasThreadAccess())
            {
                for (size_t i = 0; i < session->windows.size(); ++i)
                {
                    if (!session->windows[i].live())
                    {
                        session->addPage(page, i);
                        return true;
                    }
                }
            }
            return true; // No extra client or timer for an unrelated window.
        }
        if (ColdBindObservations.validate || !std::filesystem::is_regular_file(dir / L".cold-bind-test"))
        {
            return true;
        }
        const auto session = std::make_shared<Manual>();
        current = session;
        session->host.trace.manual = true;
        session->smoke = std::filesystem::is_regular_file(dir / L".cold-bind-manual-smoke");
        session->owner.copy_from(get_self<ContentManager>(page._manager));
        session->host.trace.ownerThread = GetCurrentThreadId();
        session->host.trace.validate = [](uint64_t generation) noexcept -> HRESULT {
            const auto probe = current.lock();
            return probe ? probe->validate(generation) : RO_E_CLOSED;
        };
        session->addPage(page, 0);
        session->host.timer.Interval(std::chrono::milliseconds{ 100 });
        session->host.timer.Tick([session](auto&&, auto&&) { session->tick(); });
        session->host.timer.Start();
        return true;
    }
}
