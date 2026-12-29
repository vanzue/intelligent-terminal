// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ColdBindTrace.h"
#include "../../TerminalApp/ContentManager.h"

namespace winrt::TerminalApp::implementation
{
    // B7: the tab selection, XAML focus owner, TSF provider and debounced
    // terminal reports are separate observations. Never focus a desktop HWND.
    struct ColdBindFocus
    {
        using Control = Microsoft::Terminal::Control::TermControl;
        using Action = ColdBindTrace::TextAction;
        using FocusState = Windows::UI::Xaml::FocusState;

        bool enabled{};
        unsigned reports{}; // in, out to shell, back in, out on detach, per view
        unsigned restored{};
        weak_ref<Control> shell;
        wil::unique_event sampled;

        // Invoking a XAML button can move focus. While measuring focus, the
        // UIA reader only acknowledges the exact observation, with no payload.
        void arm(const ContentManager::IndependentBinding& binding, const wchar_t* phase)
        {
            THROW_HR_IF(E_UNEXPECTED, sampled);
            const auto name = fmt::format(L"Local\\WT.ColdBind.{}.{}.{}", to_hstring(binding.sessionId).c_str(), binding.generation, phase);
            sampled.create(wil::EventOptions::None, name.c_str());
        }

        bool acknowledged()
        {
            if (!sampled.wait(0))
            {
                return false;
            }
            sampled.reset();
            return true;
        }

        unsigned gains() const noexcept { return (reports + 1) / 2; }

        static bool focused(const Control& control)
        {
            const auto root = control.XamlRoot();
            return root && control.FocusState() != FocusState::Unfocused && Windows::UI::Xaml::Input::FocusManager::GetFocusedElement(root) == control;
        }

        static bool textOwner(const Control& control, const bool expected)
        {
            const auto hr = coldTrace().textInput(control, expected ? Action::Active : Action::Inactive);
            THROW_IF_FAILED(hr); // In particular, don't detach over unresolved composition.
            return hr == S_OK;
        }

        bool shellFocused(const Control& current) const
        {
            const auto original = shell.get();
            THROW_HR_IF(RO_E_CLOSED, !original || original != current);
            return focused(original) && textOwner(original, true);
        }

        void request(const Control& view) const
        {
            THROW_HR_IF(E_UNEXPECTED, !enabled || !textOwner(view, false));
            view.IsTabStop(true);
            THROW_HR_IF(E_FAIL, !view.Focus(FocusState::Programmatic));
        }

        // Observe the asynchronous focus report, not an arbitrary delay. A
        // duplicate write or an unrelated focus acquisition is never a pass.
        bool arrived(const Control& view, bool entering, unsigned inputs, unsigned& writes)
        {
            const auto& trace = coldTrace();
            if (focused(view) != entering || !textOwner(view, entering) || trace.inputs < inputs + 1 || trace.writes < writes + 1)
            {
                return false;
            }
            ++reports;
            ++writes;
            THROW_HR_IF(E_UNEXPECTED, trace.focus != gains() || trace.inputs != inputs + 1 || trace.writes != writes);
            return true;
        }

        static void verifySelection(const Control& view, const ColdBindTrace& trace)
        {
            const auto expected = !trace.returning ? L"ABxyE" : trace.reflowed ? L"WRAP5" : L"NEW42";
            THROW_HR_IF(E_FAIL, !view.HasSelection() || view.HasMultiLineSelection() || view.SelectedText(false) != expected);
        }

        static void drag(const Microsoft::Terminal::Control::ControlInteractivity& content, const Control& view, const ColdBindTrace& trace)
        {
            using Buttons = Microsoft::Terminal::Control::MouseButtonState;
            using Point = Microsoft::Terminal::Core::Point;
            const auto cell = content.Core().FontSize();
            const auto column = trace.returning ? 5 : 4;
            const auto row = !trace.returning ? 2 : trace.reflowed ? 6 : 3;
            const auto point = [&](int x) -> Point {
                return { static_cast<int>(cell.Width * x), static_cast<int>(cell.Height * (row + 0.5f)) };
            };
            // Shift selects locally even in SGR mouse mode. Do not copy.
            THROW_HR_IF(E_FAIL, view.HasSelection() || !focused(view));
            content.PointerPressed(1, Buttons::IsLeftButtonDown, WM_LBUTTONDOWN, 1, { SHIFT_PRESSED }, point(column));
            content.PointerMoved(1, Buttons::IsLeftButtonDown, WM_MOUSEMOVE, { SHIFT_PRESSED }, point(column + 5));
            content.PointerReleased(1, {}, WM_LBUTTONUP, { SHIFT_PRESSED }, point(column + 5));
            verifySelection(view, trace);
        }
    };
}
