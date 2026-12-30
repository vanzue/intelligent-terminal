// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "AtlasDraw.h"

namespace ControlUnitTests::ScreenLab
{
    namespace Render = Microsoft::Console::Render;

    // A display cache for the existing Renderer, not a Terminal. Only visible
    // rows exist here. There is no parser, input connection, history or worker.
    // The viewer thread owns the cache, renderer, device and HWND together.
    class AtlasSurface final : public Render::IRenderData
    {
    public:
        explicit AtlasSurface(const HWND parent, const int banner) :
            _composition{ LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) }
        {
            THROW_LAST_ERROR_IF(!_composition);
            if (parent)
            {
                WNDCLASSW wc{};
                wc.lpfnWndProc = DefWindowProcW;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
                wc.lpszClassName = L"WT.ScreenReplica.Atlas";
                THROW_LAST_ERROR_IF(!RegisterClassW(&wc));
                _child = CreateWindowExW(0, wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, banner, 1, 1, parent, nullptr, wc.hInstance, nullptr);
                THROW_LAST_ERROR_IF_NULL(_child);
            }
            _cell = Render::ScreenReplicaDraw::Configure(_atlas, _child, _font);
            if (parent)
            {
                // The fixed demo is 96 x 24. Do not fit a different grid by
                // stretching a bitmap or sending a resize back to the owner.
                RECT r{ 0, 0, 96 * _cell.width, 24 * _cell.height + banner };
                THROW_IF_WIN32_BOOL_FALSE(AdjustWindowRect(&r, static_cast<DWORD>(GetWindowLongPtrW(parent, GWL_STYLE)), FALSE));
                THROW_IF_WIN32_BOOL_FALSE(SetWindowPos(parent, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER));
            }
            _settings.SetRenderMode(Render::RenderSettings::Mode::IntenseIsBold, true);
            _renderer.AddRenderEngine(&_atlas);
            _draw.receipt.enabled = 1;
        }

        void update(const Sync::Replica& replica, const bool readback)
        {
            using Clock = std::chrono::steady_clock;
            const auto begin = Clock::now();
            const auto& image = replica.current();
            const auto& view = image.view;
            const auto fresh = !_buffer || !_view.sameGrid(view);
            const auto all = fresh || replica.lastWasSnapshot() || _draw.receipt.revision + 1 != replica.revision();
            const til::size pixels{ view.columns * _cell.width, view.rows * _cell.height };
            THROW_HR_IF(E_BOUNDS, !view.valid() || pixels.width > 4096 || pixels.height > 2160);
            if (fresh)
            {
                _buffer = std::make_unique<TextBuffer>(til::size{ view.columns, view.rows }, TextAttribute{}, 25, false, nullptr);
                if (_child)
                {
                    THROW_IF_WIN32_BOOL_FALSE(SetWindowPos(_child, nullptr, 0, 0, pixels.width, pixels.height, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER));
                }
                THROW_IF_FAILED(_atlas.SetWindowSize(pixels));
            }
            if (all || view.defaultBackground != _view.defaultBackground || view.defaultForeground != _view.defaultForeground || view.selectionColor != _view.selectionColor)
            {
                _renderer.TriggerRedrawAll();
            }
            _settings.SetColorAlias(ColorAlias::DefaultForeground, TextColor::DEFAULT_FOREGROUND, view.defaultForeground & 0xffffff);
            _settings.SetColorAlias(ColorAlias::DefaultBackground, TextColor::DEFAULT_BACKGROUND, view.defaultBackground & 0xffffff);
            _settings.SetColorTableEntry(TextColor::CURSOR_COLOR, view.cursor.color);
            _settings.SetColorTableEntry(TextColor::SELECTION_BACKGROUND, view.selectionColor);
            _view = view;
            _selection.clear();
            _draw.receipt.projectedRows = 0;
            for (int y = 0; y < view.rows; ++y)
            {
                const auto& line = image.lines[y];
                if (all || replica.changedRows().test(y))
                {
                    install(_buffer->GetMutableRowByOffset(y), line);
                    const til::rect damage{ 0, y, view.columns, y + 1 };
                    THROW_IF_FAILED(_atlas.Invalidate(&damage));
                    ++_draw.receipt.projectedRows;
                }
                if (line.selectionStart != line.selectionEnd)
                {
                    _selection.push_back({ { line.selectionStart, y }, { line.selectionEnd, y } });
                }
            }
            const auto& c = view.cursor;
            const auto relative = c.y - view.top;
            const auto inView = relative >= 0 && relative < view.rows;
            auto& cursor = _buffer->GetCursor();
            cursor.SetPosition({ c.x, inView ? relative : 0 });
            cursor.SetStyle(c.height, static_cast<CursorType>(c.shape));
            cursor.SetIsDouble(c.doubleSize);
            cursor.SetIsBlinking(c.blinking);
            cursor.SetIsVisible(c.visible && inView);
            if (!_draw.receipt.projectedRows)
            {
                // Metadata can change while both old and new cursors are
                // hidden. Keep a real submission fence without rewriting text.
                const til::rect damage{ 0, 0, view.columns, 1 };
                THROW_IF_FAILED(_atlas.Invalidate(&damage));
            }
            const auto projected = Clock::now();
            paint(readback);
            _draw.receipt.projectionNs = std::chrono::duration_cast<std::chrono::nanoseconds>(projected - begin).count();
            _draw.receipt.revision = replica.revision();
        }

