// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Local GUI adapter for the isolated workspace. Only the instrumented page
// has these hooks. In particular _OpenNewTab, _MakePane, protocol requests,
// content transfers and command-line replay do not call into this adapter.
namespace winrt::TerminalApp::implementation
{
    inline bool ColdBindHost::Background::newTabButton(TerminalPage& page, const Microsoft::Terminal::Settings::Model::NewTerminalArgs& args, const guid menuProfile, const bool split)
    {
        const auto self = current.lock();
        if (!self || !self->powerShell || self->owner.get() != get_self<ContentManager>(page._manager))
        {
            return false;
        }
        if (menuProfile != guid{} && (!self->workspaceLab || menuProfile != Workspace::profileId))
        {
            return false;
        }
        if (!self->workspaceLab)
        {
            self->enqueue({ page.get_weak(), {}, 0, split ? Action::StartSplit : Action::StartTab });
            return true;
        }
        using namespace Microsoft::Terminal::Settings::Model;
        const auto operation = split ? ActionAndArgs{ ShortcutAction::SplitPane, SplitPaneArgs{ SplitType::Manual, SplitDirection::Automatic, 0.5f, args } } :
                                       ActionAndArgs{ ShortcutAction::NewTab, NewTabArgs{ args } };
        page._actionDispatch->DoAction(page._newTabButton, operation);
        return true; // Not even a rejected request may fall through to a guide.
    }

    bool TerminalPage::_TryWorkspaceAction(const IInspectable& sender, const Microsoft::Terminal::Settings::Model::ShortcutAction action, const Microsoft::Terminal::Settings::Model::ActionEventArgs& args) noexcept
    try
    {
        using namespace Microsoft::Terminal::Settings::Model;
        using Background = ColdBindHost::Background;
        using Workspace = ColdBindHost::Workspace;
        const auto lab = Background::current.lock();
        if (!lab || !lab->workspaceLab || !sender || !args || lab->owner.get() != get_self<ContentManager>(_manager))
        {
            return false;
        }
        const auto window = std::ranges::find_if(lab->windows, [&](const auto& candidate) { return candidate.page.get().get() == this; });
        if (window == lab->windows.end() || !window->workspace)
        {
            return false;
        }
        const auto& workspace = window->workspace;
        const auto tab = _GetFocusedTabImpl();
        const auto sourceTab = sender.try_as<winrt::TerminalApp::Tab>();
        const auto control = sender.try_as<ColdBindHost::Control>();
        const auto toolbar = sender == workspace->right || sender == workspace->down;
        const auto tabRow = sender == _newTabButton;
        if (sourceTab)
        {
            if (!_GetTabImpl(sourceTab)->HasIndependentPane())
            {
                return false;
            }
            if (!tab || sourceTab != *tab)
            {
                args.Handled(true); // Never split a different tab.
                return true;
            }
        }
        else if (control)
        {
            const auto active = std::ranges::any_of(lab->sessions, [&](const Background::Session& s) {
                if (!s.installedIn(*this) || s.display->phase != ColdBindHost::Manual::Phase::Active)
                {
                    return false;
                }
                const auto& host = s.display->host;
                return tab && host.view == control && host.tab == tab && host.installedLeaf() == tab->GetActivePane() &&
                       SUCCEEDED(s.display->validate(host.trace.binding)) && ColdBindFocus::focused(control);
            });
            if (!active)
            {
                args.Handled(true);
                return true;
            }
        }
        else if (!toolbar && !tabRow && sender != CommandPaletteElement() && !sender.try_as<Workspace::Chord>())
        {
            return false;
        }

        const auto split = action == ShortcutAction::SplitPane;
        const auto payload = args.ActionArgs();
        INewContentArgs content{ nullptr };
        WorkspaceSplit placement;
        bool supported = true;
        if (split)
        {
            const auto pane = payload.try_as<SplitPaneArgs>();
            supported = pane && (pane.SplitMode() == SplitType::Profile || pane.SplitMode() == SplitType::Manual);
            if (supported)
            {
                content = pane.ContentArgs();
                placement = { pane.SplitDirection(), pane.SplitSize() };
                supported = placement.valid();
            }
        }
        else if (payload)
        {
            const auto create = payload.try_as<NewTabArgs>();
            supported = create != nullptr;
            if (create)
            {
                content = create.ContentArgs();
            }
        }
        if (!supported || !WorkspaceActions::matches(_settings, Workspace::profileId, content))
        {
            // Unrelated local commands retain their original meaning. A
            // borrowed control never grants a general-purpose launch path.
            if (!control && !toolbar && !tabRow && !sourceTab)
            {
                return false;
            }
            args.Handled(true);
            workspace->feedback = L"此工作区只支持当前 PowerShell 配置";
            return true;
        }
        args.Handled(true);
        if (_startupState == StartupState::Initialized && !_startupActionReplayDepth && !_receivingContentTransfer)
        {
            lab->enqueue({ get_weak(), {}, 0, split ? Background::Action::StartSplit : Background::Action::StartTab, placement });
        }
        return true;
    }
    catch (...)
    {
        LOG_CAUGHT_EXCEPTION();
        return true; // Never retry through a second launch implementation.
    }

