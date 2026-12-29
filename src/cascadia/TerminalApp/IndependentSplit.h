// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ContentManager.h"
#include "IndependentPaneContent.h"
#include "TerminalPage.h"

namespace winrt::TerminalApp::implementation
{
    // GUI side of a retained split. Capture at selection time, not on a later
    // dispatcher tick. No TerminalPage, Pane, control or connection is retained
    // by the request. The runtime only sees the value part of the anchor.
    struct IndependentSplit
    {
        using Anchor = ContentManager::SplitAnchor;
        using Target = ContentManager::IndependentTarget;
        using Connection = Microsoft::Terminal::TerminalConnection::ITerminalConnection;

        guid tabId;
        Anchor anchor;
        weak_ref<Connection> original;

        static std::optional<Anchor> Identify(const std::shared_ptr<Pane>& pane)
        {
            if (!pane || !pane->ContentId() || pane->IsHidden() || pane->IsAgentPane())
            {
                return std::nullopt;
            }
            const auto control = pane->GetTerminalControl();
            if (!control || control.TransferState() != Microsoft::Terminal::Control::ContentTransferState::Owned ||
                control.ConnectionState() != Microsoft::Terminal::TerminalConnection::ConnectionState::Connected)
            {
                return std::nullopt;
            }
            return Anchor{ *pane->ContentId(), control.ContentId(), control.Connection().SessionId() };
        }

        static std::optional<IndependentSplit> Capture(TerminalPage& page)
        {
            const auto tab = page._GetFocusedTabImpl();
            if (!tab || page._windowPanesShutdown || page._windowCloseAccepted || page._receivingContentTransfer ||
                tab->KeepRunning() || tab->IsZoomed() || tab->GetLeafPaneCount() != 1 || tab->GetActivePane() != tab->GetRootPane())
            {
                return std::nullopt;
            }
            const auto source = tab->GetActivePane();
            const auto identity = Identify(source);
            if (!identity)
            {
                return std::nullopt;
            }
            return IndependentSplit{ guid{ tab->StableId() }, *identity, make_weak(source->GetTerminalControl().Connection()) };
        }

        bool Matches(TerminalPage& page) const
        {
            const auto selected = Capture(page);
            const auto connection = original.get();
            return connection && selected && selected->tabId == tabId && selected->anchor == anchor && selected->original.get() == connection;
        }

        static std::shared_ptr<Pane> Find(const com_ptr<Tab>& tab, uint32_t layoutId, const com_ptr<IndependentPaneContent>& leaf)
        {
            // Closing a sibling can promote the content into a different Pane.
            const auto root = tab ? tab->GetRootPane() : nullptr;
            const auto current = root ? root->FindPaneByContentId(layoutId) : nullptr;
            return current && leaf && current->GetContent() == *leaf ? current : nullptr;
        }

        // Insert only an inert, measurable leaf. The caller owns rollback even
        // if layout reenters, changes selection or rejects the destination.
        Target Stage(TerminalPage& page, const com_ptr<Tab>& tab, const Target& reserved, const std::shared_ptr<Pane>& pane, const com_ptr<IndependentPaneContent>& leaf, const bool flexible = false) const
        {
            constexpr auto retry = HRESULT_FROM_WIN32(ERROR_RETRY);
            THROW_HR_IF(retry, !Matches(page) || tab != page._GetFocusedTabImpl() || !pane->ContentId());
            const auto layoutId = *pane->ContentId();
            const auto width = static_cast<float>(page._tabContent.ActualWidth());
            const auto size = leaf->minimum;
            constexpr auto margin = 8.f; // Split borders and pixel rounding.
            THROW_HR_IF(E_BOUNDS, width <= size.Width + margin);
            // For a resizable terminal the minimum is a floor, not a preferred
            // size. Start with half the available space and measure after layout.
            const auto fraction = std::max(flexible ? 0.5f : 0.f, (size.Width + margin) / width);
            THROW_HR_IF(E_BOUNDS, !page._SplitPane(tab, Microsoft::Terminal::Settings::Model::SplitDirection::Right, fraction, pane, false));
            page._tabContent.UpdateLayout();

            THROW_HR_IF(retry, page._windowPanesShutdown || page._windowCloseAccepted || tab != page._GetFocusedTabImpl() || tab->KeepRunning() || tab->CanKeepRunning());
            THROW_HR_IF(retry, tab->GetLeafPaneCount() != 2 || Find(tab, layoutId, leaf) != pane || pane->IsHidden() || leaf->Closed());
            THROW_HR_IF(E_BOUNDS, leaf->root.ActualWidth() + 0.5 < size.Width || leaf->root.ActualHeight() + 0.5 < size.Height);
            const auto source = tab->FindOrdinaryPane(anchor.paneContentId);
            const auto actual = Identify(source);
            THROW_HR_IF(retry, !actual || source->GetTerminalControl().Connection() != original.get());
            return { reserved.window, reserved.revision, guid{ tab->StableId() }, leaf->id, actual };
        }

        static void Remove(TerminalPage& page, const com_ptr<Tab>& tab, uint32_t layoutId, const com_ptr<IndependentPaneContent>& leaf)
        {
            const auto current = Find(tab, layoutId, leaf);
            if (!current || !page._GetTabIndex(*tab))
            {
                return;
            }
            if (tab->IsZoomed())
            {
                tab->ExitZoom();
            }
            if (current == tab->GetRootPane())
            {
                page._RemoveTab(*tab, true); // The ordinary sibling closed first.
            }
            else
            {
                THROW_HR_IF(E_UNEXPECTED, tab->DetachPane(current) != current);
            }
        }
    };
}
