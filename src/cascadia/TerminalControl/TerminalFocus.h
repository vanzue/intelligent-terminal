// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <winrt/Microsoft.Terminal.Control.h>
#include <winrt/Windows.UI.Xaml.Input.h>

namespace winrt::Microsoft::Terminal::Control
{
    // GotFocus is queued. Hiding and quickly revealing a split can deliver
    // the sibling's old notification after XAML already focused the target.
    // Check the original receiver: a search box can legitimately bubble a
    // focus event through an unfocused terminal or a pane's outer container.
    inline bool IsStaleTerminalFocus(const Windows::UI::Xaml::RoutedEventArgs& args)
    {
        namespace Xaml = Windows::UI::Xaml;
        const auto terminal = args ? args.OriginalSource().try_as<TermControl>() : nullptr;
        if (!terminal || terminal.FocusState() != Xaml::FocusState::Unfocused)
        {
            return false;
        }
        const auto root = terminal.XamlRoot();
        return !root || Xaml::Input::FocusManager::GetFocusedElement(root) != terminal;
    }
}
