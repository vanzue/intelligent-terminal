// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// The windowless owner retains only LayoutPlan. The short-lived transaction
// below owns new destination objects, never the source page or its XAML tree.
namespace winrt::TerminalApp::implementation
{
    namespace WL = ::Microsoft::Terminal::WorkspaceLayout;

    // Releasing old pages must not come at the expense of the real sidebar
    // tooltip. Check its target and nonempty placement on the still-live row.
    inline bool ColdBindHost::Background::hasLivePlacement(TerminalPage& page) noexcept
    try
    {
        using namespace Windows::UI::Xaml;
        if (!page._isVerticalLayout || !page._isVerticalRailVisible)
        {
            return false;
        }
        const auto list = get_self<implementation::TabStrip>(page._tabStrip)->ItemsList();
        const auto container = list.ContainerFromIndex(0).try_as<Controls::ListViewItem>();
        const auto root = container ? container.ContentTemplateRoot().try_as<FrameworkElement>() : nullptr;
        const auto header = root ? root.FindName(L"TabHeaderGrid").try_as<FrameworkElement>() : nullptr;
        if (!header || !header.IsLoaded() || !header.XamlRoot())
        {
            return false;
        }
        const auto tip = Controls::ToolTipService::GetToolTip(header).try_as<Controls::ToolTip>();
        const auto rect = tip ? tip.PlacementRect() : nullptr;
        return rect && rect.Value().Width > 0 && rect.Value().Height > 0 && Controls::ToolTipService::GetPlacementTarget(header) == header.XamlRoot().Content();
    }
    catch (...)
    {
        return false;
    }

    inline void ColdBindHost::Background::sampleRetirement()
    {
        unsigned pages{}, tabs{}, panes{}, leaves{}, views{}, hosts{}, workspaces{};
        for (const auto& old : retired)
        {
            pages += !!old.page.get();
            tabs += !!old.tab.get();
            panes += !old.pane.expired();
            leaves += !!old.leaf.get();
            views += !!old.view.get();
            hosts += !old.host.expired();
            workspaces += !old.workspace.expired();
        }
        retiredStatus = fmt::format(L" headers={} tracked={} pages={} tabs={} panes={} leaves={} views={} hosts={} workspaces={}", placedHeaders, retired.size(), pages, tabs, panes, leaves, views, hosts, workspaces);
    }

    inline std::optional<ColdBindHost::Background::LayoutPlan> ColdBindHost::Background::captureLayout(TerminalPage& page) const noexcept
    try
    {
        if (!workspaceLab || sessions.size() < 2 || !Manual::canAttach(page) || page._tabs.Size() > sessions.size())
        {
            return std::nullopt;
        }
        LayoutPlan plan;
        for (const auto& window : windows)
        {
            if (const auto other = window.page.get(); other && !other->_windowCloseAccepted && !other->_windowPanesShutdown)
            {
                if (other.get() != &page || !window.workspace || window.recovery || !window.pending.empty())
                {
                    return std::nullopt; // Never join two windows or capture a provisional group.
                }
                plan.expanded = window.workspace->expanded;
            }
        }
        const auto selected = page._GetFocusedTabIndex();
        if (!selected || owner->IndependentSessions().size() != sessions.size())
        {
            return std::nullopt;
        }
        plan.selected = *selected;
        for (const auto& item : page._tabs)
        {
            const auto tab = page._GetTabImpl(item);
            IndependentSplit::Describe(tab, plan, [&](const std::shared_ptr<Pane>& pane) {
                const auto session = std::ranges::find_if(sessions, [&](const Session& candidate) {
                    return candidate.installedIn(page) && candidate.display->host.tab == tab && candidate.display->host.installedLeaf() == pane;
                });
                THROW_HR_IF(E_ABORT, session == sessions.end());
                const auto& view = *session->display;
                const auto& host = view.host;
                const auto& binding = host.binding;
                THROW_HR_IF(E_ABORT, view.phase != Manual::Phase::Active && view.phase != Manual::Phase::Deferred);
                THROW_HR_IF(E_ABORT, binding.generation != host.leaf->BindingGeneration() || host.connection != host.original.Core().Connection());
                THROW_IF_FAILED(view.validate(host.trace.binding));
                return WL::Member{ binding.sessionId, binding.contentId, binding.generation + 1 };
            });
        }
        if (plan.members.size() != sessions.size() || !plan.valid(limit))
        {
            return std::nullopt; // A deliberately detached record makes recovery ambiguous.
        }
        return plan;
    }
    catch (...)
    {
        // Unsupported or changing layout: preserve the live sessions. Never
        // veto a normal window close just because it cannot be reconstructed.
        return std::nullopt;
    }

