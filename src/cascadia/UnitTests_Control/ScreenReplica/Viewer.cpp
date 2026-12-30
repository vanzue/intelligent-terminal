// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

// Both standalone TS5 clients use the same host, transport and replica.
// Neither executable contains a terminal session or parses a VT stream.
#ifdef WT_TEST_SCREEN_REPLICA
#include "../../../renderer/atlas/pch.h"
#define USE_INTERVAL_TREE_NAMESPACE
#include <IntervalTree.h>
#include "AtlasSurface.h"
#include "ShellWindow.h"
#else
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <chrono>
#include <memory>
#include <utility>
#include "Channel.h"

using namespace ControlUnitTests::ScreenLab;

namespace
{
    constexpr int CellWidth = 10;
    constexpr int CellHeight = 21;
    constexpr int Banner = 62;

#ifndef WT_TEST_SCREEN_REPLICA
    class Surface final
    {
    public:
        Surface() = default;
        Surface(const Surface&) = delete;
        Surface& operator=(const Surface&) = delete;
        ~Surface()
        {
            if (dc)
            {
                DeleteDC(dc);
            }
            if (bitmap)
            {
                DeleteObject(bitmap);
            }
            for (const auto font : fonts)
            {
                if (font)
                {
                    DeleteObject(font);
                }
            }
        }

        bool paint(const Sync::Image& image)
        {
            const auto& view = image.view;
            if (view.columns > 160 || view.rows > 60 || !view.rows)
            {
                return false;
            }
            if (!dc)
            {
                width = view.columns * CellWidth;
                height = view.rows * CellHeight;
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = width;
                info.bmiHeader.biHeight = -height;
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                dc = CreateCompatibleDC(nullptr);
                bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
                if (!dc || !bitmap || !SelectObject(dc, bitmap))
                {
                    return false;
                }
                for (unsigned i = 0; i < std::size(fonts); ++i)
                {
                    fonts[i] = CreateFontW(-17, 0, 0, 0, i & 1 ? FW_BOLD : FW_NORMAL, i >> 1, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FIXED_PITCH, L"Consolas");
                    if (!fonts[i])
                    {
                        return false;
                    }
                }
            }
            if (width != view.columns * CellWidth || height != view.rows * CellHeight)
            {
                return false;
            }
            PatBlt(dc, 0, 0, width, height, BLACKNESS);
            for (int y = 0; y < view.rows; ++y)
            {
                const auto& row = image.lines[y];
                const auto cell = row.rendition ? 2 * CellWidth : CellWidth;
                int x{};
                for (const auto& run : row.runs)
                {
                    SelectObject(dc, fonts[(run.attributes & 2) | (run.bold ? 1 : 0)]);
                    SetTextColor(dc, run.foreground & 0xffffff);
                    while (x < run.end)
                    {
                        const auto begin = x++;
                        const auto glyph = row.glyph(begin);
                        while (static_cast<size_t>(x) < row.width() && row.glyph(x).empty())
                        {
                            ++x;
                        }
                        RECT r{ begin * cell, y * CellHeight, x * cell, (y + 1) * CellHeight };
                        const auto selected = begin < row.selectionEnd && x > row.selectionStart;
                        SetBkColor(dc, (selected ? view.selectionColor : run.background) & 0xffffff);
                        if (!ExtTextOutW(dc, r.left, r.top, ETO_CLIPPED | ETO_OPAQUE, &r, glyph.data(), static_cast<UINT>(glyph.size()), nullptr))
                        {
                            return false;
                        }
                        if (run.attributes & 0x1c0)
                        {
                            r.top = r.bottom - 2;
                            SetDCBrushColor(dc, run.underline & 0xffffff);
                            FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                        }
                    }
                }
            }
            const auto& cursor = view.cursor;
            if (cursor.visible && cursor.y >= view.top && cursor.y < view.top + view.rows)
            {
                const auto y = cursor.y - view.top;
                const auto x = cursor.x * CellWidth * (image.lines[y].rendition ? 2 : 1);
                RECT r{ x, y * CellHeight, x + (cursor.shape == 1 ? 2 : CellWidth), (y + 1) * CellHeight };
                if (cursor.shape == 2 || cursor.shape == 5)
                {
                    r.top = r.bottom - 2;
                }
                InvertRect(dc, &r);
            }
            return GdiFlush() != FALSE;
        }

