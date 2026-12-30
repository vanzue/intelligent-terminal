// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Only disposable smoke presentations invoke these scripts. Each observes
// the viewer's own decoded image, never the owner's command line or clipboard.
namespace ControlUnitTests::ScreenLab
{
    inline void ShellWindow::exercise(const Sync::Image& image, const bool idle)
    {
        const auto& view = image.view;
        const auto contains = [&](const std::wstring_view value) {
            return std::ranges::any_of(image.lines, [&](const auto& line) { return line.text.find(value) != std::wstring::npos; });
        };
        const auto type = [&](std::wstring_view text) {
            for (const auto ch : text)
            {
                const auto vk = VkKeyScanW(ch);
                const auto scan = static_cast<uint16_t>(MapVirtualKeyW(LOBYTE(vk), MAPVK_VK_TO_VSC));
                character(ch, scan, HIBYTE(vk) & 1 ? SHIFT_PRESSED : 0, false);
            }
        };
        const auto pointer = [&](UINT message, int x, int y, int16_t delta = 0) {
            const POINT client{ x * _cell.width + _cell.width / 2, y * _cell.height + _cell.height / 2 + _banner };
            THROW_HR_IF(E_FAIL, !pointerMessage(message, client, delta, 0));
        };
        const auto replace = [&] { THROW_HR_IF(E_FAIL, !keyDown('R', 0x13, LEFT_CTRL_PRESSED | SHIFT_PRESSED)); };
        if (_workload == Presentation::StopSmoke)
        {
            // This window only. Hold the outer rectangle fixed, let Atlas
            // measure the new font, then check both resulting client grids.
            const auto changeDpi = [&](WORD dpi) {
                RECT r{};
                THROW_IF_WIN32_BOOL_FALSE(GetWindowRect(_window, &r));
                SendMessageW(_window, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), reinterpret_cast<LPARAM>(&r));
            };
            if (!_step && contains(L"U2> "))
            {
                changeDpi(144);
                ++_step;
            }
            else if (_step == 1 && view.columns < 88 && view.rows < 24)
            {
                changeDpi(96);
                ++_step;
            }
            else if (_step == 2 && view.columns == 88 && view.rows == 24)
            {
                // Auto-repeat is not a second confirmation. Changing focus
                // cancels a pending confirmation; composition blocks close.
                constexpr auto flags = LEFT_CTRL_PRESSED | SHIFT_PRESSED;
                keyDown('Q', 0x10, flags);
                keyDown('Q', 0x10, flags, true);
                focus(false);
                focus(true);
                _composing = true;
                SendMessageW(_window, WM_CLOSE, 0, 0);
                _composing = false;
                keyDown('Q', 0x10, flags);
                THROW_HR_IF(E_FAIL, closed());
                keyDown('Q', 0x10, flags);
                THROW_HR_IF(E_FAIL, !closed());
                ++_step;
            }
            return;
        }
        if (_workload == Presentation::InputSmoke)
        {
            // HeadlessConptyClient::receiveInteraction independently checks
            // every byte, including the final focus-out after this HWND exits.
            const auto returning = _binding == 4;
            if (!_step && contains(returning ? L"WRAP5" : L"ABxyE"))
            {
                focus(false);
                keyDown(VK_DOWN, 0x50, ENHANCED_KEY); // No focus: no input.
                focus(true);
                type(returning ? L"b" : L"a");
                keyDown(returning ? VK_DOWN : VK_UP, returning ? 0x50 : 0x48, ENHANCED_KEY);
                const auto x = returning ? 5 : 4;
                const auto y = returning ? 3 : 2;
                pointer(WM_LBUTTONDOWN, x, y);
                pointer(WM_LBUTTONUP, x, y);
                pointer(WM_MOUSEWHEEL, x, y, returning ? -WHEEL_DELTA : WHEEL_DELTA);
                commit(L"\u4e2d\u6587");
                ++_step;
            }
            else if (_step == 1 && contains(returning ? L"ACK-B" : L"ACK-A"))
            {
                if (returning)
                {
                    SendMessageW(_window, WM_CLOSE, 0, 0);
                }
                else
                {
                    replace();
                }
                ++_step;
            }
            return;
        }
        const auto partial = contains(L"U2> $word='\u4e2d\u6587'") && view.cursor.x == 16;
        const auto bottom = view.top + view.rows == view.bufferHeight;
        if (_binding == 2)
        {
            switch (_step)
            {
            case 0:
                if (contains(L"U2-READY-") && contains(L"U2> "))
                {
                    // The arrow must reach PSReadLine: appending 4 would make
                    // 04, not 40. Keep a random value only in this runspace.
                    type(L"$global:u2Count=0");
                    keyDown(VK_LEFT, 0x4b, ENHANCED_KEY);
                    type(L"4");
                    keyDown(VK_END, 0x4f, ENHANCED_KEY);
                    type(L";$global:u2Id=[guid]::NewGuid().ToString('N');cd nested;1..55|%{'ROW'+$_};'SE'+'ED:'+$u2Count+':'+$u2Id\r");
                    ++_step;
                }
                break;
            case 1:
                for (uint16_t y = 0; y < view.rows; ++y)
                {
                    if (image.lines[y].text.starts_with(L"SEED:40:") && bottom)
                    {
                        pointer(WM_LBUTTONDOWN, 0, y);
                        pointer(WM_MOUSEMOVE, 4, y);
                        pointer(WM_LBUTTONUP, 4, y);
                        ++_step;
                        break;
                    }
                }
                break;
            case 2:
                if (std::ranges::any_of(image.lines, [](const auto& row) { return row.text.starts_with(L"SEED:40:") && !row.selectionStart && row.selectionEnd >= 4; }))
                {
                    pointer(WM_MOUSEWHEEL, 1, 1, WHEEL_DELTA);
                    ++_step;
                }
                break;
            case 3:
                if (!bottom)
                {
                    pointer(WM_MOUSEWHEEL, 1, 1, -WHEEL_DELTA);
                    ++_step;
                }
                break;
            case 4:
                if (bottom)
                {
                    // Three WM_SIZEs in the same turn must result in one
                    // native resize, to the final measured client rectangle.
                    for (const auto cols : { 96, 112, 104 })
                    {
                        fitWindow({ static_cast<uint16_t>(cols), 28 });
                    }
                    ++_step;
                }
                break;
            case 5:
                if (view.columns == 104 && view.rows == 28 && contains(L"U2> "))
                {
                    type(L"'SI'+'ZE:'+[Console]::WindowWidth+'x'+[Console]::WindowHeight\r");
                    ++_step;
                }
                break;
            case 6:
                if (contains(L"SIZE:104x28") && contains(L"U2> "))
                {
                    type(L"$word='");
                    commit(L"\u4e2d\u6587");
                    type(L"'");
                    ++_step;
                }
                break;
            case 7:
                if (partial)
                {
                    replace();
                    ++_step;
                }
                break;
            }
        }
        else if (_binding == 4)
        {
            // Do not respond with the edit on a frame acknowledgement. An
            // idle shell must receive input even if no new screen is sent.
            if (!_step && idle && partial && view.columns == 104 && view.rows == 28)
            {
                type(L";$global:u2Count++;'BA'+'CK:'+$word+':'+$u2Count+':'+$PID+':'+$u2Id;Wait-U2 Z\r");
                ++_step;
            }
            else if (_step == 1 && contains(L"U2-WAIT-Z-41-") && contains(L"BACK:\u4e2d\u6587:41:"))
            {
                SendMessageW(_window, WM_CLOSE, 0, 0);
                ++_step;
            }
        }
        else if (_binding == 6 && !_step && contains(L"U2-DONE-Z-42-") && contains(L"U2> "))
        {
            type(L"'EN'+'D:'+$PID+':'+$word+':'+$u2Count+':'+$u2Id+':'+(Split-Path $PWD -Leaf);exit 37\r");
            ++_step;
        }
    }
}
