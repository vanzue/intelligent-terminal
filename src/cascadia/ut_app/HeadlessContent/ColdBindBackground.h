// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ColdBindShellView.h"

// B9 and the shell lab share the same presentation controller. The registry owns the
// live grids. The UI keeps receipts and never saves a command for replay.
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

        struct Session
        {
            ContentManager::IndependentStart receipt;
            wil::unique_handle process;
            unsigned number{};
            uint64_t expires{};
            bool prepared{};
            unsigned smokeStep{};
            std::shared_ptr<Manual> display;
            weak_ref<Workspace::Keys> keys;

            bool installedIn(const TerminalPage& page) const
            {
                return display && display->windows[0].page.get().get() == &page;
            }
        };

        struct Row
        {
            guid id;
            uint64_t generation{};
            TextBlock text;
            Button show{ nullptr }, split{ nullptr }, below{ nullptr }, restore{ nullptr }, detach{ nullptr }, stop{ nullptr }, sample{ nullptr };
            Button review{ nullptr }, remove{ nullptr }, tabMenu{ nullptr }, activate{ nullptr };
        };

        struct Recovery;
        struct Request;
        struct RetiredView
        {
            weak_ref<TerminalPage> page;
            weak_ref<Tab> tab;
            std::weak_ptr<Pane> pane;
            weak_ref<Leaf> leaf;
            weak_ref<Control> view;
            std::weak_ptr<Manual> host;
            std::weak_ptr<Workspace> workspace;
        };
        std::vector<RetiredView> retired;
        std::wstring retiredStatus;
        unsigned placedHeaders{};
        static bool hasLivePlacement(TerminalPage& page) noexcept;
        void sampleRetirement();
        using LayoutPlan = ::Microsoft::Terminal::WorkspaceLayout::Plan;

        struct Window
        {
            weak_ref<TerminalPage> page;
            std::shared_ptr<ContentManager::IndependentWindow> witness;
            std::shared_ptr<Workspace> workspace;
            std::shared_ptr<Recovery> recovery;
            std::optional<LayoutPlan> retryLayout;
            std::vector<Request> pending;
            Button retry{ nullptr };
            TextBlock heading;
            Button start{ nullptr };
            Panel list;
            std::vector<Row> rows;
            guid reviewing{};
            guid confirming{};
            uint64_t confirmGeneration{}, confirmUntil{};
            Windows::UI::Xaml::Controls::ScrollViewer output{ nullptr };
            TextBlock finalText{ nullptr };

            bool confirmingStop(const guid& id, const uint64_t generation) const noexcept
            {
                return confirming == id && confirmGeneration == generation && GetTickCount64() < confirmUntil;
            }

            void closeReview()
            {
                if (reviewing != guid{})
                {
                    reviewing = {};
                    output.Visibility(Visibility::Collapsed);
                    finalText.Text(L"");
                }
            }
        };

        enum class Action
        {
            Start,
            StartTab,
            StartSplit,
            ToggleList,
            RetryLayout,
            Show,
            Activate,
            Split,
            Restore,
            Detach,
            Stop,
            Review,
            Remove,
            TabMenu,
            Sample
        };
        struct Request
        {
            weak_ref<TerminalPage> page;
            guid id;
            uint64_t generation;
            Action action;
            WorkspaceSplit placement{};
            std::optional<IndependentSplit> destination{};
        };

        com_ptr<ContentManager> owner;
        Windows::System::DispatcherQueueTimer timer{ nullptr };
        std::vector<Window> windows;
        std::vector<Session> sessions;
        std::optional<LayoutPlan> savedLayout;
        wil::unique_event splitGate;
        wil::unique_event failRestore, restoreGate, inputGate;

        std::optional<LayoutPlan> captureLayout(TerminalPage& page) const noexcept;
        void offerLayout(Window& window, LayoutPlan plan);
        void progressLayouts();
        bool cancelLayout(TerminalPage& page);
        static bool newTabButton(TerminalPage& page, const Microsoft::Terminal::Settings::Model::NewTerminalArgs& args, guid menuProfile, bool split);
        static void connectWorkspaceButton(TerminalPage& page);
        static void observeMenu(TerminalPage& page, const Windows::UI::Xaml::Controls::MenuFlyout& menu);
        static void appendWorkspaceMenu(TerminalPage& page, const Windows::UI::Xaml::Controls::MenuFlyout& flyout);
        bool canSplit(const std::shared_ptr<Manual>& view) const noexcept;
        void addWorkspaceProbes(Window& window, const Panel& buttons);
        unsigned nextNumber{}, quietTicks{};
        uint32_t intervalMs{ 200 };
        bool smoke{}, powerShell{}, workspaceLab{}, updating{}, wakeQueued{};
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
                self->powerShell = std::filesystem::is_regular_file(dir / L".cold-bind-powershell");
                self->workspaceLab = self->powerShell && std::filesystem::is_regular_file(dir / L".cold-bind-workspace");
                if (self->powerShell && self->smoke != std::filesystem::is_regular_file(dir / L".cold-bind-powershell-smoke"))
                {
                    return true; // Do not turn a manual layout into an input test.
                }
                auto& trace = ColdBindObservations;
                trace.manual = true;
                trace.measurePanel = self->powerShell;
                if (self->powerShell && self->smoke)
                {
                    self->splitGate.create(wil::EventOptions::ManualReset, fmt::format(L"Local\\WT.U4.{}.split", GetCurrentProcessId()).c_str());
                    self->splitGate.SetEvent();
                    if (self->workspaceLab)
                    {
                        self->failRestore.create(wil::EventOptions::None, fmt::format(L"Local\\WT.U7.{}.failRestore", GetCurrentProcessId()).c_str());
                        self->restoreGate.create(wil::EventOptions::ManualReset, fmt::format(L"Local\\WT.U7.{}.restore", GetCurrentProcessId()).c_str());
                        self->restoreGate.SetEvent();
                        self->inputGate.create(wil::EventOptions::ManualReset, fmt::format(L"Local\\WT.U7.{}.input", GetCurrentProcessId()).c_str());
                        self->inputGate.SetEvent();
                    }
                }
                trace.ownerThread = GetCurrentThreadId();
                trace.validate = [](uint64_t cookie) noexcept -> HRESULT {
                    if (const auto self = current.lock())
                    {
                        for (const auto& session : self->sessions)
                        {
                            const auto& view = session.display;
                            if (view && view->host.trace.binding == cookie)
                            {
                                return view->validate(cookie);
                            }
                        }
                    }
                    return RO_E_CLOSED;
                };
                self->timer = Queue::GetForCurrentThread().CreateTimer();
                self->timer.Interval(std::chrono::milliseconds{ 200 });
                self->timer.Tick([self](auto&&, auto&&) { self->tick(); });
                self->timer.Start();
            }
            THROW_HR_IF(E_UNEXPECTED, self->owner.get() != get_self<ContentManager>(page._manager) || ColdBindObservations.ownerThread != GetCurrentThreadId());
            self->addPage(page);
            if (self->workspaceLab)
            {
                self->pace(true);
                self->wake();
            }
            return true;
        }

        bool anyBound() const noexcept
        {
            return std::ranges::any_of(sessions, [](const Session& session) { return session.display != nullptr; });
        }

        bool composing(const TerminalPage* page = nullptr) const
        {
            return std::ranges::any_of(sessions, [&](const Session& session) {
                return session.display && (!workspaceLab || !page || session.installedIn(*page)) && session.display->composing();
            });
        }

        std::wstring& feedback(const weak_ref<TerminalPage>& origin)
        {
            if (workspaceLab)
            {
                const auto page = origin.get();
                for (const auto& window : windows)
                {
                    if (page && page == window.page.get() && window.workspace)
                    {
                        return window.workspace->feedback;
                    }
                }
            }
            return note;
        }

        static bool beforeWindowClose(TerminalPage& page) noexcept
        try
        {
            const auto self = current.lock();
            if (!self)
            {
                return true;
            }
            const auto target = std::ranges::find_if(self->windows, [&](const Window& window) { return window.page.get().get() == &page; });
            if (target == self->windows.end())
            {
                return true;
            }
            const auto restoring = target->recovery != nullptr;
            target->pending.clear();
            if (!restoring && !std::ranges::any_of(self->sessions, [&](const Session& session) { return session.installedIn(page); }))
            {
                return true;
            }
            if (self->updating)
            {
                return false;
            }
            self->updating = true;
            const auto reset = wil::scope_exit([&]() noexcept { self->updating = false; });
            if (restoring)
            {
                return self->cancelLayout(page);
            }
            // A busy text provider must veto X before we withdraw any sibling.
            // Pages in other windows neither participate nor lose their views.
            for (const auto& session : self->sessions)
            {
                if (session.installedIn(page) && !self->prepareDetach(*session.display))
                {
                    return false;
                }
            }
            auto plan = self->captureLayout(page);
            if (self->smoke && plan && hasLivePlacement(page))
            {
                ++self->placedHeaders;
            }
            for (auto& session : self->sessions)
            {
                // Smoke-only weak witnesses, bounded by the longest cycle test.
                // No XAML object is kept alive for the sake of observing it.
                if (self->smoke && plan && session.installedIn(page) && self->retired.size() < 20 * limit)
                {
                    const auto& host = session.display->host;
                    self->retired.push_back({ target->page, host.tab->get_weak(), host.installedLeaf(), host.leaf->get_weak(), make_weak(host.view), session.display, target->workspace });
                }
                if (session.installedIn(page) && !self->unmount(session, page, true))
                {
                    return false;
                }
            }
            // Publish only after every member was successfully withdrawn.
            self->savedLayout = std::move(plan);
            return true;
        }
        catch (...)
        {
            LOG_CAUGHT_EXCEPTION();
            return false;
        }

        static bool workspaceStartup(TerminalPage& page, const Workspace::ModelAction& action)
        {
            const auto self = current.lock();
            if (!self || !self->workspaceLab || page._tabs.Size() || !Workspace::defaultStart(action) ||
                !WorkspaceActions::matches(page._settings, Workspace::profileId, nullptr))
            {
                return false;
            }
            const auto window = std::ranges::find_if(self->windows, [&](const Window& item) { return item.page.get().get() == &page; });
            if (window == self->windows.end() || !window->workspace)
            {
                return false;
            }
            if (self->smoke)
            {
                if (!self->nextNumber)
                {
                    Workspace::checkStartupScope(page._settings);
                }
                self->sampleRetirement();
            }
            const auto workspace = window->workspace;
            workspace->ensureHome(page);
            self->wake(); // The page may not have had any tabs on the first turn.
            // A second window is a chooser, never an implicit transfer. Capture
            // the exact unbound interval on reentry, not the next available row.
            if (!std::ranges::any_of(self->windows, [&](const Window& other) {
                    const auto live = other.page.get();
                    return live && live.get() != &page && !live->_windowPanesShutdown && !live->_windowCloseAccepted;
                }))
            {
                if (auto plan = std::exchange(self->savedLayout, std::nullopt))
                {
                    self->offerLayout(*window, std::move(*plan));
                    return true;
                }
                const auto ids = self->owner->IndependentSessions();
                if (ids.empty() && !self->nextNumber)
                {
                    workspace->launch = true;
                }
                else if (ids.size() == 1)
                {
                    const auto snapshot = self->owner->TryGetSessionSnapshot(ids.front());
                    if (snapshot && snapshot->independent && !snapshot->independent->finalizedAtMs && snapshot->independent->presentation == ContentManager::Presentation::Unbound)
                    {
                        workspace->resume = ids.front();
                        workspace->generation = snapshot->independent->generation;
                    }
                }
            }
            return true;
        }

        // The first tab must be synchronous, but a real shell can be bound only
        // after the window has a live identity and a measured XAML destination.
        void beginWorkspace()
        {
            for (auto& item : windows)
            {
                const auto workspace = item.workspace;
                if (!workspace || !item.pending.empty() || (!workspace->launch && !workspace->generation))
                {
                    continue;
                }
                const auto page = item.page.get();
                if (!page || !Manual::canAttach(*page) || composing(page.get()))
                {
                    continue;
                }
                const auto launch = workspace->launch;
                const auto generation = workspace->generation;
                if (generation)
                {
                    const auto snapshot = owner->TryGetSessionSnapshot(workspace->resume);
                    if (snapshot && snapshot->independent && snapshot->independent->generation == generation && snapshot->independent->resizing)
                    {
                        continue;
                    }
                }
                // Consume once, even on failure. A failed attach must not start
                // a new runspace or fall back to a different session.
                workspace->launch = false;
                workspace->generation = 0;
                if (workspace->atHome(*page) && (launch ? !nextNumber && sessions.empty() : sessions.size() == 1))
                {
                    handle({ item.page, workspace->resume, generation, launch ? Action::StartTab : Action::Show });
                }
                return;
            }
        }

        // Dispatch once per turn, not once per polling interval. A wake carries
        // no view, page or command. The timer remains a fallback for a missed
        // wake, measurements, expiry and observing a natural exit.
        void wake()
        {
            if (workspaceLab && timer && !wakeQueued)
            {
                wakeQueued = Queue::GetForCurrentThread().TryEnqueue([weak = weak_from_this()] {
                    if (const auto self = weak.lock(); self && self->timer)
                    {
                        self->wakeQueued = false;
                        self->tick();
                    }
                });
            }
        }

        void enqueue(Request request)
        {
            const auto page = request.page.get();
            if (!page || page->_windowPanesShutdown || page->_windowCloseAccepted || updating || composing(page.get()))
            {
                return;
            }
            const auto window = std::ranges::find_if(windows, [&](const Window& item) { return item.page.get() == page; });
            if (window == windows.end() || window->recovery)
            {
                return;
            }
            // A pending split must not block another window. Only consecutive
            // new tabs can safely queue against the same destination: a split
            // depends on current focus, and confirmation needs a visible arm.
            auto& pending = window->pending;
            if (!pending.empty() && (!workspaceLab || request.action != Action::StartTab || pending.back().action != Action::StartTab || pending.size() >= limit))
            {
                if (window->workspace)
                {
                    window->workspace->feedback = L"此窗口正在处理上一次操作，请稍后重试";
                }
                return;
            }
            if (request.action == Action::Split || request.action == Action::StartSplit)
            {
                request.destination = IndependentSplit::Capture(*page, powerShell, request.placement);
                if (!request.destination)
                {
                    feedback(request.page) = L"请选择已连接且可分屏的终端窗格";
                    return;
                }
            }
            pending.emplace_back(std::move(request));
            wake();
        }

        Button action(const Window& window, const wchar_t* label, const hstring& automationId, Action kind, guid id = {}, bool below = false)
        {
            auto button = IndependentPreview::Action(label, automationId);
            button.AllowFocusOnInteraction(false);
            button.IsTabStop(false);
            const WorkspaceSplit placement{ below ? Workspace::Direction::Down : Workspace::Direction::Right };
            const Request request{ window.page, id, owner->IndependentViewGeneration(id), kind, placement };
            button.Click([weak = weak_from_this(), request](const auto& sender, auto&&) {
                if (const auto self = weak.lock())
                {
                    if (request.action == Action::StartSplit && self->workspaceLab)
                    {
                        using namespace Microsoft::Terminal::Settings::Model;
                        if (const auto page = request.page.get())
                        {
                            const SplitPaneArgs split{ SplitType::Profile, request.placement.edge, request.placement.share, nullptr };
                            page->_actionDispatch->DoAction(sender, ActionAndArgs{ ShortcutAction::SplitPane, split });
                        }
                        return;
                    }
                    self->enqueue(request);
                }
            });
            return button;
        }

        void addWorkspaceBar(Window& window, const Panel& panel)
        {
            using namespace Windows::UI::Xaml;
            const auto workspace = window.workspace = std::make_shared<Workspace>();
            const Panel buttons;
            buttons.Orientation(Controls::Orientation::Horizontal);
            buttons.Spacing(6);
            workspace->right = action(window, L"右分屏", L"U6Right", Action::StartSplit);
            workspace->down = action(window, L"下分屏", L"U6Down", Action::StartSplit, {}, true);
            workspace->drawer = panel;
            window.retry = action(window, L"重试恢复布局", L"U7Retry", Action::RetryLayout);
            window.retry.Visibility(Visibility::Collapsed);
            buttons.Children().Append(window.retry);
            window.start.Content(box_value(L"新建后台"));
            Controls::ToolTipService::SetToolTip(workspace->right, box_value(L"在当前窗格右侧新建 PowerShell  ·  Alt+Shift++"));
            Controls::ToolTipService::SetToolTip(workspace->down, box_value(L"在当前窗格下方新建 PowerShell  ·  Alt+Shift+−"));
            Controls::ToolTipService::SetToolTip(window.start, box_value(L"新建后台 PowerShell，不改变当前布局"));
            for (const auto& button : { workspace->right, workspace->down, window.start })
            {
                button.IsEnabled(false);
                button.Padding({ 10, 3, 10, 3 });
                buttons.Children().Append(button);
            }
            if (smoke)
            {
                addWorkspaceProbes(window, buttons);
            }
            window.heading.TextWrapping(TextWrapping::NoWrap);
            window.heading.TextTrimming(TextTrimming::CharacterEllipsis);
            window.list.Visibility(Visibility::Collapsed);
            panel.Margin({ 12, 4, 12, 4 });
            panel.Children().Append(IndependentPreview::Line(window.heading, buttons));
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
            window.start = action(window, powerShell ? L"新建 PowerShell" : L"新建后台终端", L"B9Start", Action::Start);
            window.start.IsEnabled(false);
            if (workspaceLab)
            {
                addWorkspaceBar(window, panel);
            }
            else
            {
                panel.Children().Append(IndependentPreview::Line(window.heading, window.start));
            }
            window.list.Spacing(4);
            panel.Children().Append(window.list);
            if (powerShell)
            {
                using namespace Windows::UI::Xaml::Controls;
                window.output = ScrollViewer{};
                window.output.MaxHeight(175);
                window.output.Visibility(Visibility::Collapsed);
                window.output.HorizontalScrollBarVisibility(ScrollBarVisibility::Auto);
                window.output.HorizontalScrollMode(ScrollMode::Enabled);
                window.finalText = TextBlock{};
                window.finalText.FontFamily(Windows::UI::Xaml::Media::FontFamily{ L"Consolas" });
                window.finalText.FontSize(12);
                Automation::SetAutomationId(window.finalText, L"U2FinalText");
                window.output.Content(window.finalText);
                panel.Children().Append(window.output);
            }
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
                const auto append = [&](const wchar_t* label, const wchar_t* prefix, Action kind, const bool below = false) {
                    auto button = action(window, label, prefix + suffix, kind, id, below);
                    if (window.workspace)
                    {
                        button.Padding({ 9, 3, 9, 3 });
                    }
                    buttons.Children().Append(button);
                    return button;
                };
                if (smoke)
                {
                    row.sample = append(powerShell ? L"下一步测试" : L"测试输入", L"B9Sample-", Action::Sample);
                    if (powerShell)
                    {
                        row.tabMenu = append(L"标签菜单", L"U4Menu-", Action::TabMenu);
                    }
                }
                row.show = append(L"打开", L"B9Show-", Action::Show);
                row.split = append(workspaceLab ? L"右侧打开" : L"分屏打开", L"B9Split-", Action::Split);
                if (window.workspace)
                {
                    row.below = append(L"下方打开", L"U6Below-", Action::Split, true);
                }
                if (powerShell)
                {
                    row.activate = append(L"定位", L"U5Activate-", Action::Activate);
                }
                row.restore = append(L"恢复", L"B9Restore-", Action::Restore);
                row.detach = append(L"回到后台", L"B9Detach-", Action::Detach);
                row.stop = append(L"终止", L"B9Stop-", Action::Stop);
                if (powerShell)
                {
                    row.review = append(L"查看末屏", L"U2Review-", Action::Review);
                    row.remove = append(L"移除记录", L"U2Remove-", Action::Remove);
                }
                window.list.Children().Append(IndependentPreview::Line(row.text, buttons));
            }
        }

        auto find(const guid& id)
        {
            return std::ranges::find_if(sessions, [&](const Session& session) { return session.receipt.launch.sessionId == id; });
        }

        void start(TerminalPage& page)
        {
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_BUSY), owner->IndependentCharges().records >= limit);
            static_assert(Manual::columns == ColdBindPowerShell::Columns && Manual::rows == ColdBindPowerShell::Rows);
            if (powerShell && smoke && !nextNumber)
            {
                ShellView::CheckRecipe();
            }
            auto receipt = powerShell ? ShellView::Start(*owner, page._settings, nextNumber + 1, workspaceLab) : Manual::startPad(page, *owner, true);
            THROW_IF_FAILED(receipt.launch.result);
            const auto id = receipt.launch.sessionId;
            auto rollback = wil::scope_exit([&]() noexcept { owner->CloseIndependent(id); });
            const auto snapshot = owner->TryGetSessionSnapshot(id);
            THROW_HR_IF(E_UNEXPECTED, !snapshot || !snapshot->independent || snapshot->contentId != receipt.contentId || snapshot->process.root.pid != receipt.launch.rootPid);
            wil::unique_handle process;
            if (powerShell)
            {
                THROW_HR_IF_NULL(E_UNEXPECTED, receipt.observations.get());
                if (smoke)
                {
                    // Hold one client's handoff without stopping another grid.
                    auto& gate = receipt.observations->resumeResize;
                    gate.create(wil::EventOptions::ManualReset, fmt::format(L"Local\\WT.U5.{}.resize", to_hstring(id).c_str()).c_str());
                    gate.SetEvent();
                }
            }
            else
            {
                // The original pad has a single-process lifetime. Shell status
                // comes from the runtime and requires no extra process handle.
                const auto content = owner->TryLookupIndependent(id);
                THROW_IF_FAILED(content.Core().Connection().as<Microsoft::Terminal::TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(process.addressof()));
                THROW_HR_IF(E_UNEXPECTED, GetProcessId(process.get()) != receipt.launch.rootPid);
            }
            sessions.push_back({ std::move(receipt), std::move(process), ++nextNumber, GetTickCount64() + lifetime });
            rollback.release();
        }

        // Coalesce drag notifications. A size event is a wake-up, never a
        // queued rectangle or a reference to a control that might be retired.
        void pace(const bool fast)
        {
            uint32_t interval = fast ? 32 : 200;
            if (workspaceLab && windows.empty())
            {
                // No view to measure or update. The owner has its own sweep;
                // our next deadline is the earliest original lab expiration.
                const auto now = GetTickCount64();
                interval = 30000;
                for (const auto& session : sessions)
                {
                    interval = static_cast<uint32_t>(std::min<uint64_t>(interval, session.expires > now ? session.expires - now : 1));
                }
            }
            if (timer && intervalMs != interval)
            {
                // Changing Interval alone leaves the previous deadline armed.
                // A just-opened window must not wait for the windowless tick
                // (which can be later than the entire presentation deadline).
                timer.Stop();
                timer.Interval(std::chrono::milliseconds{ interval });
                timer.Start();
                intervalMs = interval;
            }
        }

        std::shared_ptr<Manual> prepareView(TerminalPage& page, Window& window, Session& session)
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, session.display || (!powerShell && anyBound()) || !Manual::canAttach(page));
            if (!window.witness)
            {
                window.witness = owner->CreateIndependentWindow(page._WindowProperties.WindowId());
            }
            auto view = std::make_shared<Manual>(session.receipt.observations ? *session.receipt.observations : ColdBindObservations);
            view->owner = owner;
            view->windows[0].page = window.page;
            view->windows[0].witness = window.witness;
            window.closeReview();
            view->prepared = session.prepared;
            auto& host = view->host;
            host.receipt = session.receipt;
            host.original = owner->TryLookupIndependent(session.receipt.launch.sessionId);
            THROW_HR_IF(RO_E_CLOSED, !host.original || host.original.Id() != session.receipt.contentId);
            host.connection = host.original.Core().Connection();
            if (window.workspace)
            {
                view->surface = window.workspace;
                host.beforeLastDetach = [weak = std::weak_ptr{ window.workspace }](TerminalPage& target) {
                    if (const auto surface = weak.lock())
                    {
                        surface->ensureHome(target);
                    }
                };
            }
            return view;
        }

        std::function<void()> detachAction(const Window& window, const std::shared_ptr<Manual>& view)
        {
            if (!powerShell)
            {
                return {};
            }
            return [weak = weak_from_this(), target = std::weak_ptr{ view }, origin = window.page] {
                const auto self = weak.lock();
                const auto visible = target.lock();
                if (self && visible && visible->phase == Manual::Phase::Active)
                {
                    const auto& binding = visible->host.binding;
                    const auto currentSession = self->find(binding.sessionId);
                    if (currentSession != self->sessions.end() && currentSession->display == visible)
                    {
                        self->enqueue({ origin, binding.sessionId, binding.generation, Action::Detach });
                    }
                }
            };
        }

        hstring viewId(const Session& session) const
        {
            return powerShell ? L"U5Shell-" + to_hstring(session.receipt.launch.sessionId) : hstring{ L"B9Pad" };
        }

        void wireView(Window& window, Session& session)
        {
            const auto& view = session.display;
            auto& host = view->host;
            session.prepared = true;
            if (window.workspace)
            {
                const auto keys = make_self<Workspace::Keys>();
                keys->page = window.page;
                keys->view = view;
                keys->cookie = host.trace.binding;
                host.leaf->canSplit = [weak = weak_from_this(), target = std::weak_ptr{ view }] {
                    const auto self = weak.lock();
                    return self && self->canSplit(target.lock());
                };
                session.keys = keys->get_weak();
                host.view.KeyBindings(*keys);
                if (window.workspace->home.get() && sessions.size() == 1)
                {
                    window.workspace->expanded = false;
                }
            }
            if (powerShell)
            {
                host.view.SizeChanged([weak = weak_from_this(), target = std::weak_ptr{ view }, cookie = host.trace.binding](auto&&, auto&&) {
                    const auto visible = target.lock();
                    if (const auto self = weak.lock(); self && visible && visible->host.binding.generation && visible->host.trace.binding == cookie)
                    {
                        self->pace(true);
                    }
                });
                pace(true);
            }
        }

        void show(TerminalPage& page, Window& window, Session& session, const std::optional<IndependentSplit>& destination)
        {
            const auto view = prepareView(page, window, session);
            auto& host = view->host;
            auto& display = session.display;
            display = view; // Validation during layout must see this exact view.
            try
            {
                const auto title = powerShell ? ShellView::Title(session.number, workspaceLab) : fmt::format(L"B9 · 练习 {}", session.number);
                view->attach(page, hstring{ title }, viewId(session), destination, detachAction(window, view), workspaceLab);
                wireView(window, session);
            }
            catch (...)
            {
                const auto hr = wil::ResultFromCaughtException();
                session.prepared = view->prepared;
                display.reset();
                if (window.workspace)
                {
                    window.workspace->expanded = true; // The launch succeeded even if staging failed.
                }
                if (destination && hr == E_BOUNDS && host.leaf)
                {
                    auto& message = feedback(window.page);
                    message = L"分屏空间不足，请放大窗口或点「打开」";
                    if (smoke)
                    {
                        message += fmt::format(L" · 分屏失败 host={:.1f}×{:.1f} installed={} leaf={:.1f}×{:.1f} need={:.1f}×{:.1f}",
                                               page._tabContent.ActualWidth(),
                                               page._tabContent.ActualHeight(),
                                               static_cast<bool>(host.installedLeaf()),
                                               host.leaf->root.ActualWidth(),
                                               host.leaf->root.ActualHeight(),
                                               host.leaf->minimum.Width,
                                               host.leaf->minimum.Height);
                    }
                    view->detach(page);
                    return;
                }
                view->detach(page);
                throw;
            }
        }

        bool prepareDetach(const Manual& view)
        {
            const auto snapshot = owner->TryGetSessionSnapshot(view.host.binding.sessionId);
            const auto sealed = powerShell && snapshot && snapshot->independent && snapshot->independent->finalizedAtMs;
            const auto hr = sealed || view.host.leaf->Closed() ? S_OK : view.host.trace.textInput(view.host.view, ColdBindTrace::TextAction::PrepareDetach);
            if (hr == HRESULT_FROM_WIN32(ERROR_BUSY))
            {
                feedback(view.windows[0].page) = L"请先确认或取消候选词";
                return false;
            }
            THROW_IF_FAILED(hr);
            return true;
        }

        bool unmount(Session& session, TerminalPage& page, bool closingWindow)
        {
            if (!session.installedIn(page) || (!closingWindow && !prepareDetach(*session.display)))
            {
                return false;
            }
            if (!session.display->host.leaf->Closed())
            {
                session.display->detach(page, closingWindow);
                if (workspaceLab && smoke && !closingWindow)
                {
                    // Probe exactly the withdrawn interval before clearing the
                    // display. No composition, focus or sizing may be reported.
                    const auto& view = *session.display;
                    const auto& host = view.host;
                    Microsoft::Terminal::Control::PanelMeasurement measurement{};
                    THROW_HR_IF(E_UNEXPECTED, host.view || view.composing() || !host.trace.textInput || !host.trace.fitPanel);
                    THROW_HR_IF(E_UNEXPECTED, host.trace.textInput(host.view, ColdBindTrace::TextAction::Active) != RO_E_CLOSED);
                    THROW_HR_IF(E_UNEXPECTED, host.trace.fitPanel(host.view, measurement) != RO_E_CLOSED);
                }
            }
            session.display.reset();
            return true;
        }

        void handle(const Request& request)
        {
            const auto page = request.page.get();
            if (!page || page->_windowPanesShutdown || page->_windowCloseAccepted || composing(page.get()))
            {
                return;
            }
            const auto window = std::ranges::find_if(windows, [&](const auto& item) { return item.page.get() == page; });
            if (window == windows.end())
            {
                return;
            }
            note.clear();
            auto& message = feedback(request.page);
            message.clear();
            if (const auto& workspace = window->workspace)
            {
                if (smoke)
                {
                    ++workspace->delivered;
                }
                workspace->launch = false;
                workspace->generation = 0;
                if (request.action == Action::RetryLayout)
                {
                    auto plan = std::exchange(window->retryLayout, std::nullopt);
                    if (plan && workspace->atHome(*page))
                    {
                        offerLayout(*window, std::move(*plan));
                    }
                    return;
                }
                window->retryLayout.reset(); // A manual choice supersedes an uncommitted layout.
                if (request.action == Action::ToggleList)
                {
                    window->closeReview();
                    window->confirming = {}; // A concealed button cannot stay armed.
                    workspace->expanded = !workspace->expanded;
                    return;
                }
                if (request.action == Action::Start || request.action == Action::Detach)
                {
                    workspace->expanded = true;
                }
            }
            if (request.action == Action::Start || request.action == Action::StartTab || request.action == Action::StartSplit)
            {
                const auto foreground = request.action != Action::Start;
                if (foreground && (!powerShell || !Manual::canAttach(*page)))
                {
                    message = L"窗口未就绪，请重试";
                    return;
                }
                if (request.action == Action::StartSplit && (!request.destination || !request.destination->Matches(*page)))
                {
                    message = L"目标窗格已改变，请重试";
                    return;
                }
                if (workspaceLab && request.action == Action::StartSplit && !IndependentSplit::FitsPair(*page, request.destination->placement))
                {
                    message = L"分屏空间不足，请放大窗口";
                    return;
                }
                if (workspaceLab && !WorkspaceActions::matches(page->_settings, Workspace::profileId, nullptr))
                {
                    message = L"工作区配置已改变，请重新选择";
                    return;
                }
                if (!owner->PreviewReachable() || owner->IndependentCharges().records >= limit)
                {
                    message = L"当前无法新建，请检查会话数量和重开入口";
                    return;
                }
                start(*page);
                if (foreground)
                {
                    // Start is irreversible. Keep this one record available
                    // even if its requested placement subsequently fails.
                    show(*page, *window, sessions.back(), request.destination);
                }
                return;
            }
            const auto id = request.id;
            const auto session = find(id);
            const auto snapshot = owner->TryGetSessionSnapshot(id);
            if (session == sessions.end() || !snapshot || !snapshot->independent || !request.generation || snapshot->independent->generation != request.generation || snapshot->contentId != session->receipt.contentId)
            {
                return;
            }
            if (powerShell && snapshot->independent->finalizedAtMs)
            {
                if (request.action == Action::Remove)
                {
                    window->closeReview();
                    owner->CloseIndependent(id);
                }
                else if (request.action == Action::Review)
                {
                    const auto wasOpen = window->reviewing == id;
                    window->closeReview();
                    if (!wasOpen)
                    {
                        window->finalText.Text(ShellView::FinalText(*owner, id));
                        window->reviewing = id;
                        window->output.Visibility(Visibility::Visible);
                    }
                }
                return;
            }
            const auto& display = session->display;
            const auto mounted = session->installedIn(*page);
            if ((request.action == Action::Show || request.action == Action::Split) && !display && !snapshot->independent->resizing && (powerShell || !anyBound()))
            {
                if (request.action == Action::Split && (!request.destination || !request.destination->Matches(*page)))
                {
                    message = L"目标窗格已改变，请重试";
                    return;
                }
                if (workspaceLab && request.action == Action::Split && !IndependentSplit::FitsPair(*page, request.destination->placement))
                {
                    message = L"分屏空间不足，请放大窗口";
                    return;
                }
                show(*page, *window, *session, request.destination);
            }
            else if ((request.action == Action::Restore || request.action == Action::Activate) && mounted)
            {
                const auto& host = display->host;
                const auto index = page->_GetTabIndex(*host.tab);
                if (!index || FAILED(display->validate(host.trace.binding)) || !page->_SelectTab(*index))
                {
                    return;
                }
                if (host.hidden())
                {
                    if (request.action != Action::Restore || !host.tab->ApplyPaneVisibility(Tab::PaneAction::Restore, host.layoutId))
                    {
                        return;
                    }
                    display->hiddenSinceFrame = true;
                }
                if (const auto leaf = host.installedLeaf(); leaf && leaf->Id() && host.tab->FocusPane(*leaf->Id()))
                {
                    display->needsFocus = true;
                    display->updatePresentation(*page, GetTickCount64());
                }
            }
            else if (request.action == Action::Detach && mounted)
            {
                unmount(*session, *page, false);
            }
            else if (request.action == Action::TabMenu && smoke && powerShell && mounted && display->phase == Manual::Phase::Active)
            {
                // Let UIA exercise the real tab menu without desktop clicks.
                const auto& host = display->host;
                THROW_IF_FAILED(display->validate(host.trace.binding));
                if (host.tab->GetRootPane() == host.installedLeaf())
                {
                    // A point near the top leaves room for the full menu on
                    // short desktops. Do not invoke an offscreen menu item.
                    const auto menu = host.tab->TabViewItem().ContextFlyout().as<Windows::UI::Xaml::Controls::MenuFlyout>();
                    menu.ShowAt(host.view, Windows::Foundation::Point{ 4, 4 });
                }
            }
            else if (request.action == Action::Stop && (!display || mounted))
            {
                // A confirmation belongs to the clicked row in this window.
                // Neither a second window nor a later binding can consume it.
                if (!window->confirmingStop(id, request.generation))
                {
                    window->confirming = id;
                    window->confirmGeneration = request.generation;
                    window->confirmUntil = GetTickCount64() + 5000;
                    return;
                }
                window->confirming = {};
                if (!mounted || unmount(*session, *page, false))
                {
                    owner->CloseIndependent(id);
                }
            }
            else if (request.action == Action::Sample && smoke && mounted && display->phase == Manual::Phase::Active && !display->host.hidden())
            {
                // Admission requires a matching frame. A later pixel-only
                // redraw must not discard an already accepted input. Recheck
                // the binding and focus; live reflow orders input in the core.
                const auto& host = display->host;
                THROW_IF_FAILED(display->validate(host.trace.binding));
                if (powerShell)
                {
                    THROW_HR_IF(RO_E_CLOSED, !ColdBindFocus::focused(host.view) || host.view.Connection() != host.connection || host.connection.SessionId() != id);
                    ShellView::Step(host.view, request.generation, session->smokeStep);
                }
                else
                {
                    THROW_HR_IF(E_FAIL, host.trace.textInput(host.view, ColdBindTrace::TextAction::FixedCommit) != S_OK);
                }
            }
        }

        void reconcile()
        {
            if (workspaceLab)
            {
                progressLayouts();
            }
            const auto now = GetTickCount64();
            for (auto& session : sessions)
            {
                auto& display = session.display;
                if (display && display->staging)
                {
                    continue; // The group owns pre-presentation rollback.
                }
                // A shell's root can exit before its last ConPTY client. Only
                // the original single-process editor follows its root here.
                if (now >= session.expires || (!powerShell && WaitForSingleObject(session.process.get(), 0) != WAIT_TIMEOUT))
                {
                    if (display)
                    {
                        display->stop();
                        display.reset();
                    }
                    owner->CloseIndependent(session.receipt.launch.sessionId);
                    continue;
                }
                if (!display)
                {
                    continue;
                }
                try
                {
                    reconcileView(display, now);
                }
                catch (...)
                {
                    const auto hr = wil::ResultFromCaughtException();
                    feedback(display->windows[0].page) = fmt::format(L"会话 {} 显示失败 {:08X}", session.number, static_cast<unsigned>(hr));
                    // Retire only this presentation. A failure is never a
                    // reason to detach a sibling, close it or restart a shell.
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
            std::erase_if(windows, [](const auto& window) {
                const auto page = window.page.get();
                return !page || page->_windowPanesShutdown;
            });
            std::erase_if(sessions, [&](const auto& session) {
                return !session.display && !owner->TryLookupIndependent(session.receipt.launch.sessionId);
            });
        }

        void reconcileView(std::shared_ptr<Manual>& display, const uint64_t now)
        {
            const auto page = display->windows[0].live();
            const auto& host = display->host;
            const auto status = owner->TryGetSessionSnapshot(host.receipt.launch.sessionId);
            if (!page || !host.tab || !page->_GetTabIndex(*host.tab) || !status || !status->independent)
            {
                // Explicit pane/tab close, confirmed Quit or recovery-panel Close.
                // A normal window close has already unmounted its own leaves.
                display->stop();
                display.reset();
            }
            else if (powerShell && status->independent->finalizedAtMs)
            {
                // A natural exit is not a pane-close request. Drop the
                // presentation and keep the sealed record for inspection.
                display->detach(*page);
                display.reset();
            }
            else
            {
                if (workspaceLab && display->phase == Manual::Phase::Presenting && (host.hidden() || page->_GetFocusedTabImpl() != host.tab))
                {
                    // A second rapid new-tab action may win the race against
                    // the first tab's initial frame. Keep the first binding
                    // eligible for group capture without admitting input.
                    display->phase = Manual::Phase::Deferred;
                }
                display->updatePresentation(*page, now);
                if (display->phase == Manual::Phase::Detached)
                {
                    feedback(display->windows[0].page) = display->note;
                    display.reset();
                }
            }
        }

        void refresh()
        {
            if (windows.empty())
            {
                return; // No XAML trees or terminal text reads while windowless.
            }
            const auto ids = owner->IndependentSessions();
            const auto reachable = owner->PreviewReachable();
            const auto bound = anyBound();
            const auto unbound = std::ranges::any_of(sessions, [](const auto& session) { return !session.display; });
            for (auto& window : windows)
            {
                const auto page = window.page.get();
                if (!page || page->_windowPanesShutdown)
                {
                    continue;
                }
                if (window.recovery)
                {
                    window.start.IsEnabled(false);
                    window.retry.Visibility(Visibility::Collapsed);
                    window.workspace->toggle.IsEnabled(false);
                    window.workspace->vertical.IsEnabled(false);
                    window.workspace->compact.IsEnabled(false);
                    window.workspace->right.IsEnabled(false);
                    window.workspace->down.IsEnabled(false);
                    window.heading.Text(L"U8  ·  正在恢复工作区…");
                    window.workspace->setLabels(L"正在恢复…", L"恢复中", L"正在恢复工作区");
                    continue;
                }
                const auto queued = !window.pending.empty() && window.pending.front().destination.has_value();
                if (const auto& workspace = window.workspace)
                {
                    if (!note.empty() || !workspace->feedback.empty() || !reachable)
                    {
                        workspace->expanded = true;
                    }
                    workspace->drawer.Visibility(workspace->expanded || workspace->atHome(*page) ? Visibility::Visible : Visibility::Collapsed);
                }
                const auto showRows = !window.workspace || window.workspace->drawer.Visibility() == Visibility::Visible;
                // Bind callbacks to the interval that installed the row, not
                // the interval that happens to be current on a delayed click.
                if (showRows && (!std::ranges::equal(window.rows, ids, {}, &Row::id) ||
                                 std::ranges::any_of(window.rows, [&](const Row& row) { return row.generation != owner->IndependentViewGeneration(row.id); })))
                {
                    rebuild(window, ids);
                }
                if (window.reviewing != guid{} && std::ranges::find(ids, window.reviewing) == ids.end())
                {
                    window.closeReview();
                }
                const auto busy = composing(page.get());
                window.start.IsEnabled(reachable && !busy && owner->IndependentCharges().records < limit);
                const auto canOpen = !busy && (powerShell || !bound) && Manual::canAttach(*page);
                // Do not change the heading (and hence panel height) while
                // restoring the only shell. No row needs a split target then.
                const auto target = showRows && canOpen && (unbound || workspaceLab) ? IndependentSplit::Capture(*page, powerShell) : std::nullopt;
                const auto canSplit = target.has_value();
                const auto rightRoom = canSplit && (!workspaceLab || IndependentSplit::FitsPair(*page, { Workspace::Direction::Right }));
                const auto downRoom = canSplit && workspaceLab && IndependentSplit::FitsPair(*page, { Workspace::Direction::Down });
                if (powerShell && smoke && !workspaceLab)
                {
                    Automation::SetHelpText(window.heading, fmt::format(L"target={} queued={}", target ? to_hstring(target->anchor.sessionId).c_str() : L"-", queued));
                }
                auto hint = bound ? L"关窗口会先解绑 · 关闭窗格或标签会终止" : L"关闭窗口后仍运行 · 重开同一程序可找回";
                if (busy)
                {
                    hint = L"请先确认或取消候选词";
                }
                else if (!powerShell && bound && ids.size() > 1)
                {
                    hint = L"一次显示一个会话 · 切换前请先点「回到后台」";
                }
                else if (canOpen && !canSplit && unbound)
                {
                    hint = powerShell ? L"分屏需选中可用终端 · 也可点「打开」新建标签" : L"可点「打开」新建标签 · 分屏需要单窗格且未开启保持运行的终端标签";
                }
                const auto name = workspaceLab ? L"U8  ·  PowerShell" : (powerShell ? L"U5  ·  PowerShell 7" : L"B9  ·  后台终端");
                std::wstring activeStatus;
                if (const auto& workspace = window.workspace)
                {
                    const auto selected = page->_GetFocusedTabImpl();
                    const auto active = std::ranges::find_if(sessions, [&](const Session& s) {
                        return s.installedIn(*page) && s.display->host.tab == selected && s.display->phase == Manual::Phase::Active &&
                               selected && selected->GetActivePane() == s.display->host.installedLeaf();
                    });
                    if (active != sessions.end())
                    {
                        workspace->retireHome(*page);
                    }
                    const auto home = workspace->atHome(*page);
                    const auto expanded = workspace->expanded || home;
                    window.list.Visibility(expanded ? Visibility::Visible : Visibility::Collapsed);
                    window.retry.Visibility(home && window.retryLayout ? Visibility::Visible : Visibility::Collapsed);
                    window.retry.IsEnabled(home && window.retryLayout && !busy);
                    for (const auto& entry : { workspace->toggle, workspace->vertical, workspace->compact })
                    {
                        entry.Visibility(home ? Visibility::Collapsed : Visibility::Visible);
                        entry.IsEnabled(!home && !busy && !ids.empty());
                    }
                    const auto now = GetTickCount64();
                    const auto left = active == sessions.end() ? 0 : (std::max(now, active->expires) - now + 999) / 1000;
                    const auto countdown = left ? fmt::format(L"{:02}:{:02}", left / 60, left % 60) : L"--:--";
                    const auto verb = expanded ? L"收起" : L"会话";
                    workspace->setLabels(page->_isVerticalLayout ? fmt::format(L"{} {}", verb, countdown) : fmt::format(L"{} {}/{}  ·  {}", verb, ids.size(), limit, countdown),
                                         fmt::format(L"{}\n{}", verb, countdown),
                                         fmt::format(L"{} {}/{}，{}，当前会话剩余 {}", name, ids.size(), limit, expanded ? L"收起会话" : L"展开会话", countdown));
                    workspace->right.Visibility(home ? Visibility::Collapsed : Visibility::Visible);
                    workspace->down.Visibility(home ? Visibility::Collapsed : Visibility::Visible);
                    workspace->right.IsEnabled(rightRoom && window.start.IsEnabled());
                    workspace->down.IsEnabled(downRoom && window.start.IsEnabled());
                    if (!busy)
                    {
                        if (home)
                        {
                            hint = L"请选择会话，或点 ＋ 新建";
                        }
                        else if (ids.size() >= limit)
                        {
                            hint = L"已达会话上限，请先终止或移除已结束的记录";
                        }
                        else if (canSplit && (!rightRoom || !downRoom))
                        {
                            hint = !rightRoom && !downRoom ? L"分屏空间不足，请放大窗口" : (rightRoom ? L"下方空间不足，请增加窗口高度" : L"右侧空间不足，请加宽窗口");
                        }
                        else if (!canSplit)
                        {
                            hint = L"分屏需选中已连接的窗格，且没有隐藏或缩放窗格";
                        }
                        else if (active != sessions.end())
                        {
                            activeStatus = fmt::format(L"PID {}  ·  剩余 {}:{:02}  ·  {}", active->receipt.launch.rootPid, left / 60, left % 60, unbound && !expanded ? L"有后台会话或已结束记录" : L"关窗口保留 · 关窗格结束");
                            hint = activeStatus.c_str();
                        }
                    }
                    if (smoke)
                    {
                        const auto menu = page->_newTabButton.Flyout();
                        const auto mode = !page->_isVerticalLayout ? L"horizontal" : (page->_isVerticalRailCollapsed ? L"compact" : L"vertical");
                        const auto facts = fmt::format(L"tabs={} home={} expanded={} ready={} idle={} mode={} changing={} menu={} delivered={} open={} opened={} closed={} deferredFocus={} target={} queued={}", page->_tabs.Size(), home, expanded, active != sessions.end(), quietTicks, mode, page->_changingTabLayout, workspace->menuRevision, workspace->delivered, menu && menu.IsOpen(), workspace->openings, workspace->closures, workspace->deferredFocus, target ? to_hstring(target->anchor.sessionId).c_str() : L"-", queued);
                        Automation::SetHelpText(window.heading, facts);
                        Automation::SetHelpText(workspace->toggle, facts);
                        Automation::SetHelpText(workspace->vertical, facts);
                        Automation::SetHelpText(workspace->compact, facts);
                        const auto usage = owner->IndependentCharges();
                        Automation::SetItemStatus(window.heading, fmt::format(L"records={} cells={} rowBytes={} imageBytes={}{}", usage.records, usage.cells, usage.rowBytes, usage.imageBytes, retiredStatus));
                    }
                }
                if (!showRows)
                {
                    continue; // No per-row XAML or UIA work for a closed drawer.
                }
                const auto status = reachable ? hint : L"当前无法重新打开，已暂停新建";
                const auto& message = window.workspace && note.empty() ? window.workspace->feedback : note;
                const auto heading = workspaceLab ? fmt::format(L"{} {}/{}    {}", name, ids.size(), limit, message.empty() ? status : message.c_str()) :
                                                    fmt::format(L"{} {}/{}    {}    {}", name, ids.size(), limit, status, note);
                if (window.heading.Text() != heading)
                {
                    window.heading.Text(heading);
                }
                for (auto& row : window.rows)
                {
                    const auto session = find(row.id);
                    const auto snapshot = owner->TryGetSessionSnapshot(row.id);
                    if (session == sessions.end() || !snapshot || !snapshot->independent || snapshot->independent->generation != row.generation || snapshot->contentId != session->receipt.contentId)
                    {
                        continue;
                    }
                    const auto finished = powerShell && snapshot->independent->finalizedAtMs != 0;
                    const auto mounted = snapshot->independent->presentation == ContentManager::Presentation::Bound;
                    const auto& display = session->display;
                    const auto local = mounted && session->installedIn(*page);
                    const auto ready = local && display->phase == Manual::Phase::Active;
                    const auto deferred = local && display->phase == Manual::Phase::Deferred;
                    const auto hidden = local && display->host.hidden();
                    auto state = mounted ? L"另一窗口已打开" : L"后台运行";
                    if (local)
                    {
                        state = ready ? L"已连接" : (deferred ? L"其他标签" : L"正在打开");
                        if (hidden)
                        {
                            state = L"已隐藏";
                        }
                    }
                    std::wstring text;
                    if (powerShell)
                    {
                        const auto& root = snapshot->process.root;
                        const auto complete = snapshot->independent->drain == Microsoft::Terminal::TerminalConnection::DrainStatus::Complete;
                        if (finished)
                        {
                            const auto code = root.hasExitCode ? std::to_wstring(root.exitCode) : L"未知";
                            text = fmt::format(L"PowerShell {}   ·   已结束   ·   PID {}   ·   退出码 {}{}", session->number, root.pid, code, complete ? L"" : L"   ·   输出不完整");
                        }
                        else
                        {
                            const auto elapsed = (GetTickCount64() - (session->expires - lifetime)) / 1000;
                            text = fmt::format(L"PowerShell {}   ·   {}   ·   PID {}   T+{}s   / 限时 15 分钟", session->number, state, root.pid, elapsed);
                            if (ready && !snapshot->independent->resizing)
                            {
                                text += fmt::format(L"   ·   {} × {}", display->host.view.ViewWidth(), display->host.view.ViewHeight());
                                if (display->host.tab != page->_GetFocusedTabImpl())
                                {
                                    text += L"   ·   其他标签";
                                }
                            }
                            else if (snapshot->independent->resizing && !mounted)
                            {
                                text += L"   ·   正在完成上次尺寸调整";
                            }
                        }
                        row.review.Visibility(finished && complete ? Visibility::Visible : Visibility::Collapsed);
                        row.review.IsEnabled(!busy);
                        const hstring label{ window.reviewing == row.id ? L"收起末屏" : L"查看末屏" };
                        if (unbox_value<hstring>(row.review.Content()) != label)
                        {
                            row.review.Content(box_value(label));
                        }
                        row.remove.Visibility(finished ? Visibility::Visible : Visibility::Collapsed);
                    }
                    else if (const auto content = owner->TryLookupIndependent(row.id))
                    {
                        text = fmt::format(L"练习 {}   ·   {}   ·   PID {}   {}   / 15 分钟", session->number, state, snapshot->process.root.pid, content.Core().Title().c_str());
                    }
                    if (row.text.Text() != text)
                    {
                        row.text.Text(text);
                    }
                    row.show.Visibility(mounted || finished ? Visibility::Collapsed : Visibility::Visible);
                    row.show.IsEnabled(canOpen && !snapshot->independent->resizing);
                    row.split.Visibility(mounted || finished || (window.workspace && window.workspace->atHome(*page)) ? Visibility::Collapsed : Visibility::Visible);
                    row.split.IsEnabled(rightRoom && !snapshot->independent->resizing);
                    if (row.below)
                    {
                        row.below.Visibility(row.split.Visibility());
                        row.below.IsEnabled(downRoom && !snapshot->independent->resizing);
                    }
                    if (row.activate)
                    {
                        row.activate.Visibility(local && !hidden ? Visibility::Visible : Visibility::Collapsed);
                        row.activate.IsEnabled(local && !hidden && !busy);
                    }
                    row.restore.Visibility(hidden ? Visibility::Visible : Visibility::Collapsed);
                    row.restore.IsEnabled(hidden && !busy);
                    row.detach.Visibility(local ? Visibility::Visible : Visibility::Collapsed);
                    row.detach.IsEnabled((ready || deferred) && !busy);
                    row.stop.Visibility(finished ? Visibility::Collapsed : Visibility::Visible);
                    row.stop.IsEnabled(!busy && (!mounted || ready || deferred));
                    const hstring label{ window.confirmingStop(row.id, row.generation) ? L"确认终止" : L"终止" };
                    if (unbox_value<hstring>(row.stop.Content()) != label)
                    {
                        row.stop.Content(box_value(label));
                    }
                    if (row.sample)
                    {
                        if (deferred)
                        {
                            const auto& host = display->host;
                            Automation::SetHelpText(row.text, fmt::format(L"deferred=true binding={} content={} tab={} index={} cookie={}", row.generation, snapshot->contentId, host.tab->StableId().c_str(), page->_GetTabIndex(*host.tab).value_or(UINT32_MAX), host.trace.binding));
                        }
                        else if (ready)
                        {
                            const auto& host = display->host;
                            const auto& trace = host.trace;
                            const auto split = host.target.anchor.has_value();
                            const auto anchor = split ? IndependentSplit::Identify(host.tab->FindOrdinaryPane(host.target.anchor->paneContentId)) : std::nullopt;
                            auto facts = fmt::format(L"first={:08X} visible={:08X} attempts={} binding={} content={} leaf={} split={} panes={} anchor={} keep={} starts={} grids={} views={} engines={} retired={}",
                                                     static_cast<unsigned>(trace.presented.load()),
                                                     static_cast<unsigned>(trace.afterPanel.load()),
                                                     trace.attempts.load(),
                                                     row.generation,
                                                     snapshot->contentId,
                                                     host.layoutId,
                                                     split,
                                                     host.tab->GetLeafPaneCount(),
                                                     anchor ? to_hstring(anchor->sessionId).c_str() : L"-",
                                                     host.tab->CanKeepRunning(),
                                                     trace.starts.load(),
                                                     trace.grids.load(),
                                                     trace.controls.load(),
                                                     trace.engines.load(),
                                                     trace.retired.load());
                            if (powerShell)
                            {
                                const auto& m = display->measured;
                                const auto cursor = host.original.Core().CursorPosition();
                                facts += fmt::format(L" grid={}x{} panel={}x{} cell={}x{} cursor={},{} signals={} settled={} paused={}",
                                                     host.view.ViewWidth(),
                                                     host.view.ViewHeight(),
                                                     m.width,
                                                     m.height,
                                                     m.cellWidth,
                                                     m.cellHeight,
                                                     cursor.X,
                                                     cursor.Y,
                                                     trace.resizes.load(),
                                                     display->frameFits(),
                                                     trace.resizePaused.load());
                                if (workspaceLab)
                                {
                                    facts += fmt::format(L" index={}", page->_GetTabIndex(*host.tab).value_or(UINT32_MAX));
                                }
                                facts += fmt::format(L" tab={} focused={} cookie={}", host.tab->StableId().c_str(), ColdBindFocus::focused(host.view), trace.binding);
                            }
                            Automation::SetHelpText(row.text, facts);
                        }
                        if (row.tabMenu)
                        {
                            const auto root = ready && display->host.installedLeaf() == display->host.tab->GetRootPane();
                            row.tabMenu.Visibility(root ? Visibility::Visible : Visibility::Collapsed);
                            row.tabMenu.IsEnabled(root && !busy);
                        }
                        row.sample.Visibility(local && !hidden ? Visibility::Visible : Visibility::Collapsed);
                        row.sample.IsEnabled(ready && !hidden && !busy && display->frameFits() && ColdBindFocus::focused(display->host.view));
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
                if (windows.empty())
                {
                    ++quietTicks;
                }
                reconcile();
                if (workspaceLab)
                {
                    beginWorkspace();
                }
                for (auto& window : windows)
                {
                    auto& queue = window.pending;
                    if (queue.empty() || (queue.front().destination && splitGate && !splitGate.wait(0)))
                    {
                        continue;
                    }
                    auto action = std::move(queue.front());
                    queue.erase(queue.begin());
                    if (!queue.empty())
                    {
                        wake();
                    }
                    handle(action);
                }
                refresh();
                if (powerShell)
                {
                    const auto restoring = std::ranges::any_of(windows, [](const Window& window) { return window.recovery != nullptr; });
                    const auto resizing = std::ranges::any_of(sessions, [](const auto& session) {
                        const auto& display = session.display;
                        return display && display->host.resize && !display->host.hidden() && display->host.view.IsLoaded();
                    });
                    const auto presenting = workspaceLab && std::ranges::any_of(sessions, [](const Session& s) {
                                                return s.display && s.display->phase == Manual::Phase::Presenting && s.display->host.view.IsLoaded() && !s.display->host.hidden();
                                            });
                    pace(restoring || resizing || presenting);
                }
                if (windows.empty() && sessions.empty())
                {
                    timer.Stop();
                    timer = nullptr;
                }
            }
            catch (...)
            {
                const auto hr = wil::ResultFromCaughtException();
                note = fmt::format(L"操作失败 {:08X}", static_cast<unsigned>(hr));
                // Per-view errors are handled at the owning record. A failed
                // list action must never withdraw another terminal's binding.
            }
        }
    };
}
