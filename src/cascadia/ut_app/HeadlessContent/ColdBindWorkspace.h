// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Opt-in surface in the instrumented DLL. A workspace is a window's UI,
// not another session registry. It retains no grid, connection or command.
namespace winrt::TerminalApp::implementation
{
    struct ColdBindHost::Workspace
    {
        using ModelAction = Microsoft::Terminal::Settings::Model::ActionAndArgs;
        using Chord = Microsoft::Terminal::Control::KeyChord;
        using Direction = WorkspaceSplit::Direction;
        // Staged by Test-ColdBind.ps1. This identity is never a selector for
        // an installed profile or a source of executable/command-line data.
        static inline const guid profileId{ L"{98f7b61c-3872-4ef1-9266-78748d4f0b68}" };

        // A retained TermControl does not go through _SetupControl: it must
        // not acquire ordinary pane registration or agent callbacks. Install
        // only the window's layout bindings and recheck the actual view.
        struct Keys : winrt::implements<Keys, Microsoft::Terminal::Control::IKeyBindings>
        {
            weak_ref<TerminalPage> page;
            std::weak_ptr<Manual> view;
            uint64_t cookie{};

            bool IsKeyChordExplicitlyUnbound(const Chord& chord)
            {
                const auto p = page.get();
                return p && p->_settings.ActionMap().IsKeyChordExplicitlyUnbound(chord);
            }

            bool TryKeyChord(const Chord& chord)
            {
                const auto p = page.get();
                const auto display = view.lock();
                if (!p || !display || display->host.trace.binding != cookie)
                {
                    return true;
                }
                const auto command = p->_settings.ActionMap().GetActionByKeyChord(chord);
                if (!command)
                {
                    return false;
                }
                using Action = Microsoft::Terminal::Settings::Model::ShortcutAction;
                const auto operation = command.ActionAndArgs();
                const auto action = operation.Action();
                const auto launch = action == Action::NewTab || action == Action::SplitPane;
                if (!launch && action != Action::NextTab && action != Action::PrevTab && action != Action::SwitchToTab &&
                    action != Action::MoveFocus && action != Action::ResizePane && action != Action::TogglePaneZoom &&
                    action != Action::TogglePaneVisibility && action != Action::ToggleSplitOrientation && action != Action::ClosePane &&
                    action != Action::OpenNewTabDropdown && action != Action::ToggleCommandPalette && action != Action::CloseWindow)
                {
                    return false;
                }
                const auto& host = display->host;
                if (display->phase != Manual::Phase::Active || FAILED(display->validate(cookie)) || display->composing() ||
                    p->_GetFocusedTabImpl() != host.tab || host.tab->GetActivePane() != host.installedLeaf() || !ColdBindFocus::focused(host.view))
                {
                    return true; // A retired layout command must not become shell input.
                }
                // Retain the sender across a synchronous close. Only a local
                // launch needs the borrowed view as evidence of its origin.
                const auto sender = host.view;
                return launch ? p->_actionDispatch->DoAction(sender, operation) : p->_bindings->TryKeyChord(chord);
            }
        };

        // Startup is narrower than an intentional local profile click. Never
        // reinterpret explicit command-line or restored profile arguments.
        static bool defaultStart(const ModelAction& action)
        {
            using namespace Microsoft::Terminal::Settings::Model;
            if (!action || action.Action() != ShortcutAction::NewTab)
            {
                return false;
            }
            const auto args = action.Args();
            if (!args)
            {
                return true;
            }
            const auto tab = args.try_as<NewTabArgs>();
            return tab && WorkspaceActions::plain(tab.ContentArgs());
        }

        static void checkStartupScope(const Microsoft::Terminal::Settings::Model::CascadiaSettings& settings)
        {
            using namespace Microsoft::Terminal::Settings::Model;
            const auto qualifies = [](const INewContentArgs& content) {
                return defaultStart(ActionAndArgs{ ShortcutAction::NewTab, NewTabArgs{ content } });
            };
            const NewTerminalArgs args;
            THROW_HR_IF(E_UNEXPECTED, !qualifies(args) || qualifies(NewTerminalArgs{ 0 }) || qualifies(BaseContentArgs{ L"settings" }));
            args.SessionId(::Microsoft::Console::Utils::CreateGuid());
            THROW_HR_IF(E_UNEXPECTED, qualifies(args));
            args.SessionId({});
            args.ContentId(1);
            THROW_HR_IF(E_UNEXPECTED, qualifies(args));
            args.ContentId(0);
            args.Commandline(L"not a workspace request");
            THROW_HR_IF(E_UNEXPECTED, qualifies(args));

            const auto local = [&](const INewContentArgs& request) { return WorkspaceActions::matches(settings, profileId, request); };
            THROW_HR_IF(E_UNEXPECTED, !local(nullptr) || local(args) || local(BaseContentArgs{ L"settings" }) || local(NewTerminalArgs{ -1 }));
            const NewTerminalArgs named;
            named.Profile(to_hstring(profileId));
            THROW_HR_IF(E_UNEXPECTED, !local(named) || qualifies(named));
            named.Profile(settings.FindProfile(profileId).Name());
            THROW_HR_IF(E_UNEXPECTED, !local(named) || qualifies(named));
            named.Profile(L"missing-profile");
            THROW_HR_IF(E_UNEXPECTED, local(named));
            const auto profiles = settings.ActiveProfiles();
            for (uint32_t i = 0; i < profiles.Size(); ++i)
            {
                const NewTerminalArgs indexed{ static_cast<int32_t>(i) };
                THROW_HR_IF(E_UNEXPECTED, local(indexed) != (profiles.GetAt(i).Guid() == profileId) || qualifies(indexed));
                indexed.SessionId(profileId);
                THROW_HR_IF(E_UNEXPECTED, local(indexed));
                indexed.SessionId({});
                indexed.Commandline(L"not a workspace request");
                THROW_HR_IF(E_UNEXPECTED, local(indexed));
                indexed.Commandline({});
                indexed.StartingDirectory(L".");
                THROW_HR_IF(E_UNEXPECTED, local(indexed));
                indexed.StartingDirectory({});
                indexed.ContentId(1);
                THROW_HR_IF(E_UNEXPECTED, local(indexed));
            }
        }

