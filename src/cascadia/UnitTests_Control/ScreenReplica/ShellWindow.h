// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "Channel.h"
#include <imm.h>
#include <windowsx.h>

namespace ControlUnitTests::ScreenLab
{
    // Input is local to the shell HWND. In particular Space, D, R, Escape and
    // F5 are ordinary shell keys, not the counter demonstration's shortcuts.
    class ShellWindow final
    {
    public:
        void initialize(HWND hwnd, const til::size cell, const int banner, const Slot& slot)
        {
            _window = hwnd;
            _cell = cell;
            _banner = banner;
            _size = slot.initial;
            _binding = slot.stream.generation;
            _smoke = simulatedInput(slot.presentation);
            _workload = slot.presentation;
            fitWindow(_size);
        }

        bool active() const noexcept { return _window != nullptr; }
        bool closed() const noexcept { return _queue.closed(); }
        int takeDpi() noexcept { return _composing || closed() ? 0 : std::exchange(_pendingDpi, 0); }
        bool takeRedraw() noexcept { return !closed() && std::exchange(_redraw, false); }
        void rescaled(til::size cell) noexcept
        {
            _cell = cell;
            sizeChanged();
        }
        const wchar_t* hint() const noexcept
        {
            if (_smoke)
            {
                return L"Fixed input test    |    This window ignores desktop input.";
            }
            if (_queue.closed())
            {
                return L"Finishing this view...";
            }
            if (_composing)
            {
                return L"Finish composing before closing or replacing this window.";
            }
            if (_confirmUntil >= GetTickCount64())
            {
                return L"Press Ctrl+Shift+Q again within 5 seconds to end this PowerShell session.";
            }
            if (!_ready)
            {
                return L"Waiting for a visible Atlas frame. Input paused. Click the window or press Ctrl+Shift+F5 to redraw.";
            }
            if (!_focused)
            {
                return L"Click inside the terminal to type.     Ctrl+Shift+F5   redraw     X   detach     |     15 min lab";
            }
            return L"Ctrl+Shift+R   replace viewer     Ctrl+Shift+F5   redraw     X   detach     exit   finish     |     15 min lab";
        }

        void displayed(const Sync::Replica& replica, const bool submitted)
        {
            if (closed())
            {
                return;
            }
            if (!submitted)
            {
                focus(false);
                _ready = false;
                return;
            }
            const auto& view = replica.current().view;
            _queue.presented({ replica.revision(), { view.columns, view.rows }, view.top, view.alternate });
            if (!std::exchange(_ready, true))
            {
                sizeChanged(); // May have been resized before the first visible frame.
            }
            _caret = { view.cursor.x * _cell.width, _banner + std::clamp(view.cursor.y - view.top, 0, view.rows - 1) * _cell.height };
            focus(_smoke || GetFocus() == _window || IsChild(_window, GetFocus()));
        }