    inline bool ColdBindHost::Background::canSplit(const std::shared_ptr<Manual>& view) const noexcept
    try
    {
        if (!view || view->staging || view->phase != Manual::Phase::Active || FAILED(view->validate(view->host.trace.binding)))
        {
            return false;
        }
        const auto page = view->windows[0].live();
        if (!page || !Manual::canAttach(*page) || page->_GetFocusedTabImpl() != view->host.tab ||
            view->host.tab->GetActivePane() != view->host.installedLeaf() || composing(page.get()) ||
            owner->IndependentCharges().records >= limit || !owner->PreviewReachable())
        {
            return false;
        }
        const auto destination = IndependentSplit::Capture(*page, true, { Workspace::Direction::Automatic });
        return destination && IndependentSplit::FitsPair(*page, destination->placement);
    }
    catch (...)
    {
        return false;
    }

    inline void ColdBindHost::Background::connectWorkspaceButton(TerminalPage& page)
    {
        const auto lab = current.lock();
        if (!lab || !lab->workspaceLab)
        {
            return;
        }
        const auto window = std::ranges::find_if(lab->windows, [&](const Window& w) { return w.page.get().get() == &page; });
        if (window == lab->windows.end() || !window->workspace)
        {
            return;
        }
        using namespace Windows::UI::Xaml;
        // Like the native + buttons, keep three distinct peers permanently
        // parented. Moving a live button from the horizontal tab row to the
        // expanded rail can make the old peer hide the client UIA subtree.
        const auto& workspace = window->workspace;
        const auto chrome = get_self<TabRowControl>(page._tabRow);
        const auto button = workspace->toggle = Button{};
        const auto vertical = workspace->vertical = Button{};
        for (const auto& entry : { button, vertical })
        {
            entry.Padding({ 5, 0, 5, 0 });
            entry.Margin({ 2, 3, 2, 3 });
            entry.FontSize(12);
            entry.Height(26);
            entry.MinHeight(0);
            entry.MinWidth(0);
            entry.Background(page._workspaceDropdown.Background());
            entry.BorderThickness({});
        }
        Automation::SetAutomationId(button, L"U6Sessions");
        Automation::SetAutomationId(vertical, L"U8VerticalSessions");
        chrome->HorizontalChromeHeader().Children().Append(button);
        chrome->_verticalLeadingChrome.Children().Append(vertical);

        const auto strip = get_self<implementation::TabStrip>(page._tabStrip);
        const auto toolbar = strip->CompactNewTabToolbar();
        const auto menu = strip->CompactNewTabMenuButton();
        const auto rail = workspace->compact = Button{};
        rail.Template(menu.Template());
        rail.Width(menu.Width());
        rail.Height(menu.Height());
        rail.Background(menu.Background());
        workspace->compactText.FontSize(10);
        workspace->compactText.TextAlignment(TextAlignment::Center);
        rail.Content(workspace->compactText);
        Automation::SetAutomationId(rail, L"U8RailSessions");
        Controls::Grid::SetRow(rail, toolbar.RowDefinitions().Size());
        const Controls::RowDefinition row;
        row.Height(GridLengthHelper::Auto());
        toolbar.RowDefinitions().Append(row);
        toolbar.ClearValue(FrameworkElement::HeightProperty());
        toolbar.Children().Append(rail);
        if (lab->smoke)
        {
            Automation::SetAutomationId(chrome->VerticalRailToggleButton(), L"U8RailToggle");
        }
        for (const auto& entry : { button, vertical, rail })
        {
            entry.Visibility(Visibility::Collapsed);
            entry.AllowFocusOnInteraction(false);
            entry.IsTabStop(false);
            Controls::ToolTipService::SetToolTip(entry, box_value(L"会话中心 · 本机 PowerShell 7 · 每个会话限时 15 分钟\n关闭窗口保留会话，关闭窗格或标签结束会话"));
            entry.Click([weak = lab->weak_from_this(), origin = window->page](auto&&, auto&&) {
                if (const auto self = weak.lock())
                {
                    self->enqueue({ origin, {}, 0, Action::ToggleList });
                }
            });
        }
    }

