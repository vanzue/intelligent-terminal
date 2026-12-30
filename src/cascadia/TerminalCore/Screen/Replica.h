// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "Frame.h"
#include <bit>
#include <bitset>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace Microsoft::Terminal::ScreenSync
{
    // Experimental Windows wire format. No ABI structs, object references,
    // handles, VT, or implicit width calculations at the receiver.
    using Bytes = std::vector<uint8_t>;
    struct Packet
    {
        uint64_t revision{}, base{}; // base == 0 is a complete snapshot.
        uint16_t changed{};
        Bytes bytes;
    };

    enum class Result : uint32_t
    {
        Applied,
        NeedSnapshot,
        Late,
        OtherStream,
        Invalid
    };

    namespace details
    {
        static_assert(std::endian::native == std::endian::little && sizeof(wchar_t) == 2);
        inline constexpr uint32_t Magic = 0x62355354; // TS5b: resolved defaults and font weight.

        struct Writer
        {
            Bytes bytes;
            void append(const void* data, const size_t size)
            {
                const auto offset = bytes.size();
                if (size > MaxBytes - offset)
                {
                    throw std::length_error{ "screen frame" };
                }
                bytes.resize(offset + size);
                if (size)
                {
                    std::memcpy(bytes.data() + offset, data, size);
                }
            }
            template<typename T>
            void put(const T value)
            {
                static_assert(std::is_unsigned_v<T> && !std::is_same_v<T, bool>);
                append(&value, sizeof(value));
            }

            void view(const View& v)
            {
                put(v.columns);
                put(v.rows);
                put(v.top);
                put(v.bufferHeight);
                put(v.selectionColor);
                put(v.defaultForeground);
                put(v.defaultBackground);
                put(v.cursor.x);
                put(v.cursor.y);
                put(v.cursor.color);
                put(v.cursor.shape);
                put(v.cursor.height);
                put(static_cast<uint8_t>((v.alternate ? 1 : 0) | (v.intenseIsBold ? 2 : 0) | (v.cursor.visible ? 4 : 0) | (v.cursor.blinking ? 8 : 0) | (v.cursor.doubleSize ? 16 : 0)));
            }

            void line(const uint16_t index, const Line& row)
            {
                put(index);
                put(static_cast<uint8_t>(row.rendition | (row.wrapped ? 4 : 0) | (row.padded ? 8 : 0) | (row.ends.empty() ? 0 : 16)));
                put(row.selectionStart);
                put(row.selectionEnd);
                // Trailing spaces can be implicit only for identity-width rows.
                // Background and other styling always cover every readable cell.
                auto units = row.text.size();
                if (row.ends.empty())
                {
                    while (units && row.text[units - 1] == L' ')
                    {
                        --units;
                    }
                }
                put(static_cast<uint16_t>(units));
                put(static_cast<uint16_t>(row.runs.size()));
                append(row.text.data(), units * sizeof(wchar_t));
                append(row.ends.data(), row.ends.size() * sizeof(uint16_t));
                for (const auto& run : row.runs)
                {
                    put(run.end);
                    put(run.attributes);
                    put(run.hyperlink);
                    put(run.foreground);
                    put(run.background);
                    put(run.underline);
                    put(static_cast<uint8_t>(run.bold));
                }
            }
        };

        struct InvalidFrame
        {
        };
        struct Reader
        {
            std::span<const uint8_t> bytes;
            void read(void* destination, const size_t size)
            {
                if (size > bytes.size())
                {
                    throw InvalidFrame{};
                }
                if (size)
                {
                    std::memcpy(destination, bytes.data(), size);
                    bytes = bytes.subspan(size);
                }
            }
            template<typename T>
            T get()
            {
                static_assert(std::is_unsigned_v<T> && !std::is_same_v<T, bool>);
                T value;
                read(&value, sizeof(value));
                return value;
            }

            View view()
            {
                View v;
                v.columns = get<uint16_t>();
                v.rows = get<uint16_t>();
                v.top = get<uint16_t>();
                v.bufferHeight = get<uint16_t>();
                v.selectionColor = get<uint32_t>();
                v.defaultForeground = get<uint32_t>();
                v.defaultBackground = get<uint32_t>();
                v.cursor.x = get<uint16_t>();
                v.cursor.y = get<uint16_t>();
                v.cursor.color = get<uint32_t>();
                v.cursor.shape = get<uint8_t>();
                v.cursor.height = get<uint8_t>();
                const auto flags = get<uint8_t>();
                v.alternate = (flags & 1) != 0;
                v.intenseIsBold = (flags & 2) != 0;
                v.cursor.visible = (flags & 4) != 0;
                v.cursor.blinking = (flags & 8) != 0;
                v.cursor.doubleSize = (flags & 16) != 0;
                if (flags > 31 || !v.valid())
                {
                    throw InvalidFrame{};
                }
                return v;
            }

            Line line(const uint16_t columns, size_t& remaining)
            {
                Line row;
                const auto flags = get<uint8_t>();
                row.rendition = flags & 3;
                row.wrapped = (flags & 4) != 0;
                row.padded = (flags & 8) != 0;
                const auto mapped = (flags & 16) != 0;
                row.selectionStart = get<uint16_t>();
                row.selectionEnd = get<uint16_t>();
                const auto units = get<uint16_t>();
                const auto runs = get<uint16_t>();
                const auto width = (columns >> (row.rendition ? 1 : 0)) - row.padded;
                if (flags > 31 || width < 0 || units > 32767 || (!mapped && units > width) || runs > width)
                {
                    throw InvalidFrame{};
                }
                const auto length = static_cast<size_t>(mapped ? units : width);
                if (length > remaining)
                {
                    throw InvalidFrame{};
                }
                remaining -= length;
                row.text.resize(length, L' ');
                read(row.text.data(), units * sizeof(wchar_t));
                if (mapped)
                {
                    row.ends.resize(width);
                    read(row.ends.data(), row.ends.size() * sizeof(uint16_t));
                }
                row.runs.resize(runs);
                for (auto& run : row.runs)
                {
                    run.end = get<uint16_t>();
                    run.attributes = get<uint16_t>();
                    run.hyperlink = get<uint16_t>();
                    run.foreground = get<uint32_t>();
                    run.background = get<uint32_t>();
                    run.underline = get<uint32_t>();
                    const auto bold = get<uint8_t>();
                    if (bold > 1)
                    {
                        throw InvalidFrame{};
                    }
                    run.bold = bold != 0;
                }
                if (!row.valid(columns))
                {
                    throw InvalidFrame{};
                }
                return row;
            }
        };

        inline Packet encode(const Stream& stream, const uint64_t revision, const Image& image, const Image* previous)
        {
            if (!stream.valid() || !revision || !image.valid())
            {
                throw std::invalid_argument{ "screen sample" };
            }
            const auto base = previous ? revision - 1 : 0;
            Writer writer;
            writer.bytes.reserve(128 + image.lines.size() * 32);
            writer.put(Magic);
            writer.append(stream.session.data(), stream.session.size());
            writer.put(stream.generation);
            writer.put(revision);
            writer.put(base);
            writer.view(image.view);
            const auto countOffset = writer.bytes.size();
            uint16_t changed{};
            writer.put(changed);
            for (uint16_t y = 0; y < image.view.rows; ++y)
            {
                if (!previous || image.lines[y] != previous->lines[y])
                {
                    writer.line(y, image.lines[y]);
                    ++changed;
                }
            }
            std::memcpy(writer.bytes.data() + countOffset, &changed, sizeof(changed));
            return { revision, base, changed, std::move(writer.bytes) };
        }
    }

    // At most one pending observation per presentation. Replacing it does
    // not consume a revision. Never serialize or wait for the client here.
    class Latest final
    {
    public:
        bool offer(Image image)
        {
            std::optional<Image> incoming{ std::move(image) };
            const std::lock_guard guard{ _mutex };
            incoming.swap(_pending);
            return incoming.has_value(); // Destroy displaced rows after unlocking.
        }

        std::optional<Image> take()
        {
            const std::lock_guard guard{ _mutex };
            return std::exchange(_pending, std::nullopt);
        }

    private:
        std::mutex _mutex;
        std::optional<Image> _pending;
    };

    class Publisher final
    {
    public:
        explicit Publisher(Stream stream) noexcept :
            _stream{ stream } {}
        Publisher(const Publisher&) = delete;
        Publisher& operator=(const Publisher&) = delete;

        [[nodiscard]] Packet next(Image image, const bool forceSnapshot = false)
        {
            if (!forceSnapshot && _revision && _last == image)
            {
                return {};
            }
            const auto full = forceSnapshot || !_revision || !_last.view.sameGrid(image.view);
            auto packet = details::encode(_stream, _revision + 1, image, full ? nullptr : &_last);
            _last = std::move(image);
            _revision = packet.revision;
            return packet;
        }

        const Image& current() const noexcept { return _last; }
        uint64_t revision() const noexcept { return _revision; }

    private:
        Stream _stream;
        Image _last;
        uint64_t _revision{};
    };

    // Single consumer. Parse and validate the entire transaction (including
    // its resulting size) before changing even the cursor of the shown image.
    class Replica final
    {
    public:
        explicit Replica(Stream stream) noexcept :
            _stream{ stream } {}

        const Image& current() const noexcept { return _image; }
        uint64_t revision() const noexcept { return _revision; }
        bool needsSnapshot() const noexcept { return !_revision || _floor > _revision; }
        bool lastWasSnapshot() const noexcept { return _full; }
        // Damage belongs to the last committed revision, not a packet that
        // failed validation. A skipped presentation must rebuild all rows.
        const std::bitset<MaxRows>& changedRows() const noexcept { return _changed; }

        [[nodiscard]] Result apply(const std::span<const uint8_t> bytes)
        try
        {
            details::Reader reader{ bytes };
            if (bytes.size() > MaxBytes || reader.get<uint32_t>() != details::Magic)
            {
                return Result::Invalid;
            }
            Stream stream;
            reader.read(stream.session.data(), stream.session.size());
            stream.generation = reader.get<uint64_t>();
            if (!stream.valid() || stream != _stream)
            {
                return Result::OtherStream;
            }
            const auto revision = reader.get<uint64_t>();
            const auto base = reader.get<uint64_t>();
            const auto view = reader.view();
            const auto count = reader.get<uint16_t>();
            if (!revision || (base && base != revision - 1) || count > view.rows || (!base && count != view.rows))
            {
                return Result::Invalid;
            }
            if (revision <= _revision || revision < _floor)
            {
                return Result::Late;
            }
            if (base && base == _revision && !_image.view.sameGrid(view))
            {
                return Result::Invalid;
            }
            struct Change
            {
                uint16_t index;
                Line line;
            };
            std::vector<Change> changes;
            changes.reserve(count);
            size_t remaining = MaxUnits;
            for (uint16_t i = 0; i < count; ++i)
            {
                const auto index = reader.get<uint16_t>();
                if (index >= view.rows || (i && changes.back().index >= index))
                {
                    return Result::Invalid;
                }
                changes.push_back({ index, reader.line(view.columns, remaining) });
            }
            if (!reader.bytes.empty())
            {
                return Result::Invalid;
            }
            if (base && (base != _revision || needsSnapshot()))
            {
                _floor = revision;
                return Result::NeedSnapshot;
            }
            // A small delta must not grow a large base past the image limit.
            if (base)
            {
                auto changed = changes.begin();
                for (size_t i = 0; i < _image.lines.size(); ++i)
                {
                    if (changed != changes.end() && changed->index == i)
                    {
                        ++changed;
                        continue;
                    }
                    const auto units = _image.lines[i].text.size();
                    if (units > remaining)
                    {
                        return Result::Invalid;
                    }
                    remaining -= units;
                }
            }
            else
            {
                _image.lines.resize(view.rows);
            }
            static_assert(std::is_nothrow_move_assignable_v<Line>);
            _changed.reset();
            for (auto& change : changes)
            {
                _changed[change.index] = true;
                _image.lines[change.index] = std::move(change.line);
            }
            _image.view = view;
            _full = !base;
            _revision = _floor = revision;
            return Result::Applied;
        }
        catch (const details::InvalidFrame&)
        {
            return Result::Invalid;
        }

        [[nodiscard]] Bytes snapshot() const
        {
            return _revision ? details::encode(_stream, _revision, _image, nullptr).bytes : Bytes{};
        }

    private:
        Stream _stream;
        Image _image;
        std::bitset<MaxRows> _changed;
        uint64_t _revision{}, _floor{};
        bool _full{};
    };
}
