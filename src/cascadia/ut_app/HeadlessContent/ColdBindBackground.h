// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Included only in the instrumented Debug host. B9 owns no launch recipes:
// the registry owns the live grids, and only a selected pad borrows a view.
namespace winrt::TerminalApp::implementation
{
    struct ColdBindHost::Background : std::enable_shared_from_this<Background>
    {
        using Panel = Windows::UI::Xaml::Controls::StackPanel;
        using TextBlock = Windows::UI::Xaml::Controls::TextBlock;
        using Visibility = Windows::UI::Xaml::Visibility;
        static constexpr size_t limit = 3;
        static constexpr uint64_t lifetime = 15 * 60 * 1000;
        static inline std::weak_ptr<Background> current;

        struct Pad
        {
            ContentManager::IndependentStart receipt;
            wil::unique_handle process;
            unsigned number{};
            uint64_t expires{};
            bool prepared{};
        };

        struct Row
        {
            guid id;
            uint64_t generation{};
            TextBlock text;
            Button show{ nullptr }, detach{ nullptr }, stop{ nullptr }, sample{ nullptr };
        };

        struct Window
        {
            weak_ref<TerminalPage> page;
            std::shared_ptr<ContentManager::IndependentWindow> witness;
            TextBlock heading;
            Button start{ nullptr };
            Panel list;
            std::vector<Row> rows;
        };

        enum class Action
        {
            Start,
            Show,
            Detach,
            Stop,
            Sample
        };
        struct Request
        {
            weak_ref<TerminalPage> page;
            guid id;
            uint64_t generation;
            Action action;
        };

        com_ptr<ContentManager> owner;
        Windows::System::DispatcherQueueTimer timer{ nullptr };
        std::vector<Window> windows;
        std::vector<Pad> pads;
        std::shared_ptr<Manual> display;
        std::optional<Request> pending;
        guid confirming{};
        uint64_t confirmUntil{};
        unsigned nextNumber{};
        bool smoke{}, updating{};
        std::wstring note;