        void recover()
        {
            // Exercise the actual device-removed branch of AtlasEngine::Present
            // on this private engine. The client keeps its display rows.
            const auto before = _draw.pixels;
            const auto resets = _draw.receipt.recoveries;
            THROW_HR_IF(E_UNEXPECTED, !_buffer || (!_child && before.empty()));
            _renderer.TriggerRedrawAll();
            THROW_HR_IF(E_UNEXPECTED, _draw.Paint(_renderer, _atlas, false, true) != E_PENDING);
            _renderer.TriggerRedrawAll();
            paint(!_child);
            if (!_child)
            {
                THROW_HR_IF(E_FAIL, before != _draw.pixels || !std::ranges::any_of(before, [&](auto pixel) { return pixel != before.front(); }));
            }
            THROW_HR_IF(E_UNEXPECTED, _draw.receipt.recoveries != resets + 1);
            _draw.receipt.recoverySubmission = _draw.receipt.submission;
        }

        const AtlasReceipt& receipt() const noexcept { return _draw.receipt; }
        const std::vector<uint32_t>& pixels() const noexcept { return _draw.pixels; }

    private:
        static void install(ROW& row, const Sync::Line& line)
        {
            row.Reset({});
            // A packed ROW may also need tail spaces beyond the readable part.
            THROW_HR_IF(E_BOUNDS, line.text.size() + row.size() - line.width() > 32767);
            for (size_t x = 0; x < line.width();)
            {
                const auto glyph = line.glyph(x);
                const auto width = x + 1 < line.width() && line.glyph(x + 1).empty() ? 2 : 1;
                THROW_HR_IF(E_UNEXPECTED, glyph.empty());
                if (width != 1 || glyph != L" ")
                {
                    row.ReplaceCharacters(static_cast<int>(x), width, glyph);
                }
                x += width;
            }
            int begin{};
            for (const auto& run : line.runs)
            {
                // The owner has already resolved bright/faint, inverse,
                // concealment and the blink phase. Don't apply them twice.
                TextAttribute attr{ run.foreground & 0xffffff, run.background & 0xffffff, run.underline & 0xffffff };
                constexpr auto baked = CharacterAttributes::Faint | CharacterAttributes::ReverseVideo | CharacterAttributes::Invisible | CharacterAttributes::Blinking;
                attr.SetCharacterAttributes(static_cast<CharacterAttributes>(run.attributes) & ~baked);
                attr.SetIntense(run.bold);
                attr.SetHyperlinkId(run.hyperlink);
                row.ReplaceAttributes(begin, run.end, attr);
                begin = run.end;
            }
            row.SetWrapForced(line.wrapped);
            row.SetDoubleBytePadded(line.padded);
            row.SetLineRendition(static_cast<LineRendition>(line.rendition));
        }