        std::span<const uint32_t> pixels() const noexcept
        {
            return { static_cast<const uint32_t*>(bits), static_cast<size_t>(width) * height };
        }

        HDC dc{};
        int width{}, height{};

    private:
        HBITMAP bitmap{};
        HFONT fonts[4]{};
        void* bits{};
    };

    bool recreate(const Sync::Image& image)
    {
        std::vector<uint32_t> original;
        {
            Surface before;
            if (!before.paint(image))
            {
                return false;
            }
            const auto pixels = before.pixels();
            original.assign(pixels.begin(), pixels.end());
        }
        Surface after;
        return after.paint(image) && std::ranges::equal(original, after.pixels()) &&
               std::ranges::any_of(original, [&](uint32_t pixel) { return pixel != original.front(); });
    }

#endif

    struct Display
    {
        HWND window{};
#ifdef WT_TEST_SCREEN_REPLICA
        std::unique_ptr<AtlasSurface> surface;
        ShellWindow shell;
        bool resetPending{};

        // Fixed automation only. A visible cursor somewhere on a black
        // buffer cannot prove the prompt or a colored token was rendered.
        uint32_t promptInk(const Sync::Image& image) const
        {
            const auto& pixels = surface->pixels();
            const auto a = surface->receipt();
            const auto y = image.view.cursor.y - image.view.top;
            THROW_HR_IF(E_UNEXPECTED, y < 0 || y >= image.view.rows || pixels.size() != static_cast<size_t>(a.width) * a.height);
            const auto& row = image.lines[y];
            THROW_HR_IF(E_UNEXPECTED, !row.text.starts_with(L"U2> $word='\u4e2d\u6587'") || image.view.cursor.x != 16);
            uint32_t count{};
            for (uint32_t x = 0; x < 16; ++x)
            {
                if (row.glyph(x).empty() || row.glyph(x) == L" ")
                {
                    continue;
                }
                const auto end = (x + 1 < 16 && row.glyph(x + 1).empty() ? x + 2 : x + 1) * a.cellWidth;
                const auto top = y * a.cellHeight;
                bool ink{};
                for (auto py = top; py < top + a.cellHeight && !ink; ++py)
                {
                    for (auto px = x * a.cellWidth; px < end; ++px)
                    {
                        const auto pixel = pixels[py * a.width + px];
                        // The fixed dark background is below 64 on all channels.
                        ink |= std::max({ GetBValue(pixel), GetGValue(pixel), GetRValue(pixel) }) >= 64;
                    }
                }
                count += ink;
            }
            return count;
        }

        void recoverIfRequested()
        {
            // Run outside WndProc. A quiet terminal needs no new publication
            // to re-create its presentation resources.
            if (std::exchange(resetPending, false) && surface && surface->receipt().revision)
            {
                surface->recover();
                paints = surface->receipt().visible;
                InvalidateRect(window, nullptr, FALSE);
            }
        }
#else
        std::unique_ptr<Surface> surface;
#endif
        bool paused{}, skip{}, replacing{};
        unsigned repairs{}, snapshots{}, paints{}, skipped{};
        std::wstring caption;

        ~Display()
        {
            if (window && IsWindow(window))
            {
                DestroyWindow(window);
            }
        }

        void action(const WPARAM key) noexcept
        {
            if (key == VK_ESCAPE || key == 'R')
            {
                replacing = key == 'R';
                DestroyWindow(window);
                return;
            }
#ifdef WT_TEST_SCREEN_REPLICA
            if (key == VK_F5)
            {
                resetPending = true;
            }
#endif
            if (key == VK_SPACE)
            {
                paused = !paused;
            }
            if (key == 'D')
            {
                skip = true;
            }
            InvalidateRect(window, nullptr, FALSE);
        }