        static bool install(TerminalPage& page)
        {
            const auto dir = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) }.parent_path();
            if (!std::filesystem::is_regular_file(dir / L".cold-bind-background"))
            {
                return false;
            }
            if (!std::filesystem::is_regular_file(dir / L".cold-bind-test"))
            {
                return true;
            }
            auto self = current.lock();
            if (!self)
            {
                self = std::make_shared<Background>();
                current = self;
                self->owner.copy_from(get_self<ContentManager>(page._manager));
                self->smoke = std::filesystem::is_regular_file(dir / L".cold-bind-background-smoke");
                auto& trace = ColdBindObservations;
                trace.manual = true;
                trace.ownerThread = GetCurrentThreadId();
                trace.validate = [](uint64_t cookie) noexcept -> HRESULT {
                    const auto self = current.lock();
                    return self && self->display ? self->display->validate(cookie) : RO_E_CLOSED;
                };
                self->timer = Queue::GetForCurrentThread().CreateTimer();
                self->timer.Interval(std::chrono::milliseconds{ 200 });
                self->timer.Tick([self](auto&&, auto&&) { self->tick(); });
                self->timer.Start();
            }
            THROW_HR_IF(E_UNEXPECTED, self->owner.get() != get_self<ContentManager>(page._manager) || ColdBindObservations.ownerThread != GetCurrentThreadId());
            self->addPage(page);
            return true;
        }

        static bool beforeWindowClose(TerminalPage& page) noexcept
        {
            const auto self = current.lock();
            if (!self || !self->display || self->display->windows[0].page.get().get() != &page)
            {
                return true;
            }
            if (self->updating)
            {
                return false;
            }
            self->updating = true;
            const auto reset = wil::scope_exit([&]() noexcept { self->updating = false; });
            try
            {
                self->pending.reset();
                return self->unmount(page, true);
            }
            catch (...)
            {
                LOG_CAUGHT_EXCEPTION();
                return false;
            }
        }

        Button action(const Window& window, const wchar_t* label, const hstring& automationId, Action kind, guid id = {})
        {
            auto button = IndependentPreview::Action(label, automationId);
            button.AllowFocusOnInteraction(false);
            button.IsTabStop(false);
            const Request request{ window.page, id, owner->IndependentViewGeneration(id), kind };
            button.Click([weak = weak_from_this(), request](auto&&, auto&&) {
                const auto self = weak.lock();
                const auto page = request.page.get();
                if (!self || !page || page->_windowPanesShutdown || self->pending || self->updating)
                {
                    return;
                }
                if (self->display && self->display->composing())
                {
                    return; // Never queue an action for the next composition.
                }
                self->pending = request;
            });
            return button;
        }

        void addPage(TerminalPage& page)
        {
            auto& window = windows.emplace_back();
            window.page = page.get_weak();
            const Panel panel;
            panel.Margin({ 14, 8, 14, 8 });
            panel.Spacing(5);
            window.heading.VerticalAlignment(Windows::UI::Xaml::VerticalAlignment::Center);
            window.heading.TextWrapping(Windows::UI::Xaml::TextWrapping::Wrap);
            Automation::SetAutomationId(window.heading, L"B9Status");
            window.start = action(window, L"新建后台终端", L"B9Start", Action::Start);
            window.start.IsEnabled(false);
            panel.Children().Append(IndependentPreview::Line(window.heading, window.start));
            window.list.Spacing(4);
            panel.Children().Append(window.list);
            page.InfoBarsPanel().Children().Append(panel);
        }

        void rebuild(Window& window, const std::vector<guid>& ids)
        {
            window.list.Children().Clear();
            window.rows.clear();
            for (const auto& id : ids)
            {
                auto& row = window.rows.emplace_back();
                row.id = id;
                row.generation = owner->IndependentViewGeneration(id);
                const auto suffix = to_hstring(id);
                row.text.VerticalAlignment(Windows::UI::Xaml::VerticalAlignment::Center);
                Automation::SetAutomationId(row.text, L"B9Row-" + suffix);
                const Panel buttons;
                buttons.Orientation(Windows::UI::Xaml::Controls::Orientation::Horizontal);
                buttons.Spacing(6);
                const auto append = [&](const wchar_t* label, const wchar_t* prefix, Action kind) {
                    auto button = action(window, label, prefix + suffix, kind, id);
                    buttons.Children().Append(button);
                    return button;
                };
                if (smoke)
                {
                    row.sample = append(L"测试输入", L"B9Sample-", Action::Sample);
                }
                row.show = append(L"打开", L"B9Show-", Action::Show);
                row.detach = append(L"回到后台", L"B9Detach-", Action::Detach);
                row.stop = append(L"终止", L"B9Stop-", Action::Stop);
                window.list.Children().Append(IndependentPreview::Line(row.text, buttons));
            }
        }

        auto find(const guid& id)
        {
            return std::ranges::find_if(pads, [&](const Pad& pad) { return pad.receipt.launch.sessionId == id; });
        }

        void start(TerminalPage& page)
        {
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_BUSY), owner->IndependentCharges().records >= limit);
            auto receipt = Manual::startPad(page, *owner, true);
            THROW_IF_FAILED(receipt.launch.result);
            const auto id = receipt.launch.sessionId;
            auto rollback = wil::scope_exit([&]() noexcept { owner->CloseIndependent(id); });
            const auto content = owner->TryLookupIndependent(id);
            wil::unique_handle process;
            THROW_IF_FAILED(content.Core().Connection().as<Microsoft::Terminal::TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(process.addressof()));
            THROW_HR_IF(E_UNEXPECTED, content.Id() != receipt.contentId || GetProcessId(process.get()) != receipt.launch.rootPid);
            pads.push_back({ std::move(receipt), std::move(process), ++nextNumber, GetTickCount64() + lifetime });
            rollback.release();
        }

        void show(TerminalPage& page, Window& window, Pad& pad)
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, display || !page.IsLoaded() || !page._hostingHwnd || !page._WindowProperties.WindowId() || page._tabs.Size() != 1);
            if (!window.witness)
            {
                window.witness = owner->CreateIndependentWindow(page._WindowProperties.WindowId());
            }
            auto view = std::make_shared<Manual>();
            view->owner = owner;
            view->windows[0].page = window.page;
            view->windows[0].witness = window.witness;
            view->prepared = pad.prepared;
            auto& host = view->host;
            host.receipt = pad.receipt;
            host.original = owner->TryLookupIndependent(pad.receipt.launch.sessionId);
            THROW_HR_IF(RO_E_CLOSED, !host.original || host.original.Id() != pad.receipt.contentId);
            host.connection = host.original.Core().Connection();
            display = view; // Validation during layout must see this exact view.
            try
            {
                view->attach(page, hstring{ fmt::format(L"B9 · 练习 {}", pad.number) }, L"B9Pad");
                pad.prepared = true;
            }
            catch (...)
            {
                pad.prepared = view->prepared;
                display.reset();
                view->detach(page);
                throw;
            }
        }

        bool unmount(TerminalPage& page, bool closingWindow)
        {
            const auto view = display;
            if (!view || view->windows[0].page.get().get() != &page)
            {
                return false;
            }
            const auto hr = view->host.trace.textInput(view->host.view, ColdBindTrace::TextAction::PrepareDetach);
            if (hr == HRESULT_FROM_WIN32(ERROR_BUSY))
            {
                note = L"请先确认或取消候选词";
                return false;
            }
            THROW_IF_FAILED(hr);
            view->detach(page, closingWindow);
            display.reset();
            confirming = {};
            return true;
        }

        void handle(const Request& request)
        {
            const auto page = request.page.get();
            if (!page || page->_windowPanesShutdown || page->_windowCloseAccepted || (display && display->composing()))
            {
                return;
            }
            const auto window = std::ranges::find_if(windows, [&](const auto& item) { return item.page.get() == page; });
            if (window == windows.end())
            {
                return;
            }
            note.clear();
            if (request.action == Action::Start)
            {
                start(*page);
                return;
            }
            const auto id = request.id;
            const auto pad = find(id);
            if (pad == pads.end() || !request.generation || owner->IndependentViewGeneration(id) != request.generation)
            {
                return;
            }
            const bool mounted = display && display->host.receipt.launch.sessionId == id;
            if (request.action == Action::Show && !display)
            {
                show(*page, *window, *pad);
            }
            else if (request.action == Action::Detach && mounted)
            {
                unmount(*page, false);
            }
            else if (request.action == Action::Stop)
            {
                if (confirming != id || GetTickCount64() >= confirmUntil)
                {
                    confirming = id;
                    confirmUntil = GetTickCount64() + 5000;
                    return;
                }
                confirming = {};
                if (!mounted || unmount(*page, false))
                {
                    owner->CloseIndependent(id);
                }
            }
            else if (request.action == Action::Sample && smoke && mounted && display->windows[0].page.get() == page)
            {
                const auto& host = display->host;
                THROW_HR_IF(E_FAIL, host.trace.textInput(host.view, ColdBindTrace::TextAction::FixedCommit) != S_OK);
            }
        }

        void reconcile()
        {
            const auto now = GetTickCount64();
            if (now >= confirmUntil)
            {
                confirming = {};
            }
            if (display)
            {
                const auto page = display->windows[0].live();
                const auto& host = display->host;
                const auto id = host.receipt.launch.sessionId;
                if (!page || !host.tab || !page->_GetTabIndex(*host.tab) || !owner->TryLookupIndependent(id))
                {
                    // Explicit tab close, confirmed Quit or recovery-panel Close.
                    // A normal B9 window close has already unmounted its leaf.
                    display->stop();
                    display.reset();
                }
                else
                {
                    display->updatePresentation(*page, now);
                    if (display->phase == Manual::Phase::Detached)
                    {
                        note = display->note;
                        display.reset();
                    }
                }
            }
            std::erase_if(windows, [](const auto& window) {
                const auto page = window.page.get();
                return !page || page->_windowPanesShutdown;
            });
            std::erase_if(pads, [&](const auto& pad) {
                const auto id = pad.receipt.launch.sessionId;
                if (now < pad.expires && WaitForSingleObject(pad.process.get(), 0) == WAIT_TIMEOUT && owner->TryLookupIndependent(id))
                {
                    return false;
                }
                if (display && display->host.receipt.launch.sessionId == id)
                {
                    display->stop();
                    display.reset();
                }
                owner->CloseIndependent(id);
                return true;
            });
        }

        void refresh()
        {
            if (windows.empty())
            {
                return; // No XAML trees or terminal text reads while windowless.
            }
            const auto ids = owner->IndependentSessions();
            const auto reachable = owner->PreviewReachable();
            const auto busy = display && display->composing();
            for (auto& window : windows)
            {
                const auto page = window.page.get();
                if (!page || page->_windowPanesShutdown)
                {
                    continue;
                }
                // Bind callbacks to the interval that installed the row, not
                // the interval that happens to be current on a delayed click.
                if (!std::ranges::equal(window.rows, ids, {}, &Row::id) ||
                    std::ranges::any_of(window.rows, [&](const Row& row) { return row.generation != owner->IndependentViewGeneration(row.id); }))
                {
                    rebuild(window, ids);
                }
                window.start.IsEnabled(reachable && !busy && owner->IndependentCharges().records < limit);
                const auto hint = !reachable ? L"当前无法重新打开，已暂停新建" : busy ? L"请先确认或取消候选词" :
                                  display ? L"关窗口会先解绑 · 关闭练习标签会终止" : L"关闭窗口后仍运行 · 重开同一程序可找回";
                const auto heading = fmt::format(L"B9  ·  后台终端 {}/{}    {}    {}", ids.size(), limit, hint, note);
                if (window.heading.Text() != heading)
                {
                    window.heading.Text(heading);
                }
                for (auto& row : window.rows)
                {
                    const auto pad = find(row.id);
                    const auto snapshot = owner->TryGetSessionSnapshot(row.id);
                    if (pad == pads.end() || !snapshot || !snapshot->independent || snapshot->independent->generation != row.generation)
                    {
                        continue;
                    }
                    const auto content = owner->TryLookupIndependent(row.id);
                    if (!content || content.Id() != snapshot->contentId)
                    {
                        continue;
                    }
                    const auto mounted = snapshot->independent->presentation == ContentManager::Presentation::Bound;
                    const auto local = mounted && display && display->host.receipt.launch.sessionId == row.id && display->windows[0].page.get() == page;
                    const auto ready = local && display->phase == Manual::Phase::Active;
                    const auto state = !mounted ? L"后台运行" : !local ? L"另一窗口已打开" : ready ? L"已连接" : L"正在打开";
                    const auto text = fmt::format(L"练习 {}   ·   {}   ·   PID {}   {}   / 15 分钟", pad->number, state, snapshot->process.root.pid, content.Core().Title().c_str());
                    if (row.text.Text() != text)
                    {
                        row.text.Text(text);
                    }
                    row.show.Visibility(mounted ? Visibility::Collapsed : Visibility::Visible);
                    row.show.IsEnabled(!display && page->_tabs.Size() == 1);
                    row.detach.Visibility(local ? Visibility::Visible : Visibility::Collapsed);
                    row.detach.IsEnabled(ready && !busy);
                    row.stop.IsEnabled(!busy && (!mounted || ready));
                    const hstring label{ confirming == row.id ? L"确认终止" : L"终止" };
                    if (unbox_value<hstring>(row.stop.Content()) != label)
                    {
                        row.stop.Content(box_value(label));
                    }
                    if (row.sample)
                    {
                        if (ready)
                        {
                            const auto& trace = display->host.trace;
                            Automation::SetHelpText(row.text, fmt::format(L"first={:08X} visible={:08X} attempts={}",
                                                                         static_cast<unsigned>(trace.presented.load()),
                                                                         static_cast<unsigned>(trace.afterPanel.load()), trace.attempts.load()));
                        }
                        row.sample.Visibility(local ? Visibility::Visible : Visibility::Collapsed);
                        row.sample.IsEnabled(ready && !busy && ColdBindFocus::focused(display->host.view));
                    }
                }
            }
        }

        void tick() noexcept
        {
            if (updating)
            {
                return;
            }
            updating = true;
            const auto reset = wil::scope_exit([&]() noexcept { updating = false; });
            try
            {
                reconcile();
                if (const auto action = std::exchange(pending, std::nullopt))
                {
                    handle(*action);
                }
                refresh();
                if (windows.empty() && pads.empty())
                {
                    timer.Stop();
                    timer = nullptr;
                }
            }
            catch (...)
            {
                const auto hr = wil::ResultFromCaughtException();
                pending.reset();
                note = fmt::format(L"操作失败 {:08X}", static_cast<unsigned>(hr));
                // A live client must remain reachable after a layout error.
                // Discard only this borrowed view, never launch a replacement.
                if (display)
                {
                    const auto failed = std::exchange(display, nullptr);
                    try
                    {
                        if (const auto page = failed->windows[0].live(); page && owner->TryLookupIndependent(failed->host.receipt.launch.sessionId))
                        {
                            failed->detach(*page);
                        }
                        else
                        {
                            failed->stop();
                        }
                    }
                    CATCH_LOG()
                }
            }
        }
    };
}
