// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Opt-in U6 surface in the instrumented DLL. A workspace is a window's UI,
// not another session registry. It retains no grid, connection or command.
namespace winrt::TerminalApp::implementation
{
    struct ColdBindHost::Workspace
    {
        using ModelAction = Microsoft::Terminal::Settings::Model::ActionAndArgs;
        using Chord = Microsoft::Terminal::Control::KeyChord;
        enum class Shortcut
        {
            Tab,
            Right,
            Down
        };

        // A retained TermControl does not go through _SetupControl: it must
        // not acquire ordinary pane registration or agent callbacks. Install
        // only the window's layout bindings and recheck the actual view.
        struct Keys : winrt::implements<Keys, Microsoft::Terminal::Control::IKeyBindings>
        {
            weak_ref<TerminalPage> page;
            std::weak_ptr<Manual> view;
            uint64_t cookie{};
            std::function<void(Shortcut)> request;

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
                const auto id = command.ID();
                const auto operation = command.ActionAndArgs();
                const auto action = operation.Action();
                std::optional<Shortcut> shortcut;
                if (id == L"Terminal.OpenNewTab" && defaultStart(operation))
                {
                    shortcut = Shortcut::Tab;
                }
                else if (action == Action::SplitPane && (id == L"Terminal.SplitProfileRight" || id == L"Terminal.SplitProfileDown"))
                {
                    using namespace Microsoft::Terminal::Settings::Model;
                    const auto split = operation.Args().try_as<SplitPaneArgs>();
                    const auto down = id == L"Terminal.SplitProfileDown";
                    if (!split || split.SplitMode() != SplitType::Profile || split.SplitSize() != 0.5f || !plain(split.ContentArgs()) ||
                        split.SplitDirection() != (down ? SplitDirection::Down : SplitDirection::Right))
                    {
                        return false;
                    }
                    shortcut = down ? Shortcut::Down : Shortcut::Right;
                }
                else if (action != Action::NextTab && action != Action::PrevTab && action != Action::SwitchToTab &&
                         action != Action::MoveFocus && action != Action::ResizePane && action != Action::TogglePaneZoom)
                {
                    return false;
                }
                const auto& host = display->host;
                if (display->phase != Manual::Phase::Active || FAILED(display->validate(cookie)) || display->composing() ||
                    p->_GetFocusedTabImpl() != host.tab || host.tab->GetActivePane() != host.installedLeaf() || !ColdBindFocus::focused(host.view))
                {
                    return true; // A retired layout command must not become shell input.
                }
                if (shortcut)
                {
                    request(*shortcut);
                    return true;
                }
                return p->_bindings->TryKeyChord(chord);
            }
        };

        // NewTerminalArgs::Equals deliberately omits SessionId. Neither an
        // explicit session nor any profile overrides are a plain destination.
        static bool plain(const Microsoft::Terminal::Settings::Model::INewContentArgs& content)
        {
            using namespace Microsoft::Terminal::Settings::Model;
            const auto terminal = content.try_as<NewTerminalArgs>();
            return !content || (terminal && terminal.SessionId() == guid{} && content.Equals(NewTerminalArgs{}));
        }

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
            return tab && plain(tab.ContentArgs());
        }

        static void checkStartupScope()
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

        weak_ref<Tab> home;
        std::wstring feedback;
        Button toggle{ nullptr }, right{ nullptr }, down{ nullptr };
        bool expanded{}, launch{};
        guid resume{};
        uint64_t generation{};
    };
}
