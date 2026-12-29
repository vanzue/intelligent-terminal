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
        };

        struct Row
        {
            guid id;
            uint64_t generation{};
            TextBlock text;
            Button show{ nullptr }, split{ nullptr }, restore{ nullptr }, detach{ nullptr }, stop{ nullptr }, sample{ nullptr };
            Button review{ nullptr }, remove{ nullptr }, tabMenu{ nullptr };
        };

        struct Window
        {
            weak_ref<TerminalPage> page;
            std::shared_ptr<ContentManager::IndependentWindow> witness;
            TextBlock heading;
            Button start{ nullptr };
            Panel list;
            std::vector<Row> rows;
            guid reviewing{};
            Windows::UI::Xaml::Controls::ScrollViewer output{ nullptr };
            TextBlock finalText{ nullptr };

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
            Show,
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
            std::optional<IndependentSplit> destination{};
        };

        com_ptr<ContentManager> owner;
        Windows::System::DispatcherQueueTimer timer{ nullptr };
        std::vector<Window> windows;
        std::vector<Session> sessions;
        std::shared_ptr<Manual> display;
        std::optional<Request> pending;
        wil::unique_event splitGate;
        guid confirming{};
        uint64_t confirmUntil{};
        unsigned nextNumber{};
        bool smoke{}, powerShell{}, updating{}, fitting{};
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
                if (self->powerShell && self->smoke != std::filesystem::is_regular_file(dir / L".cold-bind-powershell-smoke"))
                {
                    return true; // Do not turn a manual layout into an input test.
                }
                auto& trace = ColdBindObservations;
                trace.manual = true;
                trace.measurePanel = self->powerShell;
                if (self->powerShell && self->smoke)
                {
                    // Normally open. Only the isolated driver can hold the B5
                    // handoff across a live resize and window close.
                    trace.resumeResize.create(wil::EventOptions::ManualReset, fmt::format(L"Local\\WT.U3.{}.resize", GetCurrentProcessId()).c_str());
                    trace.resumeResize.SetEvent();
                    self->splitGate.create(wil::EventOptions::ManualReset, fmt::format(L"Local\\WT.U4.{}.split", GetCurrentProcessId()).c_str());
                    self->splitGate.SetEvent();
                }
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

        static bool newTabButton(TerminalPage& page, const bool split)
        {
            const auto self = current.lock();
            if (!self || !self->powerShell || self->owner.get() != get_self<ContentManager>(page._manager))
            {
                return false;
            }
            // A rejected native request must not fall through to another
            // guide tab, replace a view or accidentally start a second client.
            self->enqueue({ page.get_weak(), {}, 0, split ? Action::StartSplit : Action::StartTab });
            return true;
        }

        void enqueue(Request request)
        {
            const auto page = request.page.get();
            if (!page || page->_windowPanesShutdown || pending || updating || (display && display->composing()))
            {
                return;
            }
            if (display && (request.action == Action::StartTab || request.action == Action::StartSplit))
            {
                note = L"请先把已打开的会话回到后台";
                return;
            }
            if (request.action == Action::Split || request.action == Action::StartSplit)
            {
                request.destination = IndependentSplit::Capture(*page, powerShell);
                if (!request.destination)
                {
                    note = L"请选择可分屏的普通终端窗格";
                    return;
                }
            }
            pending = std::move(request);
        }

        Button action(const Window& window, const wchar_t* label, const hstring& automationId, Action kind, guid id = {})
        {
            auto button = IndependentPreview::Action(label, automationId);
            button.AllowFocusOnInteraction(false);
            button.IsTabStop(false);
            const Request request{ window.page, id, owner->IndependentViewGeneration(id), kind };
            button.Click([weak = weak_from_this(), request](auto&&, auto&&) {
                if (const auto self = weak.lock())
                {
                    self->enqueue(request);
                }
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
            window.start = action(window, powerShell ? L"新建 PowerShell" : L"新建后台终端", L"B9Start", Action::Start);
            window.start.IsEnabled(false);
            panel.Children().Append(IndependentPreview::Line(window.heading, window.start));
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
                const auto append = [&](const wchar_t* label, const wchar_t* prefix, Action kind) {
                    auto button = action(window, label, prefix + suffix, kind, id);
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
                row.split = append(L"分屏打开", L"B9Split-", Action::Split);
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
            auto receipt = powerShell ? ShellView::Start(*owner, page._settings) : Manual::startPad(page, *owner, true);
            THROW_IF_FAILED(receipt.launch.result);
            const auto id = receipt.launch.sessionId;
            auto rollback = wil::scope_exit([&]() noexcept { owner->CloseIndependent(id); });
            const auto snapshot = owner->TryGetSessionSnapshot(id);
            THROW_HR_IF(E_UNEXPECTED, !snapshot || !snapshot->independent || snapshot->contentId != receipt.contentId || snapshot->process.root.pid != receipt.launch.rootPid);
            wil::unique_handle process;
            if (!powerShell)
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
            if (timer && std::exchange(fitting, fast) != fast)
            {
                timer.Interval(std::chrono::milliseconds{ fast ? 32 : 200 });
            }
        }

        void show(TerminalPage& page, Window& window, Session& session, const std::optional<IndependentSplit>& destination)
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, display || !Manual::canAttach(page));
            if (!window.witness)
            {
                window.witness = owner->CreateIndependentWindow(page._WindowProperties.WindowId());
            }
            auto view = std::make_shared<Manual>();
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
            display = view; // Validation during layout must see this exact view.
            try
            {
                const auto title = powerShell ? fmt::format(L"U4 · PowerShell {}", session.number) : fmt::format(L"B9 · 练习 {}", session.number);
                std::function<void()> detach;
                if (powerShell)
                {
                    detach = [weak = weak_from_this(), target = std::weak_ptr{ view }, origin = window.page] {
                        const auto self = weak.lock();
                        const auto visible = target.lock();
                        if (self && visible && self->display == visible && visible->phase == Manual::Phase::Active)
                        {
                            const auto& binding = visible->host.binding;
                            self->enqueue({ origin, binding.sessionId, binding.generation, Action::Detach });
                        }
                    };
                }
                view->attach(page, hstring{ title }, powerShell ? L"U2Shell" : L"B9Pad", destination, std::move(detach));
                session.prepared = true;
                if (powerShell)
                {
                    host.view.SizeChanged([weak = weak_from_this(), cookie = host.trace.binding](auto&&, auto&&) {
                        if (const auto self = weak.lock(); self && self->display && self->display->host.trace.binding == cookie)
                        {
                            self->pace(true);
                        }
                    });
                    pace(true);
                }
            }
            catch (...)
            {
                const auto hr = wil::ResultFromCaughtException();
                session.prepared = view->prepared;
                display.reset();
                if (destination && hr == E_BOUNDS && host.leaf)
                {
                    note = L"分屏空间不足，请放大窗口或点「打开」";
                    if (smoke)
                    {
                        note += fmt::format(L" · 分屏失败 host={:.1f}×{:.1f} installed={} leaf={:.1f}×{:.1f} need={:.1f}×{:.1f}",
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

        bool unmount(TerminalPage& page, bool closingWindow)
        {
            const auto view = display;
            if (!view || view->windows[0].page.get().get() != &page)
            {
                return false;
            }
            const auto snapshot = owner->TryGetSessionSnapshot(view->host.binding.sessionId);
            const auto sealed = powerShell && snapshot && snapshot->independent && snapshot->independent->finalizedAtMs;
            const auto hr = sealed ? S_OK : view->host.trace.textInput(view->host.view, ColdBindTrace::TextAction::PrepareDetach);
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
            if (request.action == Action::Start || request.action == Action::StartTab || request.action == Action::StartSplit)
            {
                const auto foreground = request.action != Action::Start;
                if (foreground && (!powerShell || display || !Manual::canAttach(*page)))
                {
                    note = display ? L"请先把已打开的会话回到后台" : L"窗口未就绪，请重试";
                    return;
                }
                if (request.action == Action::StartSplit && (!request.destination || !request.destination->Matches(*page)))
                {
                    note = L"目标窗格已改变，请重试";
                    return;
                }
                if (!owner->PreviewReachable() || owner->IndependentCharges().records >= limit)
                {
                    note = L"当前无法新建，请检查会话数量和重开入口";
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
                else if (!display && request.action == Action::Review)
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
            const bool mounted = display && display->host.receipt.launch.sessionId == id;
            if ((request.action == Action::Show || request.action == Action::Split) && !display && !snapshot->independent->resizing)
            {
                if (request.action == Action::Split && (!request.destination || !request.destination->Matches(*page)))
                {
                    note = L"目标窗格已改变，请重试";
                    return;
                }
                show(*page, *window, *session, request.destination);
            }
            else if (request.action == Action::Restore && mounted && display->windows[0].page.get() == page)
            {
                const auto& host = display->host;
                if (host.hidden() && SUCCEEDED(display->validate(host.trace.binding)) && host.tab->ApplyPaneVisibility(Tab::PaneAction::Restore, host.layoutId))
                {
                    display->hiddenSinceFrame = true;
                    display->updatePresentation(*page, GetTickCount64());
                }
            }
            else if (request.action == Action::Detach && mounted)
            {
                unmount(*page, false);
            }
            else if (request.action == Action::TabMenu && smoke && powerShell && mounted && display->windows[0].page.get() == page && display->phase == Manual::Phase::Active)
            {
                // Let UIA exercise the real tab menu without desktop clicks.
                const auto& host = display->host;
                THROW_IF_FAILED(display->validate(host.trace.binding));
                if (host.tab->GetRootPane() == host.installedLeaf())
                {
                    host.tab->TabViewItem().ContextFlyout().ShowAt(host.view);
                }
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
            else if (request.action == Action::Sample && smoke && mounted && display->phase == Manual::Phase::Active && !display->host.hidden() && display->windows[0].page.get() == page)
            {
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
                const auto status = owner->TryGetSessionSnapshot(id);
                if (!page || !host.tab || !page->_GetTabIndex(*host.tab) || !status || !status->independent)
                {
                    // Explicit tab close, confirmed Quit or recovery-panel Close.
                    // A normal B9 window close has already unmounted its leaf.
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
            std::erase_if(sessions, [&](const auto& session) {
                const auto id = session.receipt.launch.sessionId;
                // Only the fixed editor is known to have exactly one client.
                // A shell's root may exit before its last ConPTY client.
                if (now < session.expires && (powerShell || WaitForSingleObject(session.process.get(), 0) == WAIT_TIMEOUT) && owner->TryLookupIndependent(id))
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
                if (window.reviewing != guid{} && (display || std::ranges::find(ids, window.reviewing) == ids.end()))
                {
                    window.closeReview();
                }
                window.start.IsEnabled(reachable && !busy && owner->IndependentCharges().records < limit);
                const auto canOpen = !display && Manual::canAttach(*page);
                const auto target = canOpen && !ids.empty() ? IndependentSplit::Capture(*page, powerShell) : std::nullopt;
                const auto canSplit = target.has_value();
                if (powerShell && smoke)
                {
                    Automation::SetHelpText(window.heading, fmt::format(L"target={} queued={}", target ? to_hstring(target->anchor.sessionId).c_str() : L"-", pending && pending->destination.has_value()));
                }
                auto hint = display ? L"关窗口会先解绑 · 关闭窗格或标签会终止" : L"关闭窗口后仍运行 · 重开同一程序可找回";
                if (busy)
                {
                    hint = L"请先确认或取消候选词";
                }
                else if (display && ids.size() > 1)
                {
                    hint = L"一次显示一个会话 · 切换前请先点「回到后台」";
                }
                else if (canOpen && !canSplit && !ids.empty())
                {
                    hint = powerShell ? L"可点「打开」新建标签 · 分屏需选中普通窗格，先恢复隐藏窗格并关闭保持运行" : L"可点「打开」新建标签 · 分屏需要单窗格且未开启保持运行的终端标签";
                }
                const auto name = powerShell ? L"U4  ·  PowerShell 7" : L"B9  ·  后台终端";
                const auto heading = fmt::format(L"{} {}/{}    {}    {}", name, ids.size(), limit, reachable ? hint : L"当前无法重新打开，已暂停新建", note);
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
                    const auto local = mounted && display && display->host.receipt.launch.sessionId == row.id && display->windows[0].page.get() == page;
                    const auto ready = local && display->phase == Manual::Phase::Active;
                    const auto hidden = local && display->host.hidden();
                    auto state = mounted ? L"另一窗口已打开" : L"后台运行";
                    if (local)
                    {
                        state = ready ? L"已连接" : L"正在打开";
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
                            }
                        }
                        row.review.Visibility(finished && complete ? Visibility::Visible : Visibility::Collapsed);
                        row.review.IsEnabled(!display);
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
                    row.split.Visibility(mounted || finished ? Visibility::Collapsed : Visibility::Visible);
                    row.split.IsEnabled(canSplit && !snapshot->independent->resizing);
                    row.restore.Visibility(hidden ? Visibility::Visible : Visibility::Collapsed);
                    row.restore.IsEnabled(hidden && !busy);
                    row.detach.Visibility(local ? Visibility::Visible : Visibility::Collapsed);
                    row.detach.IsEnabled(ready && !busy);
                    row.stop.Visibility(finished ? Visibility::Collapsed : Visibility::Visible);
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
                reconcile();
                // The smoke gate pauses between capture and delivery, without
                // blocking the dispatcher or affecting the manual layout.
                if (pending && (!pending->destination || !splitGate || splitGate.wait(0)))
                {
                    const auto action = std::exchange(pending, std::nullopt);
                    handle(*action);
                }
                refresh();
                if (powerShell)
                {
                    pace(display && display->host.resize && !display->host.hidden() && display->host.view.IsLoaded());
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
