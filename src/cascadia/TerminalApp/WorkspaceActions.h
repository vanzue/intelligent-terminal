// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <winrt/Microsoft.Terminal.Settings.Model.h>

namespace winrt::TerminalApp::implementation
{
    // Value-only placement. The action describes the incoming pane, whereas
    // Pane::_Split unconditionally assigns 1 - splitSize to the first child.
    // Resolve Automatic against the selected leaf once, before queueing.
    struct WorkspaceSplit
    {
        using Direction = Microsoft::Terminal::Settings::Model::SplitDirection;
        Direction edge{ Direction::Right };
        float share{ 0.5f };

        bool rows() const noexcept { return edge == Direction::Up || edge == Direction::Down; }
        bool leading() const noexcept { return edge == Direction::Up || edge == Direction::Left; }
        float splitSize() const noexcept { return leading() ? 1.f - share : share; }

        bool valid() const noexcept
        {
            return (rows() || edge == Direction::Left || edge == Direction::Right || edge == Direction::Automatic) &&
                   share > 0.f && share < 1.f && splitSize() > 0.f && splitSize() < 1.f;
        }

        // The caller includes chrome and rounding in both minimums. Never
        // silently grow a requested fraction, or let a small survivor through.
        bool fits(double width, double height, double minWidth, double minHeight) const noexcept
        {
            const auto extent = rows() ? height : width;
            const auto minimum = rows() ? minHeight : minWidth;
            return valid() && edge != Direction::Automatic && minWidth > 0 && minHeight > 0 &&
                   width >= minWidth && height >= minHeight && extent * splitSize() >= minimum && extent * (1.f - splitSize()) >= minimum;
        }
    };

    // Recognize only a new terminal with no launch overrides. The caller
    // supplies the explicitly supported profile. Never use the settings
    // model's default-on-miss behavior to turn a different profile into it.
    namespace WorkspaceActions
    {
        namespace Model = Microsoft::Terminal::Settings::Model;

        inline bool plain(const Model::INewContentArgs& content)
        {
            // Equals intentionally omits SessionId.
            const auto terminal = content.try_as<Model::NewTerminalArgs>();
            return !content || (terminal && terminal.SessionId() == guid{} && content.Equals(Model::NewTerminalArgs{}));
        }

        inline bool matches(const Model::CascadiaSettings& settings, const guid& profile, const Model::INewContentArgs& content)
        {
            if (profile == guid{} || settings.GlobalSettings().DefaultProfile() != profile)
            {
                return false;
            }
            const auto args = content.try_as<Model::NewTerminalArgs>();
            if (content && !args)
            {
                return false;
            }
            const auto profiles = settings.ActiveProfiles();
            if (const auto index = args ? args.ProfileIndex() : nullptr)
            {
                // ProfileIndex is a read-only boxed integer, not an identity
                // that can be compared to a second independently boxed value.
                const auto i = static_cast<uint32_t>(index.Value());
                return i < profiles.Size() && profiles.GetAt(i).Guid() == profile && args.Profile().empty() &&
                       args.Type().empty() && args.Commandline().empty() && args.StartingDirectory().empty() && args.TabTitle().empty() &&
                       !args.TabColor() && !args.SuppressApplicationTitle() && args.ColorScheme().empty() && !args.Elevate() &&
                       !args.ReloadEnvironmentVariables() && !args.AppendCommandLine() && args.SessionId() == guid{} && !args.ContentId() &&
                       !args.AgentPaneTransferId() && args.NativeAgentProviderId().empty() && args.NativeAgentSessionId().empty();
            }
            for (const auto& active : profiles)
            {
                if (active.Guid() == profile)
                {
                    if (!args || args.Profile().empty())
                    {
                        return plain(content);
                    }
                    const auto selector = args.Profile();
                    if (selector != to_hstring(profile))
                    {
                        // The native palette expands ${profile.name}, not the
                        // index used by the dropdown. Require one exact name,
                        // including hidden profiles when checking ambiguity.
                        if (selector != active.Name() ||
                            std::ranges::count_if(settings.AllProfiles(), [&](const auto& entry) { return entry.Name() == selector; }) != 1)
                        {
                            return false;
                        }
                    }
                    const Model::NewTerminalArgs expected;
                    expected.Profile(selector);
                    return args.SessionId() == guid{} && content.Equals(expected);
                }
            }
            return false;
        }
    }
}
