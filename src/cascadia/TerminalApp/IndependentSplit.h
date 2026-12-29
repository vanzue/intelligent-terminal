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

        // Preorder witnesses carry no ownership. A layout change elsewhere
        // in a multi-pane tab must not silently retarget a pending split.
        struct Node
        {
            std::weak_ptr<Pane> pane;
            SplitState split{};
            float fraction{};
            std::optional<Anchor> terminal;
            weak_ref<Connection> connection;
        };
        guid tabId;
        Anchor anchor;
        std::vector<Node> layout;

        static std::optional<Anchor> Identify(const std::shared_ptr<Pane>& pane, weak_ref<Connection>* original = nullptr)
        {
            if (!pane || !pane->ContentId() || pane->IsHidden() || pane->IsAgentPane())
            {
                return std::nullopt;
            }
            using Transfer = Microsoft::Terminal::Control::ContentTransferState;
            auto control = pane->GetTerminalControl();
            uint64_t generation{};
            guid leafId{};
            if (const auto content = pane->GetContent(); content && content.try_as<IIndependentPane>())
            {
                const auto managed = get_self<IndependentPaneContent>(content);
                control = managed->SplitControl();
                generation = managed->BindingGeneration();
                leafId = managed->id;
            }
            if (!control || control.TransferState() != (generation ? Transfer::Prepared : Transfer::Owned) ||
                control.ConnectionState() != Microsoft::Terminal::TerminalConnection::ConnectionState::Connected)
            {
                return std::nullopt;
            }
            const auto connection = control.Connection();
            if (original)
            {
                *original = make_weak(connection);
            }
            return Anchor{ *pane->ContentId(), control.ContentId(), connection.SessionId(), generation, leafId };
        }

        static bool Eligible(const TerminalPage& page, const com_ptr<Tab>& tab)
        {
            return tab && tab->GetRootPane() && !page._windowPanesShutdown && !page._windowCloseAccepted && !page._receivingContentTransfer &&
                   !tab->KeepRunning() && !tab->IsZoomed() && !tab->IsChangingPaneVisibility() && !tab->HasHiddenPane() &&
                   !tab->HasStashedAgentPane() && !tab->GetRootPane()->ContainsAgentPane();
        }

        static std::optional<IndependentSplit> Capture(TerminalPage& page, const bool allowTree = false)
        {
            const auto tab = page._GetFocusedTabImpl();
            if (!Eligible(page, tab) || (!allowTree && (tab->GetLeafPaneCount() != 1 || tab->HasIndependentPane())))
            {
                return std::nullopt;
            }
            const auto identity = Identify(tab->GetActivePane());
            if (!identity)
            {
                return std::nullopt;
            }
            IndependentSplit result{ guid{ tab->StableId() }, *identity, {} };
            const auto invalid = tab->GetRootPane()->WalkTree([&](const std::shared_ptr<Pane>& node) {
                if (!node->_IsLeaf())
                {
                    result.layout.push_back({ node, node->_splitState, node->_desiredSplitPosition, {}, {} });
                    return false;
                }
                weak_ref<Connection> original;
                const auto terminal = Identify(node, &original);
                if (!terminal)
                {
                    return true;
                }
                result.layout.push_back({ node, SplitState::None, 0, terminal, std::move(original) });
                return false;
            });
            if (invalid)
            {
                return std::nullopt;
            }
            return result;
        }

        bool Matches(TerminalPage& page) const
        {
            const auto tab = page._GetFocusedTabImpl();
            return Eligible(page, tab) && guid{ tab->StableId() } == tabId && Identify(tab->GetActivePane()) == anchor && matchesTree(tab);
        }

        bool matchesTree(const com_ptr<Tab>& tab, const std::shared_ptr<Pane>& inserted = {}, const float fraction = 0) const
        {
            size_t index{};
            bool found{};
            const auto matches = [&](const auto& visit, const std::shared_ptr<Pane>& node) -> bool {
                if (!node || node->IsHidden() || index == layout.size())
                {
                    return false;
                }
                const auto& expected = layout[index++];
                if (expected.pane.lock() != node)
                {
                    return false;
                }
                if (!expected.terminal)
                {
                    return expected.split == node->_splitState && expected.fraction == node->_desiredSplitPosition &&
                           visit(visit, node->_firstChild) && visit(visit, node->_secondChild);
                }
                auto leaf = node;
                if (expected.terminal == anchor)
                {
                    found = true;
                    if (inserted)
                    {
                        // Pane::_Split promotes the selected leaf into a parent.
                        // Exactly that slot may change; preserve both siblings
                        // of every ancestor, including their order and ratio.
                        if (node->_splitState != SplitState::Vertical || node->_secondChild != inserted || node->_desiredSplitPosition != 1.f - fraction)
                        {
                            return false;
                        }
                        leaf = node->_firstChild;
                    }
                }
                weak_ref<Connection> current;
                return Identify(leaf, &current) == expected.terminal && current.get() == expected.connection.get();
            };
            return matches(matches, tab->GetRootPane()) && found && index == layout.size();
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
            const auto width = static_cast<float>(tab->GetActivePane()->GetRootElement().ActualWidth());
            const auto size = leaf->minimum;
            constexpr auto margin = 8.f; // Split borders and pixel rounding.
            THROW_HR_IF(E_BOUNDS, width <= size.Width + margin);
            // For a resizable terminal the minimum is a floor, not a preferred
            // size. Start with half the available space and measure after layout.
            const auto fraction = std::max(flexible ? 0.5f : 0.f, (size.Width + margin) / width);
            THROW_HR_IF(E_BOUNDS, !page._SplitPane(tab, Microsoft::Terminal::Settings::Model::SplitDirection::Right, fraction, pane, false));
            page._tabContent.UpdateLayout();

            THROW_HR_IF(retry, page._windowPanesShutdown || page._windowCloseAccepted || tab != page._GetFocusedTabImpl() || tab->KeepRunning() || tab->CanKeepRunning());
            THROW_HR_IF(retry, Find(tab, layoutId, leaf) != pane || pane->IsHidden() || leaf->Closed() || !matchesTree(tab, pane, fraction));
            THROW_HR_IF(E_BOUNDS, leaf->root.ActualWidth() + 0.5 < size.Width || leaf->root.ActualHeight() + 0.5 < size.Height);
            const auto actual = Identify(tab->FindOrdinaryPane(anchor.paneContentId));
            THROW_HR_IF(retry, actual != anchor);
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
