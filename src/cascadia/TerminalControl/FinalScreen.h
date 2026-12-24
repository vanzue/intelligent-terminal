// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <winstring.h>
#include "HeadlessControl.h"
#include "../TerminalCore/Terminal.hpp"

namespace winrt::Microsoft::Terminal::Control::implementation
{
    // A bounded logical screen for inspection, not a second terminal or a
    // serialized view. Construction runs under the parser's terminal lock.
    struct FinalScreen : winrt::implements<FinalScreen, IFinalScreen>
    {
        FinalScreen(::Microsoft::Terminal::Core::Terminal& terminal,
                    const guid& sessionId,
                    uint64_t revision,
                    TerminalConnection::DrainStatus drain,
                    const winrt::com_ptr<::IUnknown>& reservation) :
            _reservation{ reservation }
        {
            const auto [buffer, viewport, primary] = terminal.GetBufferAndViewport();
            const auto& cursor = buffer.GetCursor();
            const auto position = cursor.GetPosition() - viewport.origin();
            _info = {
                .sessionId = sessionId,
                .revision = revision,
                .columns = viewport.narrow_width<uint32_t>(),
                .rows = viewport.narrow_height<uint32_t>(),
                .cursorX = position.x,
                .cursorY = position.y,
                .cursorVisible = cursor.IsVisible(),
                .primary = primary,
                .drain = drain,
            };

            // Bound the retained payload independently of the cell ledger.
            // Fail the whole observation rather than silently clipping a row.
            constexpr size_t limit = 8 * 1024 * 1024;
            constexpr auto tooLarge = HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            const auto fixed = sizeof(Row) + (_info.columns + 1) * sizeof(uint32_t);
            THROW_HR_IF(tooLarge, _info.rows > limit / fixed);
            auto remaining = limit - fixed * _info.rows;
            _rows.reserve(_info.rows);
            for (auto y = viewport.top; y < viewport.bottom; ++y)
            {
                const auto& row = buffer.GetRowByOffset(y);
                const auto text = row.GetText();
                THROW_HR_IF(tooLarge, text.size() > remaining / sizeof(wchar_t));
                remaining -= text.size() * sizeof(wchar_t);
                auto& saved = _rows.emplace_back();
                saved.text = hstring{ text };
                saved.wrapped = row.WasWrapForced();
                const auto width = row.GetReadableColumnCount();
                THROW_HR_IF(E_UNEXPECTED, viewport.left != 0 || width < 0 || width > viewport.width());
                saved.offsets.resize(static_cast<size_t>(width) + 1);
                saved.offsets.back() = saved.text.size();
                // ROW maps a trailer to the beginning of its glyph. In the
                // snapshot the leading cell owns all UTF-16 units instead.
                for (auto x = width; x > 0; --x)
                {
                    const auto i = static_cast<size_t>(x - 1);
                    saved.offsets[i] = row.DbcsAttrAt(x - 1) == DbcsAttribute::Trailing ? saved.offsets[i + 1] : row.GetCharOffset(x - 1);
                }
            }
        }

        HRESULT STDMETHODCALLTYPE GetInfo(FinalScreenInfo* info) noexcept override
        {
            RETURN_HR_IF_NULL(E_POINTER, info);
            *info = _info;
            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE ReadRow(uint32_t row, uint32_t capacity, uint32_t* offsets, uint32_t* readable, BOOL* wrapped, HSTRING* text) noexcept override
        {
            RETURN_HR_IF_NULL(E_POINTER, text);
            *text = nullptr;
            RETURN_HR_IF(E_POINTER, !offsets || !readable || !wrapped);
            RETURN_HR_IF(E_BOUNDS, row >= _rows.size());
            const auto& saved = _rows[row];
            RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER), capacity < saved.offsets.size());
            RETURN_IF_FAILED(WindowsCreateString(saved.text.c_str(), saved.text.size(), text));
            std::ranges::copy(saved.offsets, offsets);
            *readable = gsl::narrow_cast<uint32_t>(saved.offsets.size() - 1);
            *wrapped = saved.wrapped;
            return S_OK;
        }

    private:
        struct Row
        {
            hstring text;
            std::vector<uint32_t> offsets;
            bool wrapped{};
        };

        // A borrowed screen can outlive the content and the connection.
        winrt::com_ptr<::IUnknown> _reservation;
        FinalScreenInfo _info;
        std::vector<Row> _rows;
    };
}