    struct ColdBindHost::Background::Recovery
    {
        explicit Recovery(LayoutPlan value) :
            plan{ std::move(value) } {}

        LayoutPlan plan;
        static constexpr auto noRoom = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        const uint64_t deadline{ GetTickCount64() + 15000 };
        const std::shared_ptr<bool> armed{ std::make_shared<bool>(false) };
        std::vector<com_ptr<Tab>> tabs;
        std::vector<std::shared_ptr<Manual>> views;
        std::vector<ContentManager::LayoutClaim> claims;
        bool mounted{}, published{};

        WL::Readiness readiness(Background& lab) const
        {
            using State = WL::Readiness;
            using Drain = Microsoft::Terminal::TerminalConnection::DrainStatus;
            return plan.readiness(lab.owner->IndependentSessions().size(), [&](const WL::Member& member) {
                const auto session = lab.find(member.session);
                if (session == lab.sessions.end() || session->expires <= GetTickCount64() || session->receipt.contentId != member.content || session->display)
                {
                    return State::Unavailable;
                }
                const auto snapshot = lab.owner->TryGetSessionSnapshot(member.session);
                if (!snapshot || !snapshot->independent || snapshot->contentId != member.content)
                {
                    return State::Unavailable;
                }
                const auto& slot = *snapshot->independent;
                if (slot.presentation != ContentManager::Presentation::Unbound || slot.generation != member.generation || slot.finalizedAtMs || slot.transport != Drain::Pending || slot.drain != Drain::Pending)
                {
                    return State::Unavailable;
                }
                return slot.resizing ? State::Resizing : State::Ready;
            });
        }

        // Prove exact tab order, focused child, hidden reasons, fractions
        // and layout membership. An equal-sized but unrelated pane won't do.
        void verify(TerminalPage& page, const Window& window, const bool inert) const
        {
            constexpr auto retry = HRESULT_FROM_WIN32(ERROR_RETRY);
            const auto home = window.workspace->home.get();
            THROW_HR_IF(retry, !Manual::canAttach(page) || !home || page._GetTabIndex(*home) != 0u || page._tabs.Size() != tabs.size() + 1);
            THROW_HR_IF(retry, page._GetFocusedTabImpl() != (inert ? home : tabs.at(plan.selected)));
            LayoutPlan actual;
            actual.selected = plan.selected;
            actual.expanded = plan.expanded;
            for (size_t i = 0; i < tabs.size(); ++i)
            {
                const auto& tab = tabs[i];
                THROW_HR_IF(retry, page._GetTabIndex(*tab) != i + 1);
                IndependentSplit::Describe(tab, actual, [&](const std::shared_ptr<Pane>& pane) {
                    const auto index = actual.members.size();
                    const auto& host = views.at(index)->host;
                    THROW_HR_IF(retry, tab != host.tab || host.installedLeaf() != pane || host.leaf->Closed() || guid{ tab->StableId() } != host.target.tabId);
                    if (!pane->IsHidden() && (inert || i == plan.selected))
                    {
                        const auto& box = host.leaf->root;
                        THROW_HR_IF(noRoom, box.ActualWidth() + 0.5 < host.leaf->minimum.Width || box.ActualHeight() + 0.5 < host.leaf->minimum.Height);
                    }
                    return WL::Member{ host.receipt.launch.sessionId, host.receipt.contentId, claims.at(index).expectedGeneration };
                });
            }
            THROW_HR_IF(retry, actual != plan);
        }

