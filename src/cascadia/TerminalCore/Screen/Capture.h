// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "Frame.h"
#include "../Terminal.hpp"

namespace Microsoft::Terminal::ScreenSync
{
    // One consistent renderer-visible sample. Do not use GetBufferAndViewport:
    // that is the application's mutable viewport, not a scrolled user's view.
    // S_FALSE means synchronized output is still in progress. Neither that
    // case nor failure changes the last sample or consumes a wire revision.
    [[nodiscard]] inline HRESULT Capture(Core::Terminal& terminal, Image& result) noexcept
    try
    {
        using Settings = ::Microsoft::Console::Render::RenderSettings;
        Image image;
        {
            const auto lock = terminal.LockForReading();
            const auto& settings = terminal.GetRenderSettings();
            if (settings.GetRenderMode(Settings::Mode::SynchronizedOutput))
            {
                return S_FALSE;
            }
            const auto viewport = terminal.GetViewport();
            const auto& buffer = terminal.GetTextBuffer();
            const auto& cursor = buffer.GetCursor();
            const auto position = cursor.GetPosition();
            RETURN_HR_IF(E_BOUNDS, viewport.Left() || viewport.Width() < 1 || viewport.Width() > MaxColumns || viewport.Height() < 1 || viewport.Height() > MaxRows);
            const auto [defaultFg, defaultBg] = settings.GetAttributeColorsWithAlpha({});
            image.view = {
                gsl::narrow<uint16_t>(viewport.Width()),
                gsl::narrow<uint16_t>(viewport.Height()),
                gsl::narrow<uint16_t>(viewport.Top()),
                gsl::narrow<uint16_t>(terminal.GetBufferHeight()),
                terminal.IsAlternateBuffer(),
                settings.GetRenderMode(Settings::Mode::IntenseIsBold),
                settings.GetColorTableEntry(TextColor::SELECTION_BACKGROUND),
                defaultFg,
                defaultBg,
                { gsl::narrow<uint16_t>(position.x), gsl::narrow<uint16_t>(position.y), settings.GetColorTableEntry(TextColor::CURSOR_COLOR), static_cast<uint8_t>(cursor.GetType()), gsl::narrow<uint8_t>(cursor.GetSize()), cursor.IsVisible(), cursor.IsBlinking(), cursor.IsDouble() }
            };
            RETURN_HR_IF(E_UNEXPECTED, !image.view.valid());
            image.lines.reserve(image.view.rows);
            size_t remaining = MaxUnits;
            std::array<uint16_t, MaxColumns> ends{};
            for (auto y = viewport.Top(); y < viewport.BottomExclusive(); ++y)
            {
                const auto& row = buffer.GetRowByOffset(y);
                RETURN_HR_IF(E_NOTIMPL, row.GetImageSlice() != nullptr); // Text-only profile: never silently discard pixels.
                const auto width = row.GetReadableColumnCount();
                const auto text = row.GetText();
                RETURN_HR_IF(E_UNEXPECTED, width < 0 || width > image.view.columns);
                RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), text.size() > remaining || text.size() > 32767);
                remaining -= text.size();
                auto& line = image.lines.emplace_back();
                line.text.assign(text);
                line.rendition = static_cast<uint8_t>(row.GetLineRendition());
                line.wrapped = row.WasWrapForced();
                line.padded = row.WasDoubleBytePadded();

                // ROW repeats the glyph's start offset on trailers. Walking
                // backwards gives every column of that glyph the same end,
                // using just one offset lookup per cell under the parser lock.
                // Length alone is insufficient: e + acute + CJK uses 3 UTF-16
                // units AND 3 cells, but its ends are [2,3,3], not [1,2,3].
                auto next = static_cast<uint16_t>(text.size());
                auto end = next;
                bool mapped{};
                for (auto x = width; x > 0; --x)
                {
                    const auto start = row.GetCharOffset(x - 1);
                    if (start != next)
                    {
                        end = next;
                    }
                    next = start;
                    ends[x - 1] = end;
                    mapped |= end != x;
                }
                if (mapped)
                {
                    line.ends.assign(ends.begin(), ends.begin() + width);
                }
                const auto runs = row.Attributes().runs();
                line.runs.reserve(runs.size());
                auto column = 0;
                for (const auto& run : runs)
                {
                    if (column >= width)
                    {
                        break;
                    }
                    column = std::min(width, column + run.length);
                    const auto& attr = run.value;
                    const auto [fg, bg] = settings.GetAttributeColorsWithAlpha(attr);
                    line.runs.push_back({ static_cast<uint16_t>(column), static_cast<uint16_t>(attr.GetCharacterAttributes()), attr.GetHyperlinkId(), fg, bg, settings.GetAttributeUnderlineColor(attr), attr.IsBold(image.view.intenseIsBold) });
                }
            }
            // As in Renderer::TriggerSelection, spans are absolute. Clip before
            // walking rows so selecting a long history does not copy that history.
            for (const auto& span : terminal.GetSelectionSpans())
            {
                const auto last = std::min(span.end.y, viewport.BottomInclusive());
                for (auto y = std::max(span.start.y, viewport.Top()); y <= last; ++y)
                {
                    auto& line = image.lines[y - viewport.Top()];
                    const auto width = static_cast<int>(line.width());
                    const auto left = y == span.start.y ? std::clamp(span.start.x, 0, width) : 0;
                    const auto right = y == span.end.y ? std::clamp(span.end.x, 0, width) : width;
                    if (left < right)
                    {
                        line.selectionStart = static_cast<uint16_t>(left);
                        line.selectionEnd = static_cast<uint16_t>(right);
                    }
                }
            }
        }
        RETURN_HR_IF(E_UNEXPECTED, !image.valid());
        result = std::move(image);
        return S_OK;
    }
    CATCH_RETURN()
}