    inline void ColdBindHost::Background::observeMenu(TerminalPage& page, const Windows::UI::Xaml::Controls::MenuFlyout& menu)
    {
        const auto lab = current.lock();
        if (!lab || !lab->workspaceLab)
        {
            return;
        }
        const auto window = std::ranges::find_if(lab->windows, [&](const auto& w) { return w.page.get().get() == &page; });
        if (window == lab->windows.end() || !window->workspace)
        {
            return;
        }
        // A settings reload creates a different flyout. A late Closed from
        // the previous menu must not release the new menu's focus guard.
        const auto& workspace = window->workspace;
        workspace->menuOpening = false;
        const auto revision = ++workspace->menuRevision;
        const auto weak = std::weak_ptr{ workspace };
        menu.Opening([weak, revision](auto&&, auto&&) {
            if (const auto w = weak.lock(); w && w->menuRevision == revision)
            {
                w->menuOpening = true;
            }
        });
        menu.Opened([weak, revision](auto&&, auto&&) {
            if (const auto w = weak.lock(); w && w->menuRevision == revision)
            {
                w->menuOpening = false; // IsOpen now covers the remaining interval.
                ++w->openings;
            }
        });
        menu.Closed([weak, revision](auto&&, auto&&) {
            if (const auto w = weak.lock(); w && w->menuRevision == revision)
            {
                w->menuOpening = false;
                ++w->closures;
            }
        });
    }

    inline void ColdBindHost::Background::appendWorkspaceMenu(TerminalPage& page, const Windows::UI::Xaml::Controls::MenuFlyout& flyout)
    {
        if (const auto lab = current.lock(); lab && lab->workspaceLab)
        {
            // The tab-row button can itself be hidden in compact layouts.
            const Windows::UI::Xaml::Controls::MenuFlyoutItem item;
            item.Text(L"展开或收起会话列表");
            Automation::SetAutomationId(item, L"U8MenuSessions");
            item.Click([weak = lab->weak_from_this(), origin = page.get_weak()](auto&&, auto&&) {
                if (const auto self = weak.lock())
                {
                    self->enqueue({ origin, {}, 0, Action::ToggleList });
                }
            });
            flyout.Items().Append(item);
        }
    }

    inline void ColdBindHost::Background::addWorkspaceProbes(Window& window, const Panel& buttons)
    {
        const auto layout = IndependentPreview::Action(L"↔", L"U8Layout");
        layout.AllowFocusOnInteraction(false);
        layout.IsTabStop(false);
        layout.MinWidth(0);
        layout.Padding({ 6, 3, 6, 3 });
        layout.Click([origin = window.page](auto&&, auto&&) {
            if (const auto page = origin.get(); page && Manual::canAttach(*page))
            {
                using Layout = Microsoft::Terminal::Settings::Model::TabLayout;
                // Use the same transition as the tab menu. Changing only
                // the visuals gets undone by the next sidebar settings save.
                page->_RequestTabLayoutChange(page->_isVerticalLayout ? Layout::Horizontal : Layout::Vertical);
            }
        });
        buttons.Children().Append(layout);
        // Invoke the exact bindings on a focused test control. No synthetic
        // desktop keystrokes. The burst deliberately fits one dispatcher turn.
        struct Probe
        {
            const wchar_t* label;
            const wchar_t* id;
            int vkey;
            bool ctrl;
            int count{ 1 };
        };
        static constexpr Probe probes[]{
            { L"T", L"U6KeyTab", 'T', true },
            { L"−", L"U6KeyDown", VK_OEM_MINUS, false },
            { L"→", L"U7Resize", VK_RIGHT, false },
            { L"W", L"U8KeyClose", 'W', true },
            { L"∨", L"U8KeyMenu", VK_SPACE, true },
            { L"TT", L"U8KeyBurst", 'T', true, 2 },
        };
        for (const auto probe : probes)
        {
            const auto key = IndependentPreview::Action(probe.label, probe.id);
            key.AllowFocusOnInteraction(false);
            key.IsTabStop(false);
            key.MinWidth(0);
            key.Padding({ 6, 3, 6, 3 });
            key.Click([weak = weak_from_this(), probe, origin = window.page](const auto& sender, auto&&) {
                const auto self = weak.lock();
                const auto page = origin.get();
                if (!self || !page)
                {
                    return;
                }
                const auto target = sender.template as<Button>();
                Automation::SetItemStatus(target, L"no focused sender");
                for (const auto& session : self->sessions)
                {
                    if (session.installedIn(*page) && ColdBindFocus::focused(session.display->host.view))
                    {
                        if (const auto keys = session.keys.get())
                        {
                            for (int i = 0; i < probe.count; ++i)
                            {
                                const auto handled = keys->TryKeyChord(Workspace::Chord{ probe.ctrl, !probe.ctrl, true, false, probe.vkey, 0 });
                                Automation::SetItemStatus(target, handled ? L"handled" : L"unhandled");
                            }
                        }
                        return;
                    }
                }
            });
            buttons.Children().Append(key);
        }
    }
}
