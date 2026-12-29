// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

// A disposable, read-only TS5 client. Links only the Windows SDK and CRT.
// The diagnostic DIB is deliberately not a second VT parser or an Atlas port.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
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
                    const auto bold = view.intenseIsBold && (run.attributes & 1);
                    SelectObject(dc, fonts[(run.attributes & 2) | (bold ? 1 : 0)]);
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

    struct Display
    {
        HWND window{};
        std::unique_ptr<Surface> surface;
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
                if (message == WM_KEYDOWN && !(param & (1ll << 30)))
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
                    constexpr wchar_t hint[] = L"SPACE   freeze / resume         D   drop one frame         R   replace viewer process         ESC   close         |         Read only";
                    TextOutW(dc, 14, 33, hint, ARRAYSIZE(hint) - 1);
                    const auto& s = self->surface;
                    if (s && r.right > 0 && r.bottom > Banner && StretchBlt(dc, 0, Banner, r.right, r.bottom - Banner, s->dc, 0, 0, s->width, s->height, SRCCOPY))
                    {
                        ++self->paints;
                    }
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
            SetProcessDPIAware();
            WNDCLASSW wc{};
            wc.lpfnWndProc = &proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"WT.ScreenReplica.TS5";
            if (!RegisterClassW(&wc))
            {
                return false;
            }
            const auto title = L"TS5  /  Screen replica     Owner PID " + std::to_wstring(slot.ownerPid) + L"     Viewer PID " + std::to_wstring(GetCurrentProcessId()) + L"     Binding " + std::to_wstring(slot.stream.generation);
            RECT r{ 0, 0, 96 * CellWidth, 24 * CellHeight + Banner };
            AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
            window = CreateWindowExW(0, wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, this);
            if (window)
            {
                ShowWindow(window, slot.presentation == Presentation::Smoke ? SW_SHOWNOACTIVATE : SW_SHOW);
            }
            return window != nullptr;
        }

        bool show(const Sync::Replica& replica, const uint32_t size)
        {
            const auto full = replica.lastWasSnapshot();
            const auto& view = replica.current().view;
            if (!surface || surface->width != view.columns * CellWidth || surface->height != view.rows * CellHeight)
            {
                surface = std::make_unique<Surface>();
            }
            if (!surface->paint(replica.current()))
            {
                return false;
            }
            snapshots += full;
            caption = L"REV " + std::to_wstring(replica.revision()) + (full ? L"    FULL    " : L"    DELTA    ") + std::to_wstring(size) + L" bytes      |      snapshots " + std::to_wstring(snapshots) + L"      gaps " + std::to_wstring(repairs);
            InvalidateRect(window, nullptr, FALSE);
            return true;
        }
    };

    int serve(Slot& slot, HANDLE request, HANDLE response, HANDLE stop, HANDLE parent)
    {
        Sync::Replica replica{ slot.stream };
        Display display;
        if (!slot.stream.valid() || (slot.presentation != Presentation::None && !display.open(slot)))
        {
            return 3;
        }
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
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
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
            if (slot.request == Request::Repaint)
            {
                if (slot.size || !replica.revision() || !recreate(replica.current()))
                {
                    return 7;
                }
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
                if (display.window && slot.result == Sync::Result::Applied && !display.show(replica, slot.size))
                {
                    return 8;
                }
            }
            if (slot.presentation == Presentation::Smoke)
            {
                UpdateWindow(display.window);
                display.exercise(slot.stream.generation);
            }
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
    const auto result = serve(*slot, handles[1], handles[2], handles[3], handles[4]);
    UnmapViewOfFile(slot);
    return result;
}
catch (...)
{
    return 10;
}
