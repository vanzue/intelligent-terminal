// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "BasicPaneEvents.h"
#include "../../types/inc/utils.hpp"
#include <functional>

namespace winrt::TerminalApp::implementation
{
    // Layout membership is not terminal ownership. This marker follows the
    // IPaneContent through leaf promotion, even when the Pane object changes.
    struct __declspec(uuid("fc7d2310-ae4b-4c2c-b0d7-bdd693e33c27")) IIndependentPane : ::IUnknown
    {
    };

    // The tree can measure and place the empty host before the owner commits
    // the binding. The borrowed control is never an ordinary TerminalPaneContent:
    // no launch recipe, legacy input route, restart or profile-driven auto-close.
    struct IndependentPaneContent : implements<IndependentPaneContent, IPaneContent, IIndependentPane>, BasicPaneEvents
    {
        using Control = Microsoft::Terminal::Control::TermControl;
        const guid id{ ::Microsoft::Console::Utils::CreateGuid() };
        Windows::UI::Xaml::Controls::Grid root;
        hstring title{ L"Cold bind" };
        Windows::Foundation::Size minimum{};
        std::function<void()> requestDetach;
        std::function<bool()> canSplit;

        Windows::UI::Xaml::FrameworkElement GetRoot() const { return root; }
        Windows::Foundation::Size MinimumSize() const { return minimum; }
        void UpdateSettings(const Microsoft::Terminal::Settings::Model::CascadiaSettings&) {}
        Microsoft::Terminal::Settings::Model::INewContentArgs GetNewTerminalArgs(BuildStartupKind) const { return nullptr; }
        hstring Title() const { return title; }
        uint64_t TaskbarState() const { return 0; }
        uint64_t TaskbarProgress() const { return 0; }
        bool ReadOnly() const { return false; }
        hstring Icon() const { return {}; }
        Windows::Foundation::IReference<Windows::UI::Color> TabColor() const { return nullptr; }
        Windows::UI::Xaml::Media::Brush BackgroundBrush() const { return nullptr; }

        void Mount(const Control& view, const uint64_t generation, std::function<void()> closeBinding)
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, _closed || _closeBinding || !view || !generation || !closeBinding);
            _generation = generation;
            _view = make_weak(view);
            _closeBinding = std::move(closeBinding);
            root.Children().Append(view);
        }

        void Focus(const Windows::UI::Xaml::FocusState reason)
        {
            if (const auto view = _view.get(); view && view.IsLoaded() && view.IsTabStop())
            {
                view.Focus(reason);
            }
        }

        bool Closed() const noexcept { return _closed; }

        // Only the layout adapter borrows this control. It is deliberately
        // not exposed through the legacy terminal/agent pane lookup.
        Control SplitControl() const
        {
            const auto view = _view.get();
            return requestDetach && !_closed && view && view.IsLoaded() && view.IsTabStop() ? view : nullptr;
        }
        uint64_t BindingGeneration() const noexcept { return _generation; }

        // These commands belong to this leaf, not to whichever pane obtains
        // focus before a queued click is delivered. No new terminal action is
        // exposed to ordinary tabs or the protocol.
        void AddHeaderAction(const Windows::UI::Xaml::Controls::Grid& header)
        {
            using namespace Windows::UI::Xaml;
            if (!requestDetach)
            {
                return;
            }
            const Controls::ColumnDefinition column;
            column.Width({ 1, GridUnitType::Auto });
            header.ColumnDefinitions().Append(column);
            Controls::Grid::SetColumn(header.FindName(L"PaneHeaderClose").as<Controls::Button>(), 3);
            const Controls::Button button;
            button.Content(box_value(L"回到后台"));
            button.Padding({ 5, 0, 5, 0 });
            button.MinHeight(0);
            button.Height(26);
            button.FontSize(12);
            button.AllowFocusOnInteraction(false);
            button.IsTabStop(false);
            Automation::AutomationProperties::SetAutomationId(button, L"PaneHeaderDetach");
            Automation::AutomationProperties::SetName(button, L"回到后台: " + title);
            button.Click([weak = get_weak()](auto&&, auto&&) {
                if (const auto self = weak.get(); self && self->requestDetach)
                {
                    self->requestDetach();
                }
            });
            Controls::Grid::SetColumn(button, 2);
            header.Children().Append(button);
        }

        Windows::UI::Xaml::Controls::MenuFlyoutItem TabAction()
        {
            if (!requestDetach)
            {
                return nullptr;
            }
            const Windows::UI::Xaml::Controls::MenuFlyoutItem item;
            item.Text(L"回到后台");
            Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(item, L"TabDetach");
            item.Click([weak = get_weak()](auto&&, auto&&) {
                if (const auto self = weak.get(); self && self->requestDetach)
                {
                    self->requestDetach();
                }
            });
            return item;
        }

        // Detach and rollback disarm close before removing any XAML. A normal
        // Hide never reaches this path: it keeps both control and binding.
        void Disarm() noexcept
        {
            _closeBinding = {};
            requestDetach = {};
            canSplit = {};
            _generation = 0;
            _view = {};
        }

        void Close()
        {
            if (std::exchange(_closed, true))
            {
                return;
            }
            // Retire even if XAML teardown fails. The owner rechecks the
            // exact generation at withdrawal, never just the session GUID.
            const auto retire = wil::scope_exit([notify = std::move(_closeBinding)]() noexcept {
                if (notify)
                {
                    try
                    {
                        notify();
                    }
                    CATCH_LOG()
                }
            });
            const auto view = _view.get();
            Disarm();
            if (view)
            {
                view.OwningHwnd(0);
                view.Close(); // A prepared control releases its presentation only.
            }
            root.Children().Clear();
        }

    private:
        weak_ref<Control> _view;
        uint64_t _generation{};
        std::function<void()> _closeBinding;
        bool _closed{};
    };
}
