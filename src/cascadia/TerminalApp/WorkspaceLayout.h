// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "PanePresentation.h"
#include <vector>
#include <winrt/base.h>

// A short-lived description of one window, never a launch or persistence
// format. No HWND, process handles, controls, page references or terminal text.
namespace Microsoft::Terminal::WorkspaceLayout
{
    using Hidden = PanePresentation::Hidden;

    struct Member
    {
        winrt::guid session{};
        uint64_t content{};
        uint64_t generation{}; // Exact unbound interval after the source leaves.
        Hidden hidden{};
        bool operator==(const Member&) const = default;
    };

    enum class Kind : uint8_t
    {
        Leaf,
        Columns,
        Rows
    };

    struct Node
    {
        Kind kind{};
        float fraction{}; // First child's share, not the size of the new child.
        bool operator==(const Node&) const = default;
    };

    struct Tab
    {
        winrt::guid active{};
        // Postorder: every leaf consumes the next member. A branch consumes
        // precisely two already completed subtrees. No indexes can form cycles.
        std::vector<Node> nodes;
        bool operator==(const Tab&) const = default;
    };

    enum class Readiness
    {
        Ready,
        Resizing,
        Unavailable
    };

    struct Plan
    {
        std::vector<Tab> tabs;
        std::vector<Member> members;
        size_t selected{};
        bool expanded{};
        bool operator==(const Plan&) const = default;

        [[nodiscard]] bool valid(const size_t limit) const noexcept
        {
            if (members.size() > limit || selected >= tabs.size() || tabs.size() > members.size())
            {
                return false;
            }
            size_t next{};
            for (const auto& tab : tabs)
            {
                bool focused{};
                size_t depth{};
                for (const auto& node : tab.nodes)
                {
                    if (node.kind == Kind::Leaf)
                    {
                        if (next >= members.size() || node.fraction != 0)
                        {
                            return false;
                        }
                        const auto& leaf = members[next];
                        if (leaf.session == winrt::guid{} || !leaf.content || !leaf.generation || leaf.generation >= UINT64_MAX - 1 || leaf.hidden > Hidden::RunningBatch)
                        {
                            return false;
                        }
                        for (size_t i = 0; i < next; ++i)
                        {
                            if (members[i].session == leaf.session || members[i].content == leaf.content)
                            {
                                return false;
                            }
                        }
                        focused |= leaf.session == tab.active && leaf.hidden == Hidden::No;
                        ++next;
                        ++depth;
                    }
                    else
                    {
                        if ((node.kind != Kind::Columns && node.kind != Kind::Rows) || !(node.fraction > 0 && node.fraction < 1) || depth < 2)
                        {
                            return false;
                        }
                        --depth;
                    }
                }
                if (depth != 1 || !focused)
                {
                    return false;
                }
            }
            return next == members.size();
        }

        // Call only on a validated plan. An unavailable member takes priority
        // over a resize in progress, regardless of traversal order.
        [[nodiscard]] Readiness readiness(size_t records, const auto& inspect) const
        {
            if (records != members.size())
            {
                return Readiness::Unavailable;
            }
            auto result = Readiness::Ready;
            for (const auto& member : members)
            {
                const auto current = inspect(member);
                if (current == Readiness::Unavailable)
                {
                    return current;
                }
                if (current == Readiness::Resizing)
                {
                    result = current;
                }
            }
            return result;
        }
    };
}