        // TerminalPage requires a synchronous first tab. This inert XAML
        // surface also keeps the window open on an explicit last detach. It
        // has no Mount, registration, connection, process or close callback.
        void ensureHome(TerminalPage& page)
        {
            if (const auto existing = home.get(); existing && page._GetTabIndex(*existing))
            {
                return;
            }
            using namespace Windows::UI::Xaml;
            const auto content = make_self<Leaf>();
            content->title = L"会话中心";
            const Controls::StackPanel body;
            body.Spacing(12);
            body.Margin({ 24, 24, 24, 24 });
            body.HorizontalAlignment(HorizontalAlignment::Center);
            body.VerticalAlignment(VerticalAlignment::Center);
            const Controls::TextBlock heading;
            heading.FontSize(24);
            heading.Text(L"PowerShell 会话");
            Automation::SetAutomationId(heading, L"U6Home");
            body.Children().Append(heading);
            const Controls::TextBlock detail;
            detail.Text(L"点上方「打开」继续原会话，或点标签栏的 ＋ 新建。\n关闭窗口会让会话回到后台，关闭窗格或标签会结束会话。\n本机 PowerShell 7 · 实验版 · 每个会话限时 15 分钟");
            detail.TextWrapping(TextWrapping::Wrap);
            detail.Opacity(0.8);
            body.Children().Append(detail);
            content->root.Children().Append(body);
            const auto tab = make_self<Tab>(std::make_shared<Pane>(*content, true), to_hstring(::Microsoft::Console::Utils::CreateGuid()));
            home = tab->get_weak();
            page._InitializeTab(tab, page._tabs.Size(), false);
            expanded = true;
        }

        bool atHome(TerminalPage& page) const
        {
            const auto tab = home.get();
            return tab && page._GetFocusedTabImpl() == tab && page._GetTabIndex(*tab).has_value();
        }

        void retireHome(TerminalPage& page)
        {
            const auto tab = home.get();
            if (tab && page._tabs.Size() > 1 && page._GetFocusedTabImpl() != tab && page._GetTabIndex(*tab))
            {
                home = {};
                page._RemoveTab(*tab, true);
            }
        }

        void setLabels(const std::wstring& title, const std::wstring& shortTitle, const std::wstring& accessible)
        {
            if (title != caption || shortTitle != compactText.Text() || accessible != description)
            {
                toggle.Content(box_value(title));
                vertical.Content(box_value(title));
                compactText.Text(shortTitle);
                Automation::SetName(toggle, accessible);
                Automation::SetName(vertical, accessible);
                Automation::SetName(compact, accessible);
                caption = title;
                description = accessible;
            }
        }

        weak_ref<Tab> home;
        // Opening calls _FocusCurrentTab(true) before IsOpen is reliable.
        // A deferred focus request from that event must not dismiss the menu.
        bool menuOpening{};
        uint64_t menuRevision{}, delivered{}, openings{}, closures{}, deferredFocus{};
        std::wstring feedback, caption, description;
        Windows::UI::Xaml::Controls::StackPanel drawer{ nullptr };
        Windows::UI::Xaml::Controls::TextBlock compactText;
        Button toggle{ nullptr }, vertical{ nullptr }, compact{ nullptr }, right{ nullptr }, down{ nullptr };
        bool expanded{}, launch{};
        guid resume{};
        uint64_t generation{};
    };

    inline bool ColdBindHost::Manual::popupOwnsFocus(TerminalPage& page) const
    {
        const auto workspace = surface.lock();
        if (!workspace)
        {
            return false;
        }
        const auto menu = page._newTabButton.Flyout();
        const auto context = host.tab->TabViewItem().ContextFlyout();
        if (workspace->menuOpening || (menu && menu.IsOpen()) || (context && context.IsOpen()) ||
            page._commandPaletteIs(Visibility::Visible) || page._suggestionsControlIs(Visibility::Visible))
        {
            ++workspace->deferredFocus;
            return true;
        }
        return false;
    }
}
