// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// TS5: a visible text surface, not another VT state machine. The receiver
// needs neither Terminal Core nor a window. No pointers into live rows escape.
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Microsoft::Terminal::ScreenSync
{
    inline constexpr uint16_t MaxColumns = 512;
    inline constexpr uint16_t MaxRows = 256;
    inline constexpr size_t MaxUnits = 512 * 1024;
    inline constexpr size_t MaxBytes = 4 * 1024 * 1024;

    struct Stream
    {
        std::array<uint8_t, 16> session{};
        uint64_t generation{}; // A new presentation must not accept an old keyframe.

        bool operator==(const Stream&) const = default;
        bool valid() const noexcept { return generation && session != std::array<uint8_t, 16>{}; }
    };

    struct Cursor
    {
        uint16_t x{}, y{}; // Buffer coordinates, including when scrolled away.
        uint32_t color{};
        uint8_t shape{}, height{};
        // Cursor::IsDouble changes the height in overwrite mode. The glyph
        // under the cursor, not this bit, determines its width.
        bool visible{}, blinking{}, doubleSize{};
        bool operator==(const Cursor&) const = default;
    };

    struct View
    {
        uint16_t columns{}, rows{}, top{}, bufferHeight{};
        bool alternate{}, intenseIsBold{};
        uint32_t selectionColor{}, defaultForeground{}, defaultBackground{};
        Cursor cursor;
        bool operator==(const View&) const = default;

        bool sameGrid(const View& other) const noexcept
        {
            return columns == other.columns && rows == other.rows && alternate == other.alternate;
        }

        bool valid() const noexcept
        {
            return columns && columns <= MaxColumns && rows && rows <= MaxRows &&
                   top + rows <= bufferHeight && bufferHeight <= 32767 && (!alternate || bufferHeight == rows) &&
                   cursor.x < columns && cursor.y < bufferHeight && cursor.shape <= 5 && cursor.height <= 100;
        }
    };

    // Run ends and selection ends are exclusive, in buffer cells. Colors
    // are already resolved against the current palette (0xAABBGGRR).
    struct Run
    {
        uint16_t end{}, attributes{}, hyperlink{};
        uint32_t foreground{}, background{}, underline{};
        bool bold{}; // Depends on the original color kind, not just resolved RGB.
        bool operator==(const Run&) const = default;
    };

    struct Line
    {
        uint8_t rendition{};
        bool wrapped{}, padded{};
        uint16_t selectionStart{}, selectionEnd{};
        std::wstring text;
        // Empty table: exactly one code unit per cell. Otherwise a leading
        // cell owns the entire cluster, and a trailer has an empty slice.
        std::vector<uint16_t> ends;
        std::vector<Run> runs;
        bool operator==(const Line&) const = default;

        size_t width() const noexcept { return ends.empty() ? text.size() : ends.size(); }
        std::wstring_view glyph(const size_t column) const
        {
            const auto begin = ends.empty() || !column ? column : ends.at(column - 1);
            const auto end = ends.empty() ? column + 1 : ends.at(column);
            return std::wstring_view{ text }.substr(begin, end - begin);
        }

        bool valid(const uint16_t columns) const noexcept
        {
            const auto cells = width();
            if (rendition > 3 || cells + padded != (static_cast<size_t>(columns) >> (rendition ? 1 : 0)) || text.size() > 32767 ||
                selectionStart > selectionEnd || selectionEnd > cells || runs.size() > cells)
            {
                return false;
            }
            if (!ends.empty() && (!ends.front() || ends.back() != text.size() || !std::ranges::is_sorted(ends)))
            {
                return false;
            }
            // An empty slice is one trailing cell, never a third column.
            for (size_t x = 2; x < ends.size(); ++x)
            {
                if (ends[x] == ends[x - 2])
                {
                    return false;
                }
            }
            size_t previous{};
            for (const auto& run : runs)
            {
                if (run.end <= previous || run.end > cells)
                {
                    return false;
                }
                previous = run.end;
            }
            return previous == cells;
        }
    };

    struct Image
    {
        View view;
        std::vector<Line> lines;
        bool operator==(const Image&) const = default;

        bool valid() const noexcept
        {
            if (!view.valid() || lines.size() != view.rows)
            {
                return false;
            }
            size_t units{};
            for (const auto& line : lines)
            {
                if (!line.valid(view.columns) || (units += line.text.size()) > MaxUnits)
                {
                    return false;
                }
            }
            return true;
        }
    };
}