        // Exercise the same display actions without any desktop input. Wait
        // for real paints and each repair before requesting the next change.
        void exercise(const uint64_t generation) noexcept
        {
            if (generation != 2)
            {
                if (paints >= 4)
                {
                    action(VK_ESCAPE);
                }
            }
            else if (paints >= 3 && !paused && !skipped)
            {
                action(VK_SPACE);
            }
            else if (paused && skipped >= 3)
            {
                action(VK_SPACE);
            }
            else if (repairs == 1 && snapshots == 2 && skipped == 3)
            {
                action('D');
            }
            else if (repairs == 2 && snapshots == 3 && paints >= 5)
            {
#ifdef WT_TEST_SCREEN_REPLICA
                if (!surface->receipt().recoveries)
                {
                    action(VK_F5);
                    return;
                }
#endif
                action('R');
            }
        }

        static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM key, LPARAM param) noexcept
        {
            if (message == WM_NCCREATE)
            {
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(param)->lpCreateParams));
            }
            if (const auto self = reinterpret_cast<Display*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
            {
#ifdef WT_TEST_SCREEN_REPLICA
                if (const auto result = self->shell.message(message, key, param))
                {
                    return *result;
                }
                const auto counter = !self->shell.active();
#else
                constexpr bool counter = true;
#endif
                if (counter && message == WM_KEYDOWN && !(param & (1ll << 30)))
                {
                    self->action(key);
                    return 0;
                }
                if (message == WM_PAINT)
                {
                    PAINTSTRUCT ps{};
                    const auto dc = BeginPaint(hwnd, &ps);
                    RECT r{};
                    GetClientRect(hwnd, &r);
                    SetDCBrushColor(dc, RGB(23, 29, 44));
                    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                    SetBkMode(dc, TRANSPARENT);
                    SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
                    SetTextColor(dc, RGB(130, 220, 245));
                    const auto status = self->paused ? L"PAUSED  /  Owner still running" : self->caption.c_str();
                    TextOutW(dc, 14, 10, status, lstrlenW(status));
                    SetTextColor(dc, RGB(217, 225, 240));
#ifdef WT_TEST_SCREEN_REPLICA
                    const auto hint = self->shell.active() ? self->shell.hint() : L"SPACE   freeze / resume      D   drop one frame      F5   rebuild Atlas      R   replace viewer      ESC   close      |      Read only";
#else
                    const auto hint = L"SPACE   freeze / resume         D   drop one frame         R   replace viewer process         ESC   close         |         Read only";
#endif
                    TextOutW(dc, 14, 33, hint, lstrlenW(hint));
#ifndef WT_TEST_SCREEN_REPLICA
                    const auto& s = self->surface;
                    if (s && r.right > 0 && r.bottom > Banner && StretchBlt(dc, 0, Banner, r.right, r.bottom - Banner, s->dc, 0, 0, s->width, s->height, SRCCOPY))
                    {
                        ++self->paints;
                    }
#endif
                    EndPaint(hwnd, &ps);
                    return 0;
                }
                if (message == WM_DESTROY)
                {
                    PostQuitMessage(0);
                    return 0;
                }
            }
            return DefWindowProcW(hwnd, message, key, param);
        }

        bool open(const Slot& slot)
        {
            if (slot.presentation == Presentation::Shell)
            {
                if (!SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
                {
                    return false;
                }
            }
            else
            {
                SetProcessDPIAware();
            }
            WNDCLASSW wc{};
            wc.lpfnWndProc = &proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"WT.ScreenReplica.TS5";
            if (!RegisterClassW(&wc))
            {
                return false;
            }
#ifdef WT_TEST_SCREEN_REPLICA
            const auto name = slot.presentation == Presentation::InputSmoke ? L"TS5c  /  Native input test" : (interactive(slot.presentation) ? L"TS5c.1  /  PowerShell 7 + Atlas" : L"TS5b  /  Atlas");
            const DWORD style = WS_CLIPCHILDREN | (interactive(slot.presentation) ? WS_OVERLAPPEDWINDOW : (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX));
#else
            constexpr auto name = L"TS5a  /  GDI";
            constexpr DWORD style = WS_OVERLAPPEDWINDOW;
#endif
            const auto app = slot.applicationPid ? L"     App PID " + std::to_wstring(slot.applicationPid) : std::wstring{};
            const auto title = std::wstring{ name } + app + L"     Owner PID " + std::to_wstring(slot.ownerPid) + L"     Viewer PID " + std::to_wstring(GetCurrentProcessId()) + L"     Binding " + std::to_wstring(slot.stream.generation);
            RECT r{ 0, 0, 96 * CellWidth, 24 * CellHeight + Banner };
            AdjustWindowRect(&r, style, FALSE);
            window = CreateWindowExW(0, wc.lpszClassName, title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, this);
            if (window)
            {
#ifdef WT_TEST_SCREEN_REPLICA
                if (interactive(slot.presentation))
                {
                    const auto dpi = slot.presentation == Presentation::Shell ? static_cast<int>(GetDpiForWindow(window)) : 96;
                    surface = std::make_unique<AtlasSurface>(slot.offscreen ? nullptr : window, Banner, dpi);
                    shell.initialize(window, surface->cell(), Banner, slot);
                }
                else
                {
                    surface = std::make_unique<AtlasSurface>(window, Banner);
                    const auto cell = surface->cell();
                    RECT fixed{ 0, 0, 96 * cell.width, 24 * cell.height + Banner };
                    THROW_IF_WIN32_BOOL_FALSE(AdjustWindowRect(&fixed, style, FALSE));
                    THROW_IF_WIN32_BOOL_FALSE(SetWindowPos(window, nullptr, 0, 0, fixed.right - fixed.left, fixed.bottom - fixed.top, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER));
                }
#endif
                if (!slot.offscreen)
                {
                    ShowWindow(window, slot.presentation == Presentation::Smoke || simulatedInput(slot.presentation) ? SW_SHOWNOACTIVATE : SW_SHOW);
                }
            }
            return window != nullptr;
        }

        bool show(const Sync::Replica& replica, const Slot& slot)
        {
            const auto full = replica.lastWasSnapshot();
#ifdef WT_TEST_SCREEN_REPLICA
            paints = surface->receipt().visible;
#else
            const auto& view = replica.current().view;
            if (!surface || surface->width != view.columns * CellWidth || surface->height != view.rows * CellHeight)
            {
                surface = std::make_unique<Surface>();
            }
            if (!surface->paint(replica.current()))
            {
                return false;
            }
#endif
            snapshots += full;
            caption = L"REV " + std::to_wstring(replica.revision()) + (full ? L"    FULL    " : L"    DELTA    ") + std::to_wstring(slot.size) + L" bytes      |      snapshots " + std::to_wstring(snapshots) + L"      gaps " + std::to_wstring(repairs);
#ifdef WT_TEST_SCREEN_REPLICA
            if (shell.active())
            {
                const auto& v = replica.current().view;
                caption = std::to_wstring(v.columns) + L" x " + std::to_wstring(v.rows) + L"    " + std::to_wstring(surface->receipt().dpi) + L" dpi    |    " + caption;
                shell.displayed(replica, inputReady(surface->receipt(), slot.offscreen != 0));
            }
            else
            {
                caption += L"      Atlas rows " + std::to_wstring(surface->receipt().projectedRows) + L"      rebuilds " + std::to_wstring(surface->receipt().recoveries);
            }
            if (surface->receipt().submission == DXGI_STATUS_OCCLUDED)
            {
                caption += L"      OCCLUDED";
            }
#endif
            InvalidateRect(window, nullptr, FALSE);
            return true;
        }
    };

    int serve(Slot& slot, HANDLE request, HANDLE response, HANDLE stop, HANDLE parent)
    {
        Sync::Replica replica{ slot.stream };
        Display display;
        if (!slot.stream.valid() || (slot.offscreen && !simulatedInput(slot.presentation)) || (slot.presentation != Presentation::None && !display.open(slot)))
        {
            return 3;
        }
#ifdef WT_TEST_SCREEN_REPLICA
        slot.atlas.enabled = 1;
#else
        if (interactive(slot.presentation))
        {
            return 3;
        }
#endif
        slot.viewerPid = GetCurrentProcessId();
        HANDLE signals[]{ stop, parent, request };
        while (SetEvent(response))
        {
            for (;;)
            {
                // A quiet terminal is not a disconnect. Both the stop event
                // and the owner process remain in the wait set while idle.
                const auto result = MsgWaitForMultipleObjectsEx(ARRAYSIZE(signals), signals, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0 + 1)
                {
                    return 0;
                }
                if (result == WAIT_OBJECT_0 + 2)
                {
                    break;
                }
                if (result != WAIT_OBJECT_0 + ARRAYSIZE(signals))
                {
                    return 4;
                }
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    if (msg.message == WM_QUIT)
                    {
                        return display.replacing ? ReplaceViewer : 0;
                    }
#ifdef WT_TEST_SCREEN_REPLICA
                    if (display.shell.pretranslate(msg))
                    {
                        continue;
                    }
#endif
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
#ifdef WT_TEST_SCREEN_REPLICA
                    display.recoverIfRequested();
#endif
                }
            }
#ifdef WT_TEST_SCREEN_REPLICA
            const auto redraw = display.shell.takeRedraw();
            const auto dpi = display.shell.takeDpi();
            if (dpi)
            {
                display.surface->rescale(dpi);
                display.shell.rescaled(display.surface->cell());
            }
            // A quiet shell may not send another frame after a focus or
            // display transition. Restore the current replica, not its input.
            if ((dpi || redraw) && slot.request == Request::Poll && replica.revision())
            {
                display.surface->update(replica, slot.offscreen != 0);
                slot.atlas = display.surface->receipt();
                display.shell.displayed(replica, inputReady(slot.atlas, slot.offscreen != 0));
                const auto& v = replica.current().view;
                display.caption = std::to_wstring(v.columns) + L" x " + std::to_wstring(v.rows) + L"    " + std::to_wstring(slot.atlas.dpi) + L" dpi    |    REV " + std::to_wstring(replica.revision()) + L"    Local redraw";
                InvalidateRect(display.window, nullptr, FALSE);
            }
            if (display.shell.active() && slot.request == Request::Poll && !slot.size)
            {
                display.shell.publish(slot, replica);
                slot.result = Sync::Result::Applied;
                continue;
            }
            if (display.shell.active() && slot.request != Request::Present)
            {
                return 6;
            }
#endif
            if (slot.request == Request::Park)
            {
                if (!SetEvent(response) || WaitForMultipleObjects(ARRAYSIZE(signals), signals, FALSE, 10000) != WAIT_OBJECT_0 + 2)
                {
                    return 5;
                }
            }
            if (slot.size > Sync::MaxBytes)
            {
                return 6;
            }
            if (slot.request == Request::ReadPixels)
            {
#ifdef WT_TEST_SCREEN_REPLICA
                if (slot.size || !display.surface || display.surface->receipt().revision != replica.revision())
                {
                    return 7;
                }
                const auto& pixels = display.surface->pixels();
                if (pixels.empty() || pixels.size() > Sync::MaxBytes / sizeof(uint32_t))
                {
                    return 7;
                }
                slot.size = static_cast<uint32_t>(pixels.size() * sizeof(uint32_t));
                std::memcpy(slot.data, pixels.data(), slot.size);
                slot.result = Sync::Result::Applied;
                continue;
#else
                return 7;
#endif
            }
            if (slot.request == Request::Repaint)
            {
                if (slot.size || !replica.revision())
                {
                    return 7;
                }
#ifdef WT_TEST_SCREEN_REPLICA
                if (!display.surface || display.surface->receipt().revision != replica.revision())
                {
                    return 7;
                }
                display.surface->recover();
                slot.atlas = display.surface->receipt();
#else
                if (!recreate(replica.current()))
                {
                    return 7;
                }
#endif
                slot.result = Sync::Result::Applied;
            }
            else if (display.paused || std::exchange(display.skip, false))
            {
                ++display.skipped;
                slot.result = Sync::Result::Late; // Deliberate local loss, not a new base.
            }
            else
            {
                using Clock = std::chrono::steady_clock;
                const auto before = Clock::now();
                slot.result = replica.apply({ slot.data, slot.size });
                slot.applyNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - before).count();
                if (slot.result == Sync::Result::NeedSnapshot)
                {
                    ++display.repairs;
                }
#ifdef WT_TEST_SCREEN_REPLICA
                // Verify/Park and fixed automation only. Never read pixels
                // from the manual PowerShell or the interactive counter.
                if (slot.result == Sync::Result::Applied && slot.request != Request::VerifyWire)
                {
                    if (!display.surface)
                    {
                        display.surface = std::make_unique<AtlasSurface>(nullptr, 0);
                    }
                    const auto checkPrompt = slot.presentation == Presentation::ShellSmoke && slot.stream.generation == 4 && replica.revision() == 1;
                    display.surface->update(replica, checkPrompt || slot.offscreen || (!display.window && slot.request != Request::Present), redraw);
                    slot.atlas = display.surface->receipt();
                    if (checkPrompt)
                    {
                        slot.promptGlyphs = display.promptInk(replica.current());
                    }
                }
#endif
                if (display.window && slot.result == Sync::Result::Applied && !display.show(replica, slot))
                {
                    return 8;
                }
            }
            if (slot.presentation == Presentation::Smoke)
            {
                UpdateWindow(display.window);
                display.exercise(slot.stream.generation);
#ifdef WT_TEST_SCREEN_REPLICA
                display.recoverIfRequested();
                slot.atlas = display.surface->receipt();
#endif
            }