        void stage(Background& lab, Window& window, TerminalPage& page)
        {
            THROW_HR_IF(E_ABORT, !window.workspace->atHome(page) || page._tabs.Size() != 1);
            if (plan.expanded)
            {
                // Reserve the actual drawer height before measuring any tab.
                // Enabling input and only then expanding the list would make
                // every first-frame receipt stale. These rows are inert, and
                // the binding change rebuilds them at final publication.
                lab.rebuild(window, lab.owner->IndependentSessions());
                for (auto& row : window.rows)
                {
                    for (const auto& button : { row.show, row.split, row.below, row.restore, row.detach, row.sample, row.review, row.remove, row.tabMenu, row.activate })
                    {
                        if (button)
                        {
                            button.Visibility(Visibility::Collapsed);
                        }
                    }
                    row.stop.IsEnabled(false);
                    row.text.Text(L"正在恢复会话…");
                }
                window.list.Visibility(Visibility::Visible);
            }
            tabs.reserve(plan.tabs.size());
            views.reserve(plan.members.size());
            claims.reserve(plan.members.size());
            for (const auto& saved : plan.tabs)
            {
                const guid tabId{ ::Microsoft::Console::Utils::CreateGuid() };
                const auto first = views.size();
                const auto root = IndependentSplit::BuildTree(saved, [&] {
                    const auto& leaf = plan.members.at(views.size());
                    const auto session = lab.find(leaf.session);
                    THROW_HR_IF(E_ABORT, session == lab.sessions.end());
                    const auto view = lab.prepareView(page, window, *session);
                    views.push_back(view);
                    view->staging = true;
                    view->prepareLeaf(page, hstring{ ShellView::Title(session->number, true) }, lab.detachAction(window, view), tabId, true);
                    view->claimLeaf(leaf.session == saved.active);
                    const auto& host = view->host;
                    claims.push_back({ host.claim, host.target, leaf.generation });
                    return std::pair{ host.pane, leaf.hidden };
                });
                const auto tab = make_self<Tab>(root, to_hstring(tabId));
                tabs.push_back(tab);
                for (auto i = first; i < views.size(); ++i)
                {
                    views[i]->host.tab = tab;
                }
                // Same zero-opacity staging path as an ordinary background tab.
                page._InitializeTab(tab, page._tabs.Size(), true);
            }
            page._tabContent.UpdateLayout();
            verify(page, window, true);
            THROW_IF_FAILED(lab.owner->CommitIndependentLayout(claims));
            published = true;
            for (size_t i = 0; i < views.size(); ++i)
            {
                views[i]->host.binding = claims[i].binding;
            }
            const auto index = page._GetTabIndex(*tabs.at(plan.selected));
            THROW_HR_IF(E_ABORT, !index || !page._SelectTab(*index));
            for (size_t i = 0; i < views.size(); ++i)
            {
                const auto& view = views[i];
                const auto session = lab.find(plan.members[i].session);
                THROW_HR_IF(E_ABORT, session == lab.sessions.end() || session->display);
                session->display = view;
                view->mount(lab.viewId(*session), true, armed);
                lab.wireView(window, *session);
                // Isolated fault after the first actual mount, never a flag
                // or a command in a manual window.
                THROW_HR_IF(E_ABORT, i == 0 && lab.failRestore && lab.failRestore.wait(0));
            }
            mounted = true;
            page._tabContent.UpdateLayout();
        }