        void paint(bool readback)
        {
            using Clock = std::chrono::steady_clock;
            const auto begin = Clock::now();
            _atlas.WaitUntilCanRender();
            const auto ready = Clock::now();
            auto hr = _draw.Paint(_renderer, _atlas, readback);
            if (hr == E_PENDING)
            {
                _renderer.TriggerRedrawAll();
                hr = _draw.Paint(_renderer, _atlas, readback);
            }
            THROW_IF_FAILED(hr);
            _draw.receipt.waitNs = std::chrono::duration_cast<std::chrono::nanoseconds>(ready - begin).count();
            _draw.receipt.renderNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - ready).count();
            if (_child && _draw.receipt.submission == S_OK)
            {
                ++_draw.receipt.visible;
            }
            if (_draw.receipt.submission == DXGI_STATUS_OCCLUDED)
            {
                ++_draw.receipt.occluded;
            }
        }

        // IRenderData has a combined drawing and interaction surface. Only the
        // drawing half is used here. There is no client-side edit operation.
        Microsoft::Console::Types::Viewport GetViewport() noexcept override { return _buffer->GetSize(); }
        til::point GetTextBufferEndPosition() const noexcept override { return { _view.columns - 1, _view.rows - 1 }; }
        TextBuffer& GetTextBuffer() const noexcept override { return *_buffer; }
        bool IsAlternateBuffer() const noexcept override { return _view.alternate; }
        const FontInfo& GetFontInfo() const noexcept override { return _font; }
        std::span<const til::point_span> GetSearchHighlights() const noexcept override { return {}; }
        const til::point_span* GetSearchHighlightFocused() const noexcept override { return nullptr; }
        std::span<const til::point_span> GetSelectionSpans() const noexcept override { return _selection; }
        void LockConsole() noexcept override {}
        void UnlockConsole() noexcept override {}
        Render::TimerDuration GetBlinkInterval() noexcept override { return Render::TimerDuration::zero(); }
        ULONG GetCursorPixelWidth() const noexcept override { return 1; }
        bool IsGridLineDrawingAllowed() noexcept override { return true; }
        std::wstring_view GetConsoleTitle() const noexcept override { return {}; }
        std::wstring GetHyperlinkUri(uint16_t) const override { return {}; }
        std::wstring GetHyperlinkCustomId(uint16_t) const override { return {}; }
        std::vector<size_t> GetPatternId(til::point) const override { return {}; }
        std::pair<COLORREF, COLORREF> GetAttributeColors(const TextAttribute& attr) const noexcept override { return _settings.GetAttributeColors(attr); }
        bool IsSelectionActive() const override { return !_selection.empty(); }
        bool IsBlockSelection() const override { return false; }
        void ClearSelection() override { THROW_HR(E_NOTIMPL); }
        void SelectNewRegion(til::point, til::point) override { THROW_HR(E_NOTIMPL); }
        til::point GetSelectionAnchor() const noexcept override { return _selection.empty() ? til::point{} : _selection.front().start; }
        til::point GetSelectionEnd() const noexcept override { return _selection.empty() ? til::point{} : _selection.back().end; }
        bool IsUiaDataInitialized() const noexcept override { return false; }

        wil::unique_hmodule _composition;
        HWND _child{}; // The display window owns this child.
        til::size _cell{};
        Sync::View _view{};
        FontInfo _font{ L"Consolas", 0, FW_NORMAL, { 0, 16 }, CP_UTF8 };
        std::vector<til::point_span> _selection;
        std::unique_ptr<TextBuffer> _buffer;
        Render::RenderSettings _settings;
        Render::AtlasEngine _atlas;
        Render::Renderer _renderer{ _settings, this };
        Render::ScreenReplicaDraw _draw;
    };
}
