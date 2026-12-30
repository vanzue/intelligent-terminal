// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../../TerminalCore/Screen/Frame.h"

namespace ControlUnitTests::ScreenLab
{
    // TS5c private test channel. The viewer only reports individual local
    // inputs for its own presentation. No executable, command line or raw VT
    // string can be passed to the owner as a request.
    namespace Interaction
    {
        namespace Sync = Microsoft::Terminal::ScreenSync;
        inline constexpr uint16_t MinCols = 40, MinRows = 10, MaxCols = 200, MaxRows = 72;

        struct Grid
        {
            uint16_t columns{}, rows{};
            bool operator==(const Grid&) const = default;
            bool valid() const noexcept { return columns >= MinCols && columns <= MaxCols && rows >= MinRows && rows <= MaxRows; }
        };

        struct Frame
        {
            uint64_t revision{};
            Grid grid;
            uint16_t top{};
            bool alternate{};
            bool operator==(const Frame&) const = default;
        };

        enum class Kind : uint16_t
        {
            Focus,
            Blur,
            Character,
            Commit,
            Key,
            Press,
            Drag,
            Release,
            Wheel,
            Resize,
            Replace,
            Detach,
            Stop
        };

        struct Event
        {
            Kind kind{};
            uint16_t modifiers{};
            uint32_t code{};
            uint16_t scan{}, x{}, y{};
            int16_t delta{};
            Frame frame;
        };

        struct Batch
        {
            Sync::Stream stream;
            uint64_t first{};
            uint32_t count{};
            std::array<Event, 512> events;
        };
        static_assert(sizeof(Batch) <= 24 * 1024);

        inline bool terminalAction(const Kind kind) noexcept
        {
            return kind == Kind::Replace || kind == Kind::Detach || kind == Kind::Stop;
        }

        inline bool specialKey(const uint32_t code) noexcept
        {
            return code == VK_TAB || (code >= VK_PRIOR && code <= VK_DOWN) || code == VK_INSERT || code == VK_DELETE || (code >= VK_F1 && code <= VK_F24);
        }

        inline bool scalar(const uint32_t code) noexcept
        {
            return code <= 0x10ffff && (code < 0xd800 || code > 0xdfff);
        }

        // Reject non-canonical fields before dispatch. A text commit has no
        // keyboard layout, scan code or modifiers. Points are viewport-relative.
        inline bool validFields(const Event& event) noexcept
        {
            constexpr uint16_t modifiers = LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED | LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED | SHIFT_PRESSED | ENHANCED_KEY | NUMLOCK_ON | CAPSLOCK_ON | SCROLLLOCK_ON;
            if ((event.modifiers & ~modifiers) || event.scan > 0xff || (event.kind != Kind::Wheel && event.delta))
            {
                return false;
            }
            switch (event.kind)
            {
            case Kind::Character:
                return !event.x && !event.y && scalar(event.code);
            case Kind::Commit:
                return !event.x && !event.y && !event.scan && !event.modifiers && event.code >= 0x20 && scalar(event.code);
            case Kind::Key:
                return !event.x && !event.y && specialKey(event.code);
            case Kind::Resize:
                return !event.modifiers && !event.scan && !event.code && Grid{ event.x, event.y }.valid();
            case Kind::Press:
            case Kind::Drag:
            case Kind::Release:
            case Kind::Wheel:
                return !event.code && !event.scan && event.x < event.frame.grid.columns && event.y < event.frame.grid.rows && (event.kind != Kind::Wheel || event.delta);
            case Kind::Focus:
            case Kind::Blur:
            case Kind::Replace:
            case Kind::Detach:
            case Kind::Stop:
                return !event.x && !event.y && !event.modifiers && !event.scan && !event.code;
            default:
                return false;
            }
        }

        // Private viewer storage. Never write the shared slot from WndProc.
        // Only adjacent motion or geometry observations are replaceable.
        class Queue final
        {
        public:
            void presented(const Frame frame) noexcept { _frame = frame; }
            const Frame& frame() const noexcept { return _frame; }
            bool closed() const noexcept { return _closed; }
            bool overflowed() const noexcept { return _overflow; }

            bool push(Event event) noexcept
            {
                if (_closed || _overflow || (!_frame.revision && event.kind != Kind::Detach))
                {
                    return false;
                }
                event.frame = _frame;
                if (_count && (event.kind == Kind::Resize || event.kind == Kind::Drag) && _items[_count - 1].kind == event.kind && _items[_count - 1].frame == _frame)
                {
                    _items[_count - 1] = event;
                    return true;
                }
                if (_count == _items.size())
                {
                    _overflow = true;
                    return false;
                }
                _items[_count++] = event;
                _closed = terminalAction(event.kind);
                return true;
            }

            [[nodiscard]] bool publish(Batch& reply, Sync::Stream stream, const uint64_t accepted) noexcept
            {
                if (_overflow || accepted != _sent || _sent > UINT64_MAX - _count - 1)
                {
                    return false;
                }
                reply.stream = stream;
                reply.first = _sent + 1;
                reply.count = _count;
                std::copy_n(_items.begin(), _count, reply.events.begin());
                _sent += _count;
                _count = 0;
                return true;
            }

        private:
            Frame _frame;
            decltype(Batch::events) _items{};
            uint64_t _sent{};
            uint32_t _count{};
            bool _closed{}, _overflow{};
        };

        // Validate the entire batch before applying any part. Events collected
        // while waiting for the next packet may reference the preceding visible
        // frame; only the same stream's two adjacent presentation receipts count.
        class Gate final
        {
        public:
            explicit Gate(Sync::Stream stream) noexcept :
                _stream{ stream } {}

            uint64_t accepted() const noexcept { return _accepted; }
            bool focused() const noexcept { return _focused; }
            bool closed() const noexcept { return _closed; }

            [[nodiscard]] bool accept(const Batch& batch, const Frame& presented) noexcept
            {
                if (_closed || !_stream.valid() || batch.stream != _stream || batch.count > batch.events.size() ||
                    _accepted > UINT64_MAX - batch.count - 1 || batch.first != _accepted + 1 ||
                    presented.revision < _shown.revision || (presented.revision == _shown.revision && presented != _shown) ||
                    (presented.revision && !presented.grid.valid()))
                {
                    return false;
                }
                auto focused = _focused;
                auto previous = _shown.revision;
                for (uint32_t i = 0; i < batch.count; ++i)
                {
                    const auto& event = batch.events[i];
                    if (!validFields(event) || (event.frame != _shown && event.frame != presented) || event.frame.revision < previous ||
                        (!event.frame.revision && event.kind != Kind::Detach) || (terminalAction(event.kind) && i + 1 != batch.count))
                    {
                        return false;
                    }
                    previous = event.frame.revision;
                    switch (event.kind)
                    {
                    case Kind::Focus:
                        focused = true;
                        break;
                    case Kind::Blur:
                        focused = false;
                        break;
                    case Kind::Resize:
                    case Kind::Detach:
                        break;
                    default:
                        if (!focused)
                        {
                            return false;
                        }
                        break;
                    }
                }
                _accepted += batch.count;
                _shown = presented;
                _focused = focused;
                _closed = batch.count && terminalAction(batch.events[batch.count - 1].kind);
                return true;
            }

        private:
            Sync::Stream _stream;
            Frame _shown;
            uint64_t _accepted{};
            bool _focused{}, _closed{};
        };
    }
}