#ifdef WT_TEST_SCREEN_REPLICA
            if (display.shell.active())
            {
                display.shell.publish(slot, replica);
            }
#endif
            slot.revision = replica.revision();
            slot.size = 0;
            if (slot.request != Request::Present)
            {
                const auto echo = replica.snapshot();
                std::ranges::copy(echo, slot.data);
                slot.size = static_cast<uint32_t>(echo.size());
            }
        }
        return 9;
    }
}

int wmain(int argc, wchar_t** argv)
try
{
    HANDLE handles[5]{};
    if (argc != 1 + static_cast<int>(std::size(handles)))
    {
        return 1;
    }
    for (int i = 1; i < argc; ++i)
    {
        wchar_t* end{};
        handles[i - 1] = reinterpret_cast<HANDLE>(std::wcstoull(argv[i], &end, 10));
        if (!handles[i - 1] || *end)
        {
            return 1;
        }
    }
    const auto slot = static_cast<Slot*>(MapViewOfFile(handles[0], FILE_MAP_WRITE, 0, 0, sizeof(Slot)));
    if (!slot)
    {
        return 2;
    }
#ifdef WT_TEST_SCREEN_REPLICA
    const auto unmap = wil::scope_exit([&]() noexcept { UnmapViewOfFile(slot); });
    try
    {
        const auto apartment = wil::CoInitializeEx(COINIT_APARTMENTTHREADED);
        return serve(*slot, handles[1], handles[2], handles[3], handles[4]);
    }
    catch (...)
    {
        slot->atlas.failure = wil::ResultFromCaughtException();
        return 10;
    }
#else
    const auto result = serve(*slot, handles[1], handles[2], handles[3], handles[4]);
    UnmapViewOfFile(slot);
    return result;
#endif
}
catch (...)
{
    return 10;
}
