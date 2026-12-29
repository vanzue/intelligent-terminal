// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <winstring.h>
#include "ContentManager.h"
#include "../TerminalSettingsAppAdapterLib/TerminalSettings.h"

// Opt-in portable Debug preview only. Never accept a command line, an
// executable, a shell or caller-provided session IDs from this surface.
namespace winrt::TerminalApp::implementation::IndependentPreview
{
    using namespace Windows::UI::Xaml;
    using namespace Windows::UI::Xaml::Controls;
    using Windows::UI::Xaml::Automation::AutomationProperties;

    inline ContentManager::IndependentStart StartCounter(ContentManager& owner, const Microsoft::Terminal::Settings::Model::CascadiaSettings& settings, const bool brief)
    {
        THROW_HR_IF(E_ACCESSDENIED, !owner.PreviewEnabled());
        const auto dir = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) }.parent_path();
        const auto counter = dir / L"HeadlessCounter.exe";
        const auto control = Microsoft::Terminal::Settings::TerminalSettings::CreateWithNewTerminalArgs(settings, nullptr).DefaultSettings();
        const Windows::Foundation::Collections::ValueSet recipe;
        recipe.Insert(L"applicationOutputOnly", box_value(true));
        recipe.Insert(L"nativeExecutable", box_value(hstring{ counter.c_str() }));
        const hstring args[]{ brief ? L"brief" : L"long" };
        recipe.Insert(L"nativeArguments", Windows::Foundation::PropertyValue::CreateStringArray(args));
        recipe.Insert(L"startingDirectory", box_value(hstring{ dir.c_str() }));
        recipe.Insert(L"initialCols", box_value(120u));
        recipe.Insert(L"initialRows", box_value(40u));
        return owner.StartIndependent(*control, recipe, 120, 40);
    }

    inline std::wstring ReadCounter(const Microsoft::Terminal::Control::ControlCore& core)
    {
        const auto grid = core.as<Microsoft::Terminal::Control::IHeadlessControl>();
        const auto finalized = grid->FinalizedAtMs() != 0;
        if (grid->HeadlessDrainStatus() == Microsoft::Terminal::TerminalConnection::DrainStatus::SequenceLimitExceeded)
        {
            return finalized ? L"Stopped   ·   Control sequence too long; final screen unavailable" :
                               L"Output stopped   ·   Control sequence too long; Close to stop the program";
        }
        if (grid->HeadlessDrainStatus() == Microsoft::Terminal::TerminalConnection::DrainStatus::HyperlinkLimitExceeded)
        {
            return finalized ? L"Stopped   ·   Hyperlink limit reached; final screen unavailable" :
                               L"Output stopped   ·   Hyperlink limit reached; Close to stop the program";
        }
        if (grid->HeadlessDrainStatus() == Microsoft::Terminal::TerminalConnection::DrainStatus::PageStorageFailed)
        {
            return finalized ? L"Stopped   ·   Page storage unavailable; final screen unavailable" :
                               L"Output stopped   ·   Page storage unavailable; Close to stop the program";
        }
        if (grid->HeadlessDrainStatus() == Microsoft::Terminal::TerminalConnection::DrainStatus::ImageStorageFailed)
        {
            return finalized ? L"Stopped   ·   Image storage unavailable; final screen unavailable" :
                               L"Output stopped   ·   Image storage unavailable; Close to stop the program";
        }
        if (grid->HeadlessDrainStatus() == Microsoft::Terminal::TerminalConnection::DrainStatus::RowStorageFailed)
        {
            return finalized ? L"Stopped   ·   Row storage unavailable; final screen unavailable" :
                               L"Output stopped   ·   Row storage unavailable; Close to stop the program";
        }
        if (!finalized)
        {
            return fmt::format(L"Running   ·   {}", core.ReadBufferTail(1, 96).c_str());
        }
        // This fixture always writes one line at the active origin. Never
        // substitute live buffer text when the final screen is unavailable.
        winrt::com_ptr<Microsoft::Terminal::Control::IFinalScreen> screen;
        uint32_t offsets[121]{};
        uint32_t readable{};
        BOOL wrapped{};
        wil::unique_any<HSTRING, decltype(&::WindowsDeleteString), ::WindowsDeleteString> row;
        if (grid->HeadlessDrainStatus() != Microsoft::Terminal::TerminalConnection::DrainStatus::Complete ||
            FAILED(grid->GetFinalScreen(screen.put())) || FAILED(screen->ReadRow(0, 121, offsets, &readable, &wrapped, row.addressof())))
        {
            return L"Stopped   ·   Final screen unavailable";
        }
        const std::wstring_view text{ WindowsGetStringRawBuffer(row.get(), nullptr) };
        return fmt::format(L"Finished   ·   {}", text.substr(0, text.find_last_not_of(L' ') + 1));
    }

    inline Button Action(const hstring& label, const hstring& id)
    {
        const Button button;
        button.Content(box_value(label));
        AutomationProperties::SetAutomationId(button, id);
        return button;
    }

    inline Grid Line(const UIElement& left, const UIElement& right)
    {
        const Grid line;
        line.ColumnDefinitions().Append(ColumnDefinition{});
        const ColumnDefinition actions;
        actions.Width({ 1, GridUnitType::Auto });
        line.ColumnDefinitions().Append(actions);
        Grid::SetColumn(right.as<FrameworkElement>(), 1);
        line.Children().Append(left);
        line.Children().Append(right);
        return line;
    }

    inline void InstallList(const StackPanel& preview, const TerminalApp::ContentManager& manager, const winrt::delegate<void()>& refresh);

    inline void Install(const StackPanel& panel,
                        const TerminalApp::ContentManager& manager,
                        const Microsoft::Terminal::Settings::Model::CascadiaSettings& settings,
                        const winrt::delegate<void()>& quit)
    {
        const StackPanel preview;
        preview.Margin({ 16, 10, 16, 10 });
        preview.Spacing(6);
        const TextBlock heading;
        heading.Text(L"Background terminals  /  Preview");
        heading.FontSize(17);
        heading.VerticalAlignment(VerticalAlignment::Center);
        const StackPanel actions;
        actions.Orientation(Orientation::Horizontal);
        actions.Spacing(8);
        const auto start = Action(L"Start counter", L"HeadlessStart");
        const auto brief = Action(L"Run 10s", L"HeadlessBrief");
        const auto exit = Action(L"Quit preview", L"HeadlessQuit");
        actions.Children().Append(start);
        actions.Children().Append(brief);
        actions.Children().Append(exit);
        preview.Children().Append(Line(heading, actions));

        const TextBlock status;
        status.FontSize(13);
        status.Opacity(0.8);
        status.TextWrapping(TextWrapping::Wrap);
        AutomationProperties::SetAutomationId(status, L"HeadlessStatus");
        preview.Children().Append(status);
        const auto refresh = [manager, start, brief, status] {
            const auto available = get_self<ContentManager>(manager)->PreviewReachable();
            if (!available || start.IsEnabled() != available || status.Text().empty())
            {
                start.IsEnabled(available);
                brief.IsEnabled(available);
                status.Text(available ? L"Start a 15-minute counter or run one for 10 seconds. Close the window and reopen this preview to find them again." :
                                        L"Recovery unavailable. New starts are paused. You can still close existing counters here.");
            }
        };
        refresh();

        const auto launch = [manager, settings, status](const bool shortRun) {
            try
            {
                const auto receipt = StartCounter(*get_self<ContentManager>(manager), settings, shortRun);
                if (FAILED(receipt.launch.result))
                {
                    const auto message = receipt.launch.rootPid ? L"The counter may have run. No retry was made." : L"No process was created.";
                    status.Text(fmt::format(L"Startup failed (0x{:08X}). {}", static_cast<uint32_t>(receipt.launch.result), message));
                    return;
                }
                status.Text(L"Started without a tab. Finished screens stay available for 10 minutes unless you close them first.");
            }
            catch (...)
            {
                status.Text(fmt::format(L"Could not start the counter (0x{:08X}).", static_cast<uint32_t>(wil::ResultFromCaughtException())));
            }
        };
        start.Click([launch](auto&&, auto&&) { launch(false); });
        brief.Click([launch](auto&&, auto&&) { launch(true); });
        exit.Click([quit](auto&&, auto&&) { quit(); });
        InstallList(preview, manager, refresh);
        panel.Children().Append(preview);
    }

    inline UIElement RecoveryPanel(const TerminalApp::ContentManager& manager)
    {
        // No settings, default shell, command entry or terminal view. The host
        // presents this same session list only while normal reopening is lost.
        const StackPanel panel;
        panel.RequestedTheme(ElementTheme::Dark);
        panel.Background(Media::SolidColorBrush{ Windows::UI::Color{ 255, 32, 32, 32 } });
        panel.Padding({ 16, 16, 16, 16 });
        panel.Spacing(12);
        const TextBlock heading;
        heading.Text(L"Background terminal recovery");
        heading.FontSize(20);
        AutomationProperties::SetAutomationId(heading, L"HeadlessRecovery");
        panel.Children().Append(heading);
        const TextBlock status;
        status.Text(L"This preview cannot be reopened. Close a session below, or restore access to the original preview. Closing this window only minimizes it.");
        status.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(status);
        InstallList(panel, manager, nullptr);
        return panel;
    }

    inline void InstallList(const StackPanel& preview, const TerminalApp::ContentManager& manager, const winrt::delegate<void()>& refresh)
    {
        const StackPanel rows;
        rows.Spacing(6);
        const ScrollViewer scroll;
        scroll.MaxHeight(180);
        scroll.Content(rows);
        preview.Children().Append(scroll);
        // Keep no control/connection references in the page. A row's Close
        // action always targets its original GUID, never the current index.
        const auto timer = Windows::System::DispatcherQueue::GetForCurrentThread().CreateTimer();
        timer.Interval(std::chrono::milliseconds{ 400 });
        timer.Tick([manager, refresh, weak = make_weak(rows), previous = std::vector<guid>{}](const auto& sender, auto&&) mutable {
            try
            {
                const auto list = weak.get();
                if (!list)
                {
                    sender.Stop();
                    return;
                }
                if (refresh)
                {
                    refresh();
                }
                const auto owner = get_self<ContentManager>(manager);
                auto ids = owner->IndependentSessions();
                if (ids != previous)
                {
                    list.Children().Clear();
                    for (const auto& id : ids)
                    {
                        const auto session = to_hstring(id);
                        const auto close = Action(L"Close", L"HeadlessClose-" + session);
                        close.Click([manager, id](auto&&, auto&&) { get_self<ContentManager>(manager)->CloseIndependent(id); });
                        const TextBlock text;
                        text.IsTextSelectionEnabled(true);
                        text.TextWrapping(TextWrapping::Wrap);
                        text.VerticalAlignment(VerticalAlignment::Center);
                        AutomationProperties::SetAutomationId(text, L"HeadlessSession-" + session);
                        list.Children().Append(Line(text, close));
                    }
                    previous = std::move(ids);
                }
                uint32_t index = 0;
                for (const auto& id : previous)
                {
                    const auto line = list.Children().GetAt(index++).as<Grid>();
                    if (const auto content = owner->TryLookupIndependent(id))
                    {
                        const auto text = line.Children().GetAt(0).as<TextBlock>();
#ifdef WT_TEST_COLD_BIND
                        // The emergency panel can close a pad, but must not
                        // display its input line in place of a counter.
                        const auto value = fmt::format(L"Background session {}", to_hstring(id).c_str());
#else
                        const auto value = fmt::format(L"{}\nSession {}", ReadCounter(content.Core()), to_hstring(id).c_str());
#endif
                        if (text.Text() != value)
                        {
                            text.Text(value);
                        }
                    }
                }
            }
            CATCH_LOG();
        });
        preview.Loaded([timer](auto&&, auto&&) { timer.Start(); });
        preview.Unloaded([timer](auto&&, auto&&) { timer.Stop(); });
    }
}