        bool advance(Background& lab, Window& window, TerminalPage& page)
        {
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
            THROW_HR_IF(E_ABORT, page._windowCloseAccepted || page._windowPanesShutdown);
            if (!mounted)
            {
                if ((lab.restoreGate && !lab.restoreGate.wait(0)) || !Manual::canAttach(page) || page._tabContent.ActualWidth() <= 0 || page._tabContent.ActualHeight() <= 0)
                {
                    return false;
                }
                const auto state = readiness(lab);
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_RETRY), state == WL::Readiness::Unavailable);
                if (state == WL::Readiness::Resizing)
                {
                    return false;
                }
                stage(lab, window, page);
            }
            verify(page, window, false);
            const auto now = GetTickCount64();
            bool ready = true;
            size_t visible{};
            for (const auto& view : views)
            {
                const auto& host = view->host;
                const auto session = lab.find(host.binding.sessionId);
                THROW_HR_IF(E_ABORT, session == lab.sessions.end() || session->display != view || now >= session->expires);
                THROW_IF_FAILED(view->validate(host.trace.binding));
                THROW_HR_IF(E_UNEXPECTED, host.view.IsHitTestVisible() || host.view.IsTabStop());
                if (host.tab != tabs[plan.selected] || host.hidden())
                {
                    continue; // No frame claim or input for invisible leaves.
                }
                ++visible;
                view->updatePresentation(page, now);
                ready &= view->stagedFrame;
            }
            if (!ready)
            {
                return false;
            }
            THROW_HR_IF(E_UNEXPECTED, !visible);
            verify(page, window, false);
            if (lab.inputGate && !lab.inputGate.wait(0))
            {
                Automation::SetHelpText(window.heading, fmt::format(L"staged={} visible={} interactive=0", views.size(), visible));
                return false;
            }
            // A later sibling's layout can invalidate an earlier receipt.
            // Recheck the whole set once more before enabling the first one.
            for (const auto& view : views)
            {
                if (view->stagedFrame && (!view->host.view.IsLoaded() || !view->frameFits() || view->host.trace.afterPanel != S_OK))
                {
                    return false;
                }
            }
            for (const auto& view : views)
            {
                if (view->stagedFrame)
                {
                    view->enableInput();
                }
                else
                {
                    view->phase = Manual::Phase::Deferred;
                }
            }
            for (const auto& view : views)
            {
                view->staging = false;
                if (view->stagedFrame)
                {
                    view->focusIfNeeded(page);
                }
            }
            window.workspace->expanded = plan.expanded;
            *armed = true;
            return true;
        }

        void rollback(Background& lab, TerminalPage* page, bool closing) noexcept
        {
            // Use closingWindow removal to disarm the controls without doing
            // sibling promotion. Remove only this transaction's tabs below.
            for (const auto& view : views)
            {
                auto& host = view->host;
                const auto session = lab.find(host.receipt.launch.sessionId);
                if (session != lab.sessions.end() && session->display == view)
                {
                    session->prepared = view->prepared;
                    session->display.reset();
                }
                LOG_IF_FAILED(lab.owner->AbortIndependent(host.claim));
                if (page && !page->_windowPanesShutdown)
                {
                    try
                    {
                        view->detach(*page, true);
                    }
                    CATCH_LOG()
                }
                LOG_IF_FAILED(lab.owner->DetachIndependent(host.binding));
            }
            if (page && !closing && !page->_windowPanesShutdown)
            {
                for (auto it = tabs.rbegin(); it != tabs.rend(); ++it)
                {
                    try
                    {
                        if (page->_GetTabIndex(**it))
                        {
                            page->_RemoveTab(**it, true);
                        }
                    }
                    CATCH_LOG()
                }
            }
        }
    };

    inline void ColdBindHost::Background::offerLayout(Window& window, LayoutPlan plan)
    {
        if (plan.valid(limit))
        {
            window.workspace->expanded = false;
            window.workspace->drawer.Visibility(plan.expanded ? Visibility::Visible : Visibility::Collapsed);
            window.list.Visibility(Visibility::Collapsed);
            window.recovery = std::make_shared<Recovery>(std::move(plan));
            pace(true);
        }
    }

    inline bool ColdBindHost::Background::cancelLayout(TerminalPage& page)
    {
        for (auto& window : windows)
        {
            if (window.recovery && window.page.get().get() == &page)
            {
                window.recovery->rollback(*this, &page, true);
                window.recovery.reset();
                return true;
            }
        }
        return false;
    }

    inline void ColdBindHost::Background::progressLayouts()
    {
        for (auto& window : windows)
        {
            if (!window.recovery)
            {
                continue;
            }
            const auto page = window.page.get();
            try
            {
                THROW_HR_IF_NULL(RO_E_CLOSED, page.get());
                if (!window.recovery->advance(*this, window, *page))
                {
                    continue;
                }
            }
            catch (...)
            {
                const auto hr = wil::ResultFromCaughtException();
                window.recovery->rollback(*this, page.get(), false);
                window.workspace->expanded = true;
                if (hr == Recovery::noRoom && !window.recovery->published)
                {
                    // Aborted claims do not advance the unbound generation.
                    // Never replay a group after publication, or on a timer.
                    window.retryLayout = std::move(window.recovery->plan);
                    window.workspace->feedback = L"布局空间不足，放大窗口后可重试";
                }
                else
                {
                    window.workspace->feedback = L"布局未恢复，请选择要打开的会话";
                }
                if (smoke)
                {
                    window.workspace->feedback += fmt::format(L" · {:08X}", static_cast<unsigned>(hr));
                }
            }
            window.recovery.reset();
        }
    }
}