        void publish(Slot& slot, const Sync::Replica& replica)
        {
            if (_smoke && _ready && !closed())
            {
                exercise(replica.current(), slot.request == Request::Poll);
            }
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW), _queue.overflowed());
            THROW_HR_IF(E_UNEXPECTED, !_queue.publish(slot.input, slot.stream, slot.accepted));
        }

        // Called for this window and its Atlas child only. Consume translated
        // special keys before TranslateMessage can generate a second WM_CHAR.
        bool pretranslate(const MSG& msg) noexcept
        {
            if (!active() || (msg.hwnd != _window && !IsChild(_window, msg.hwnd)))
            {
                return false;
            }
            if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN)
            {
                if (_smoke || closed())
                {
                    return true;
                }
                if (_composing || msg.wParam == VK_PROCESSKEY || (msg.message == WM_SYSKEYDOWN && msg.wParam == VK_F4))
                {
                    return false;
                }
                return keyDown(static_cast<uint16_t>(msg.wParam), static_cast<uint16_t>((msg.lParam >> 16) & 0xff), modifiers(msg.lParam), (msg.lParam & (1ll << 30)) != 0);
            }
            if (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONUP || msg.message == WM_MOUSEMOVE || msg.message == WM_MOUSEWHEEL)
            {
                if (msg.message == WM_LBUTTONDOWN && !_smoke && !closed() && !_composing)
                {
                    _redraw = true;
                }
                if (_smoke || closed() || !_ready || _composing || _pendingDpi)
                {
                    return true;
                }
                POINT p{ GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam) };
                MapWindowPoints(msg.message == WM_MOUSEWHEEL ? nullptr : msg.hwnd, _window, &p, 1);
                return pointerMessage(msg.message, p, GET_WHEEL_DELTA_WPARAM(msg.wParam), modifiers(0));
            }
            return false;
        }

        std::optional<LRESULT> message(UINT message, WPARAM value, LPARAM param) noexcept
        {
            if (!active())
            {
                return {};
            }
            switch (message)
            {
            case WM_CLOSE:
                if (!_composing)
                {
                    finish(Kind::Detach);
                }
                return 0;
            case WM_TIMER:
                if (value == 1)
                {
                    KillTimer(_window, 1);
                    _confirmUntil = 0;
                    InvalidateRect(_window, nullptr, FALSE);
                }
                return 0;
            case WM_SETFOCUS:
            case WM_KILLFOCUS:
                if (!_smoke)
                {
                    _redraw |= message == WM_SETFOCUS;
                    focus(message == WM_SETFOCUS);
                    InvalidateRect(_window, nullptr, FALSE);
                }
                break;
            case WM_CAPTURECHANGED:
                cancelDrag();
                break;
            case WM_DPICHANGED:
            {
                // Use the suggested window rectangle but measure the refreshed
                // font outside WndProc. Never rescale the old Atlas pixels.
                _pendingDpi = HIWORD(value);
                cancelDrag();
                const auto& r = *reinterpret_cast<const RECT*>(param);
                SetWindowPos(_window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_NOZORDER);
                return 0;
            }
            case WM_DISPLAYCHANGE:
            case WM_SHOWWINDOW:
                _redraw = !_smoke;
                break;
            case WM_SIZE:
                if (value != SIZE_MINIMIZED)
                {
                    _redraw = !_smoke;
                    sizeChanged();
                }
                break;
            case WM_GETMINMAXINFO:
            {
                RECT r{ 0, 0, Interaction::MinCols * _cell.width, Interaction::MinRows * _cell.height + _banner };
                AdjustWindowRectExForDpi(&r, static_cast<DWORD>(GetWindowLongPtrW(_window, GWL_STYLE)), FALSE, 0, GetDpiForWindow(_window));
                auto& limits = *reinterpret_cast<MINMAXINFO*>(param);
                limits.ptMinTrackSize = { r.right - r.left, r.bottom - r.top };
                if (_smoke)
                {
                    // Small remote desktops can clamp even programmatic
                    // SetWindowPos. The native oracle requires exactly 120x40.
                    limits.ptMaxTrackSize.x = std::max<LONG>(limits.ptMaxTrackSize.x, limits.ptMinTrackSize.x + (Interaction::MaxCols - Interaction::MinCols) * _cell.width);
                    limits.ptMaxTrackSize.y = std::max<LONG>(limits.ptMaxTrackSize.y, limits.ptMinTrackSize.y + (Interaction::MaxRows - Interaction::MinRows) * _cell.height);
                }
                return 0;
            }
            case WM_SYSCHAR:
                if (value == VK_SPACE)
                {
                    break; // Preserve the system menu.
                }
                [[fallthrough]];
            case WM_CHAR:
                if (_focused && !_smoke && !_composing && !closed())
                {
                    const auto scan = static_cast<uint16_t>((param >> 16) & 0xff);
                    for (unsigned i = 0; i < LOWORD(param); ++i)
                    {
                        character(static_cast<wchar_t>(value), scan, modifiers(param), false);
                    }
                }
                return 0;
            case WM_UNICHAR:
                if (value == UNICODE_NOCHAR)
                {
                    return TRUE;
                }
                if (_focused && !_smoke && !_composing && !closed() && value <= 0x10ffff && Interaction::scalar(static_cast<uint32_t>(value)))
                {
                    _queue.push({ Kind::Character, 0, static_cast<uint32_t>(value) });
                }
                return 0;
            case WM_IME_STARTCOMPOSITION:
                if (_focused && !_smoke && !closed())
                {
                    _composing = true;
                    if (const auto context = ImmGetContext(_window))
                    {
                        COMPOSITIONFORM composition{ CFS_POINT, _caret, {} };
                        CANDIDATEFORM candidates{ 0, CFS_CANDIDATEPOS, { _caret.x, _caret.y + _cell.height }, {} };
                        ImmSetCompositionWindow(context, &composition);
                        ImmSetCandidateWindow(context, &candidates);
                        ImmReleaseContext(_window, context);
                    }
                    InvalidateRect(_window, nullptr, FALSE);
                }
                break;
            case WM_IME_COMPOSITION:
                if (param & GCS_RESULTSTR)
                {
                    if (_focused && !_smoke && !closed())
                    {
                        if (const auto context = ImmGetContext(_window))
                        {
                            wchar_t text[512];
                            const auto size = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
                            if (size > 0 && static_cast<size_t>(size) <= sizeof(text) && size % sizeof(wchar_t) == 0 &&
                                ImmGetCompositionStringW(context, GCS_RESULTSTR, text, sizeof(text)) == size)
                            {
                                commit({ text, static_cast<size_t>(size) / sizeof(wchar_t) });
                            }
                            ImmReleaseContext(_window, context);
                        }
                    }
                    return 0; // Don't let DefWindowProc synthesize duplicate IME characters.
                }
                break;
            case WM_IME_ENDCOMPOSITION:
                _composing = false;
                sizeChanged();
                InvalidateRect(_window, nullptr, FALSE);
                break;
            }
            return {};
        }

    private:
        using Kind = Interaction::Kind;

        static uint16_t modifiers(const LPARAM param) noexcept
        {
            uint16_t result = (param & (1ll << 24)) ? ENHANCED_KEY : 0;
            for (auto [key, flag] : { std::pair{ VK_SHIFT, SHIFT_PRESSED }, { VK_LCONTROL, LEFT_CTRL_PRESSED }, { VK_RCONTROL, RIGHT_CTRL_PRESSED }, { VK_LMENU, LEFT_ALT_PRESSED }, { VK_RMENU, RIGHT_ALT_PRESSED } })
            {
                if (GetKeyState(key) < 0)
                {
                    result |= static_cast<uint16_t>(flag);
                }
            }
            if (GetKeyState(VK_CAPITAL) & 1)
            {
                result |= CAPSLOCK_ON;
            }
            if (GetKeyState(VK_NUMLOCK) & 1)
            {
                result |= NUMLOCK_ON;
            }
            return result;
        }

        void cancelDrag() noexcept
        {
            // Balance the button while this generation is still focused.
            // ReleaseCapture can synchronously cause WM_CAPTURECHANGED.
            if (std::exchange(_dragging, false))
            {
                _queue.push(_release);
            }
            if (!_smoke && GetCapture() == _window)
            {
                ReleaseCapture();
            }
        }

        void focus(const bool value) noexcept
        {
            if (closed() || _focused == value || (value && !_ready))
            {
                return;
            }
            if (!value)
            {
                cancelDrag();
                _high = 0;
                _confirmUntil = 0;
            }
            _focused = value;
            _queue.push({ value ? Kind::Focus : Kind::Blur });
        }

        void finish(Kind action) noexcept
        {
            if (!_composing && !closed())
            {
                cancelDrag();
                _queue.push({ action });
                InvalidateRect(_window, nullptr, FALSE);
            }
        }

        void character(wchar_t unit, uint16_t scan, uint16_t flags, bool committed) noexcept
        {
            uint32_t scalar = unit;
            const auto first = std::exchange(_high, wchar_t{});
            if (unit >= 0xd800 && unit <= 0xdbff)
            {
                _high = unit;
                return;
            }
            if (unit >= 0xdc00 && unit <= 0xdfff)
            {
                if (!first)
                {
                    return;
                }
                scalar = 0x10000u + ((first - 0xd800u) << 10) + unit - 0xdc00u;
            }
            _queue.push({ committed ? Kind::Commit : Kind::Character, flags, scalar, scan });
        }

        void commit(const std::wstring_view text) noexcept
        {
            _high = 0;
            for (const auto unit : text)
            {
                character(unit, 0, 0, true);
            }
            _high = 0;
        }

        bool keyDown(uint16_t vk, uint16_t scan, uint16_t flags, bool repeated = false) noexcept
        {
            if ((flags & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) && (flags & SHIFT_PRESSED) && !(flags & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) && (vk == 'R' || vk == 'Q' || vk == VK_F5))
            {
                if (vk == VK_F5)
                {
                    _redraw = true;
                    return true;
                }
                if (!repeated && _focused)
                {
                    if (vk == 'R')
                    {
                        finish(Kind::Replace);
                    }
                    else if (_confirmUntil >= GetTickCount64())
                    {
                        finish(Kind::Stop);
                    }
                    else
                    {
                        _confirmUntil = GetTickCount64() + 5000;
                        SetTimer(_window, 1, 5000, nullptr);
                        InvalidateRect(_window, nullptr, FALSE);
                    }
                }
                return true;
            }
            if (!Interaction::specialKey(vk))
            {
                return false;
            }
            if (_focused)
            {
                _queue.push({ Kind::Key, flags, vk, scan });
            }
            return true; // No second WM_CHAR for Tab or navigation keys.
        }

        bool pointerMessage(UINT message, POINT p, int16_t delta, uint16_t flags) noexcept
        {
            p.y -= _banner;
            const auto grid = _queue.frame().grid;
            if (!_dragging && (p.x < 0 || p.y < 0 || p.x >= grid.columns * _cell.width || p.y >= grid.rows * _cell.height))
            {
                return false;
            }
            const auto x = static_cast<uint16_t>(std::clamp<int>(p.x / _cell.width, 0, grid.columns - 1));
            const auto y = static_cast<uint16_t>(std::clamp<int>(p.y / _cell.height, 0, grid.rows - 1));
            if (message == WM_LBUTTONDOWN)
            {
                if (!_smoke)
                {
                    SetFocus(_window);
                }
                if (_focused)
                {
                    if (!_smoke)
                    {
                        SetCapture(_window);
                    }
                    _dragging = true;
                    _release = { Kind::Release, flags, 0, 0, x, y };
                    _queue.push({ Kind::Press, flags, 0, 0, x, y });
                }
            }
            else if (message == WM_MOUSEWHEEL && _focused && delta)
            {
                _queue.push({ Kind::Wheel, flags, 0, 0, x, y, delta });
            }
            else if (_dragging && message == WM_LBUTTONUP)
            {
                _release = { Kind::Release, flags, 0, 0, x, y };
                cancelDrag();
            }
            else if (_dragging && message == WM_MOUSEMOVE)
            {
                _release = { Kind::Release, flags, 0, 0, x, y };
                _queue.push({ Kind::Drag, flags, 0, 0, x, y });
            }
            return true;
        }

        void fitWindow(const Interaction::Grid grid)
        {
            // Keep the retained grid when possible. A manual view also has
            // to fit the monitor: measure any reduction from the real client
            // rect, not from an assumed caption height or estimated DPI.
            THROW_HR_IF(E_BOUNDS, !grid.valid());
            RECT r{ 0, 0, grid.columns * _cell.width, grid.rows * _cell.height + _banner };
            THROW_IF_WIN32_BOOL_FALSE(AdjustWindowRectExForDpi(&r, static_cast<DWORD>(GetWindowLongPtrW(_window, GWL_STYLE)), FALSE, 0, GetDpiForWindow(_window)));
            MONITORINFO monitor{ sizeof(monitor) };
            THROW_IF_WIN32_BOOL_FALSE(GetMonitorInfoW(MonitorFromWindow(_window, MONITOR_DEFAULTTONEAREST), &monitor));
            const auto& work = monitor.rcWork;
            const auto width = _smoke ? r.right - r.left : std::min(r.right - r.left, work.right - work.left);
            const auto height = _smoke ? r.bottom - r.top : std::min(r.bottom - r.top, work.bottom - work.top);
            const auto left = work.left + std::max<LONG>(0, (work.right - work.left - width) / 2);
            const auto top = work.top + std::max<LONG>(0, (work.bottom - work.top - height) / 2);
            THROW_IF_WIN32_BOOL_FALSE(SetWindowPos(_window, nullptr, left, top, width, height, SWP_NOACTIVATE | SWP_NOZORDER));
        }

        void sizeChanged() noexcept
        {
            RECT rect{};
            if (!_ready || _composing || _pendingDpi || closed() || IsIconic(_window) || !GetClientRect(_window, &rect))
            {
                return;
            }
            const Interaction::Grid size{
                static_cast<uint16_t>(std::min<int>(rect.right / _cell.width, Interaction::MaxCols)),
                static_cast<uint16_t>(std::clamp<int>((rect.bottom - _banner) / _cell.height, 0, Interaction::MaxRows))
            };
            if (size.valid() && size != _size)
            {
                cancelDrag();
                _size = size;
                _queue.push({ Kind::Resize, 0, 0, 0, size.columns, size.rows });
            }
        }

        void exercise(const Sync::Image& image, bool idle);

        Interaction::Queue _queue;
        Interaction::Event _release;
        Interaction::Grid _size;
        HWND _window{};
        til::size _cell{};
        int _banner{}, _pendingDpi{};
        POINT _caret{};
        uint64_t _binding{}, _confirmUntil{};
        unsigned _step{};
        wchar_t _high{};
        Presentation _workload{};
        bool _smoke{}, _focused{}, _ready{}, _dragging{}, _composing{}, _redraw{};
    };
}

#include "ShellExercise.h"
