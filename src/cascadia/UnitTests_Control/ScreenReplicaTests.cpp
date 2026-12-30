// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "../TerminalCore/Screen/Capture.h"
#include "../TerminalCore/Screen/Replica.h"
#include "../../renderer/base/renderer.hpp"
#include "ScreenReplica/Transport.h"
#ifdef _DEBUG
#include "ScreenReplica/AtlasDraw.h"
#endif
#include <psapi.h>

using namespace WEX::TestExecution;

namespace ControlUnitTests
{
    namespace Sync = Microsoft::Terminal::ScreenSync;
    using namespace Sync;

    namespace
    {
        using Terminal = Microsoft::Terminal::Core::Terminal;
        using Renderer = Microsoft::Console::Render::Renderer;
        constexpr Stream testStream{ { 42 }, 2 };

        // Real VT parser, text buffer, cursor and palette; no GUI or engine.
        struct Grid
        {
            Terminal terminal;
            std::unique_ptr<Renderer> renderer;

            explicit Grid(const til::size size = { 12, 4 }, const int history = 64)
            {
                const auto lock = terminal.LockForWriting();
                renderer = std::make_unique<Renderer>(terminal.GetRenderSettings(), &terminal);
                renderer->EnableRetainedState(std::chrono::steady_clock::now);
                terminal.Create(size, history, *renderer);
            }

            void write(const std::wstring_view text)
            {
                const auto lock = terminal.LockForWriting();
                terminal.Write(text);
            }

            Image sample()
            {
                Image image;
                const auto hr = Capture(terminal, image);
                THROW_HR_IF(E_UNEXPECTED, hr == S_FALSE);
                THROW_IF_FAILED(hr);
                return image;
            }
        };

        // An independent per-cell oracle: do not compare two views produced by
        // the same row-offset or run-length conversion.
        bool matches(Terminal& terminal, const Image& image)
        {
            const auto lock = terminal.LockForReading();
            const auto viewport = terminal.GetViewport();
            const auto& settings = terminal.GetRenderSettings();
            const auto& buffer = terminal.GetTextBuffer();
            const auto& cursor = buffer.GetCursor();
            const auto& v = image.view;
            if (!image.valid() || v.columns != viewport.Width() || v.rows != viewport.Height() || v.top != viewport.Top() ||
                v.bufferHeight != terminal.GetBufferHeight() || v.alternate != terminal.IsAlternateBuffer() ||
                cursor.GetPosition() != til::point{ v.cursor.x, v.cursor.y } || v.cursor.visible != cursor.IsVisible() ||
                v.cursor.shape != static_cast<uint8_t>(cursor.GetType()) || v.cursor.blinking != cursor.IsBlinking())
            {
                return false;
            }
            for (int y = 0; y < v.rows; ++y)
            {
                const auto& source = buffer.GetRowByOffset(y + v.top);
                const auto& row = image.lines[y];
                if (row.width() != static_cast<size_t>(source.GetReadableColumnCount()) || row.wrapped != source.WasWrapForced() ||
                    row.padded != source.WasDoubleBytePadded() || row.rendition != static_cast<uint8_t>(source.GetLineRendition()))
                {
                    return false;
                }
                size_t style{};
                for (int x = 0; x < source.GetReadableColumnCount(); ++x)
                {
                    const auto glyph = source.DbcsAttrAt(x) == DbcsAttribute::Trailing ? std::wstring_view{} : source.GlyphAt(x);
                    const auto attr = source.GetAttrByColumn(x);
                    const auto [fg, bg] = settings.GetAttributeColorsWithAlpha(attr);
                    if (row.runs[style].end == x)
                    {
                        ++style;
                    }
                    const auto& run = row.runs[style];
                    if (row.glyph(x) != glyph || run.foreground != fg || run.background != bg || run.underline != settings.GetAttributeUnderlineColor(attr) ||
                        run.attributes != static_cast<uint16_t>(attr.GetCharacterAttributes()) || run.hyperlink != attr.GetHyperlinkId() || run.bold != attr.IsBold(v.intenseIsBold))
                    {
                        return false;
                    }
                }
            }
            return true;
        }
    }

    class ScreenReplicaTests
    {
        TEST_CLASS(ScreenReplicaTests);
        TEST_METHOD(ClustersAndRenditions);
        TEST_METHOD(ClusterBoundariesThroughEdits);
        TEST_METHOD(CursorPaletteAndSelection);
        TEST_METHOD(ResolvedWeightAndDamage);
        TEST_METHOD(ScrolledViewAndAlternate);
        TEST_METHOD(ReflowRequiresSnapshot);
        TEST_METHOD(RepairAfterLoss);
        TEST_METHOD(RejectPartialAndForeignFrames);
        TEST_METHOD(RejectMalformedRows);
        TEST_METHOD(LargestTextFrame);
        TEST_METHOD(CumulativeLimit);
        TEST_METHOD(CoalesceBeforeRevision);
        TEST_METHOD(SynchronizedAndUnsupported);
        TEST_METHOD(InputPresentationFence);
        TEST_METHOD(InputQueueAndBackPressure);
        TEST_METHOD(InputBindingAndFocus);
        TEST_METHOD(InputInvalidBatches);
        TEST_METHOD(ScreenStreamTransport);
        TEST_METHOD(ScreenStreamCost);
#ifdef _DEBUG
        TEST_METHOD(AtlasPixelParity);
#endif
    };

    void ScreenReplicaTests::InputPresentationFence()
    {
        ScreenLab::AtlasReceipt r{};
        VERIFY_IS_FALSE(ScreenLab::inputReady(r, false));
        r.frames = r.visible = 1;
        VERIFY_IS_TRUE(ScreenLab::inputReady(r, false));
        r.submission = DXGI_STATUS_OCCLUDED;
        ++r.frames;
        VERIFY_IS_FALSE(ScreenLab::inputReady(r, false)); // Previous success cannot cover a failed presentation.
        r.software = r.hasInk = 1;
        r.readbacks = r.frames;
        r.visible = 0;
        VERIFY_IS_FALSE(ScreenLab::inputReady(r, false)); // No WARP fallback for a real window.
        VERIFY_IS_TRUE(ScreenLab::inputReady(r, true));
        --r.readbacks;
        VERIFY_IS_FALSE(ScreenLab::inputReady(r, true));
        r.readbacks = r.frames;
        r.hasInk = 0;
        VERIFY_IS_FALSE(ScreenLab::inputReady(r, true));
        r.hasInk = 1;
        r.submission = E_FAIL;
        VERIFY_IS_FALSE(ScreenLab::inputReady(r, true));
    }

    void ScreenReplicaTests::InputQueueAndBackPressure()
    {
        namespace I = ScreenLab::Interaction;
        using K = I::Kind;
        I::Queue queue;
        I::Batch batch;
        const I::Frame frame{ 1, { 88, 24 }, 0 };
        VERIFY_IS_FALSE(queue.push({ K::Focus })); // No visible Present1 yet.
        queue.presented(frame);
        VERIFY_IS_TRUE(queue.push({ K::Focus }));
        for (uint16_t x = 90; x <= 120; ++x)
        {
            THROW_HR_IF(E_FAIL, !queue.push({ K::Resize, 0, 0, 0, x, 25 }));
        }
        VERIFY_IS_TRUE(queue.push({ K::Character, 0, ':' }) && queue.push({ K::Character, 0, ':' }));
        VERIFY_IS_TRUE(queue.push({ K::Resize, 0, 0, 0, 104, 28 }));
        VERIFY_IS_TRUE(queue.push({ K::Press, 0, 0, 0, 0, 4 }));
        for (uint16_t x = 1; x < 88; ++x)
        {
            THROW_HR_IF(E_FAIL, !queue.push({ K::Drag, 0, 0, 0, x, 4 }));
        }
        VERIFY_IS_TRUE(queue.push({ K::Release, 0, 0, 0, 87, 4 }));
        VERIFY_IS_TRUE(queue.publish(batch, testStream, 0));
        VERIFY_IS_TRUE(batch.count == 8 && batch.first == 1 && batch.events[1].x == 120 && batch.events[4].x == 104 && batch.events[6].x == 87);
        VERIFY_IS_TRUE(batch.events[2].code == ':' && batch.events[3].code == ':');
        I::Gate gate{ testStream };
        VERIFY_IS_TRUE(gate.accept(batch, frame));
        VERIFY_IS_TRUE(queue.push({ K::Commit, 0, 0x1f600 }));
        VERIFY_IS_FALSE(queue.publish(batch, testStream, 7));
        VERIFY_IS_TRUE(queue.publish(batch, testStream, 8) && batch.first == 9 && batch.count == 1 && gate.accept(batch, frame));
        VERIFY_IS_TRUE(queue.publish(batch, testStream, 9) && !batch.count && gate.accept(batch, frame));
        for (unsigned i = 0; i < batch.events.size(); ++i)
        {
            THROW_HR_IF(E_FAIL, !queue.push({ K::Character, 0, 'x' }));
        }
        VERIFY_IS_FALSE(queue.push({ K::Character, 0, 'z' }));
        VERIFY_IS_TRUE(queue.overflowed() && !queue.publish(batch, testStream, 9)); // Never silently evict a key or send a prefix.
    }

    void ScreenReplicaTests::InputBindingAndFocus()
    {
        namespace I = ScreenLab::Interaction;
        using K = I::Kind;
        const I::Frame first{ 3, { 88, 24 }, 10 };
        const I::Frame next{ 5, { 88, 24 }, 11 }; // Revision 4 was occluded.
        I::Gate gate{ testStream };
        I::Queue queue;
        I::Batch batch;
        queue.presented(first);
        VERIFY_IS_TRUE(queue.push({ K::Focus }) && queue.publish(batch, testStream, 0));
        I::Gate other{ { { 42 }, 4 } };
        I::Gate foreign{ { { 41 }, 2 } };
        VERIFY_IS_TRUE(!other.accept(batch, first) && !foreign.accept(batch, first));
        VERIFY_IS_TRUE(gate.accept(batch, first) && gate.focused() && gate.accepted() == 1);
        VERIFY_IS_FALSE(gate.accept(batch, first)); // Replay.
        VERIFY_IS_TRUE(queue.push({ K::Character, 0, 'r' }));
        queue.presented(next);
        VERIFY_IS_TRUE(queue.push({ K::Blur }) && queue.publish(batch, testStream, 1));
        std::swap(batch.events[0], batch.events[1]);
        VERIFY_IS_FALSE(gate.accept(batch, next));
        std::swap(batch.events[0], batch.events[1]);
        batch.events[0].frame.revision = 4;
        VERIFY_IS_FALSE(gate.accept(batch, next));
        batch.events[0].frame = first;
        ++batch.first;
        VERIFY_IS_FALSE(gate.accept(batch, next)); // No gaps in input.
        --batch.first;
        VERIFY_IS_TRUE(gate.accept(batch, next) && !gate.focused() && gate.accepted() == 3);
        batch.first = 4;
        batch.count = 1;
        for (const auto event : { I::Event{ K::Key, 0, VK_UP }, I::Event{ K::Character, 0, 'x' }, I::Event{ K::Commit, 0, 0x4e2d }, I::Event{ K::Press }, I::Event{ K::Stop }, I::Event{ K::Replace } })
        {
            batch.events[0] = event;
            batch.events[0].frame = next;
            VERIFY_IS_FALSE(gate.accept(batch, next));
        }
        VERIFY_IS_TRUE(queue.push({ K::Detach }) && queue.closed() && !queue.push({ K::Focus }));
        VERIFY_IS_TRUE(queue.publish(batch, testStream, 3) && gate.accept(batch, next) && gate.closed());
        VERIFY_IS_TRUE(queue.publish(batch, testStream, 4) && !gate.accept(batch, next));
        I::Queue closing;
        VERIFY_IS_TRUE(closing.push({ K::Detach }) && closing.publish(batch, testStream, 0));
        VERIFY_IS_TRUE(I::Gate{ testStream }.accept(batch, {})); // X before first presentation.
    }

    void ScreenReplicaTests::InputInvalidBatches()
    {
        namespace I = ScreenLab::Interaction;
        using K = I::Kind;
        I::Gate gate{ testStream };
        const I::Frame shown{ 1, { 80, 25 }, 0 };
        I::Batch batch{ testStream, 1, 2 };
        batch.events[0] = { K::Focus };
        batch.events[0].frame = shown;
        const I::Event bad[]{
            { K::Commit, 0, 0xd800 },
            { K::Commit, 0, '\r' },
            { K::Character, 0, 0x110000 },
            { K::Character, 0xffff, 'a' },
            { K::Key, 0, VK_LEFT, 256 },
            { K::Key, 0, 'X' },
            { K::Press, 0, 0, 0, 80, 0 },
            { K::Release, 0, 0, 0, 1, 25 },
            { K::Wheel },
            { K::Resize, 0, 0, 0, 39, 10 },
            { K::Resize, 0, 0, 0, 200, 73 },
            { static_cast<K>(0xffff) },
        };
        for (const auto& invalid : bad)
        {
            batch.events[1] = invalid;
            batch.events[1].frame = shown;
            VERIFY_IS_TRUE(!gate.accept(batch, shown) && !gate.accepted() && !gate.focused());
        }
        batch.events[1] = { K::Stop };
        batch.events[1].frame = shown;
        batch.events[2] = batch.events[0];
        batch.count = 513;
        VERIFY_IS_FALSE(gate.accept(batch, shown));
        batch.count = 3;
        VERIFY_IS_FALSE(gate.accept(batch, shown)); // A stop cannot have a suffix.
        batch.count = 2;
        batch.events[1].frame.alternate = true;
        VERIFY_IS_FALSE(gate.accept(batch, shown));
        batch.events[1].frame = shown;
        VERIFY_IS_TRUE(gate.accept(batch, shown) && gate.closed() && gate.accepted() == 2);
    }

    void ScreenReplicaTests::ClustersAndRenditions()
    {
        Grid grid;
        grid.write(L"e\u0301\x1b[1;3;38;2;1;2;3;48;2;9;8;7m\u4e2d\x1b[m\r\n\x1b#6wide\r\n12345678901\u6587");
        Publisher publisher{ testStream };
        Replica client{ testStream };
        const auto first = publisher.next(grid.sample());
        VERIFY_ARE_EQUAL(0ull, first.base);
        VERIFY_ARE_EQUAL(4u, first.changed);
        VERIFY_IS_TRUE(client.apply(first.bytes) == Result::Applied);
        VERIFY_IS_TRUE(matches(grid.terminal, client.current()));
        const auto& lines = client.current().lines;
        VERIFY_IS_TRUE(lines[0].glyph(0) == L"e\u0301" && lines[0].glyph(1) == L"\u4e2d" && lines[0].glyph(2).empty());
        VERIFY_ARE_EQUAL(12u, lines[0].text.size()); // Same length as a plain row.
        VERIFY_ARE_EQUAL(0xff030201u, lines[0].runs.at(1).foreground);
        VERIFY_ARE_EQUAL(0xff070809u, lines[0].runs.at(1).background);
        VERIFY_IS_TRUE(lines[1].rendition == 1 && lines[1].width() == 6);
        VERIFY_IS_TRUE(lines[2].wrapped && lines[2].padded && lines[2].width() == 11);
        VERIFY_IS_TRUE(lines[3].glyph(0) == L"\u6587" && lines[3].glyph(1).empty());
        grid.write(L"\x1b[H\x1b[2K\U0001f680");
        const auto patch = publisher.next(grid.sample());
        VERIFY_ARE_EQUAL(1u, patch.changed);
        VERIFY_IS_TRUE(lines[0].glyph(0) == L"e\u0301"); // No borrowed string views.
        VERIFY_IS_TRUE(client.apply(patch.bytes) == Result::Applied && matches(grid.terminal, client.current()));
        VERIFY_IS_TRUE(lines[0].glyph(0) == L"\U0001f680");
    }

    void ScreenReplicaTests::ClusterBoundariesThroughEdits()
    {
        Grid grid{ { 23, 5 }, 6 };
        Publisher publisher{ testStream };
        Replica client{ testStream };
        // Use a different API (GlyphAt + DbcsAttrAt) as the oracle after
        // each fragment, including overwrites starting on a trailing cell.
        constexpr std::wstring_view edits[]{ L"\u4e2d", L"e", L"\u0301", L"\U0001f680", L"x", L"\x1b[31m\u6587", L"\x1b[1DX\x1b[m", L"\r\n", L"\x1b[3G\x1b[2P", L"\x1b[21G\u4e2d\u6587" };
        for (int i = 0; i < 150; ++i)
        {
            grid.write(edits[i % std::size(edits)]);
            const auto packet = publisher.next(grid.sample());
            if ((!packet.bytes.empty() && client.apply(packet.bytes) != Result::Applied) || !matches(grid.terminal, client.current()))
            {
                VERIFY_FAIL(L"Replica diverged from the native glyph and style oracle");
                break;
            }
        }
        VERIFY_IS_TRUE(client.revision() > 100);
    }

    void ScreenReplicaTests::CursorPaletteAndSelection()
    {
        Grid grid;
        grid.write(L"\x1b[31mcolor\x1b[m");
        Publisher publisher{ testStream };
        Replica client{ testStream };
        const auto send = [&](const unsigned rows) {
            const auto packet = publisher.next(grid.sample());
            VERIFY_ARE_EQUAL(rows, packet.changed);
            VERIFY_IS_TRUE(client.apply(packet.bytes) == Result::Applied && matches(grid.terminal, client.current()));
        };
        send(4);
        VERIFY_IS_TRUE(publisher.next(grid.sample()).bytes.empty());
        grid.write(L"\x1b[3;8H\x1b[?25l\x1b[6 q");
        send(0);
        VERIFY_IS_FALSE(client.current().view.cursor.visible);
        VERIFY_ARE_EQUAL(7u, client.current().view.cursor.x);
        VERIFY_ARE_EQUAL(2ull, client.revision());
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.GetRenderSettings().SetColorTableEntry(1, RGB(7, 17, 27));
        }
        send(1); // No cell mutation accompanied the palette change.
        VERIFY_ARE_EQUAL(0xff1b1107u, client.current().lines[0].runs.front().foreground);
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.SelectNewRegion({ 1, 0 }, { 3, 1 });
        }
        send(2);
        VERIFY_ARE_EQUAL(1u, client.current().lines[0].selectionStart);
        VERIFY_ARE_EQUAL(12u, client.current().lines[0].selectionEnd);
        VERIFY_IS_TRUE(client.current().lines[1].selectionEnd > 0);
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.ClearSelection();
        }
        send(2);
    }

    void ScreenReplicaTests::ResolvedWeightAndDamage()
    {
        Grid grid;
        {
            const auto lock = grid.terminal.LockForWriting();
            auto& settings = grid.terminal.GetRenderSettings();
            settings.SetRenderMode(Microsoft::Console::Render::RenderSettings::Mode::IntenseIsBold, false);
            settings.SetColorTableEntry(9, RGB(1, 2, 3));
        }
        // Intense index 1 can brighten to index 9. Intense truecolor instead
        // selects the bold face. The two effective colors alone cannot tell us.
        grid.write(L"\x1b[1;31mA\x1b[38;2;1;2;3mB\x1b[m");
        Publisher publisher{ testStream };
        Replica replica{ testStream };
        const auto first = publisher.next(grid.sample());
        VERIFY_IS_TRUE(replica.apply(first.bytes) == Result::Applied && replica.changedRows().count() == 4);
        const auto& runs = replica.current().lines.front().runs;
        VERIFY_IS_TRUE(runs.size() >= 2 && runs[0].foreground == runs[1].foreground && !runs[0].bold && runs[1].bold);
        grid.write(L"\x1b[3;1HC");
        VERIFY_IS_TRUE(replica.apply(publisher.next(grid.sample()).bytes) == Result::Applied);
        VERIFY_IS_TRUE(replica.changedRows().count() == 1 && replica.changedRows()[2]);
        VERIFY_IS_TRUE(replica.apply(first.bytes) == Result::Late && replica.changedRows()[2]);
        grid.write(L"\x1b[2;1H");
        VERIFY_IS_TRUE(replica.apply(publisher.next(grid.sample()).bytes) == Result::Applied && replica.changedRows().none());
        auto invalid = grid.sample();
        invalid.lines.front().ends = { 1, 1, 1, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
        VERIFY_IS_FALSE(invalid.valid()); // A single cluster cannot consume three columns.
    }

    void ScreenReplicaTests::ScrolledViewAndAlternate()
    {
        Grid grid{ { 8, 3 } };
        grid.write(L"one\r\ntwo\r\ntri\r\nfor\r\nfiv");
        Publisher publisher{ testStream };
        Replica client{ testStream };
        const auto show = [&](const bool full) {
            const auto packet = publisher.next(grid.sample());
            VERIFY_ARE_EQUAL(full, packet.base == 0);
            VERIFY_IS_TRUE(client.apply(packet.bytes) == Result::Applied && matches(grid.terminal, client.current()));
        };
        show(true);
        VERIFY_ARE_EQUAL(2u, client.current().view.top);
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.UserScrollViewport(0);
        }
        show(false);
        VERIFY_IS_TRUE(client.current().lines[0].text.starts_with(L"one"));
        VERIFY_ARE_EQUAL(4u, client.current().view.cursor.y); // Below the visible viewport.
        grid.write(L"\x1b[?1049h\x1b[Halt\x1b[?25l");
        show(true);
        VERIFY_IS_TRUE(client.current().view.alternate && client.current().lines[0].text.starts_with(L"alt"));
        grid.write(L"\x1b[?1049l");
        show(true);
        VERIFY_IS_FALSE(client.current().view.alternate);
    }

    void ScreenReplicaTests::ReflowRequiresSnapshot()
    {
        Grid grid{ { 16, 5 } };
        grid.write(L"12345678\u4e2d\u6587tail");
        Publisher publisher{ testStream };
        Replica client{ testStream };
        const auto before = publisher.next(grid.sample());
        VERIFY_IS_TRUE(client.apply(before.bytes) == Result::Applied);
        {
            const auto lock = grid.terminal.LockForWriting();
            VERIFY_ARE_EQUAL(S_OK, grid.terminal.UserResize({ 8, 4 }));
        }
        const auto resized = publisher.next(grid.sample());
        VERIFY_ARE_EQUAL(0ull, resized.base);
        VERIFY_IS_TRUE(client.apply(resized.bytes) == Result::Applied);
        VERIFY_IS_TRUE(client.current().lines[0].wrapped && client.current().lines[1].text.starts_with(L"\u4e2d\u6587tail"));
        VERIFY_IS_TRUE(client.apply(before.bytes) == Result::Late && matches(grid.terminal, client.current()));
    }

    void ScreenReplicaTests::RepairAfterLoss()
    {
        Grid grid;
        Publisher publisher{ testStream };
        Replica client{ testStream };
        const auto first = publisher.next(grid.sample());
        VERIFY_IS_TRUE(client.apply(first.bytes) == Result::Applied);
        grid.write(L"lost");
        const auto lost = publisher.next(grid.sample());
        grid.write(L"\x1b[2;2Hlater");
        const auto ahead = publisher.next(grid.sample());
        VERIFY_IS_TRUE(client.apply(ahead.bytes) == Result::NeedSnapshot);
        VERIFY_IS_TRUE(client.needsSnapshot() && client.snapshot() == first.bytes);
        VERIFY_IS_TRUE(client.apply(lost.bytes) == Result::Late);
        VERIFY_IS_TRUE(client.apply(ahead.bytes) == Result::NeedSnapshot);
        const auto refresh = publisher.next(grid.sample(), true);
        VERIFY_IS_TRUE(client.apply(refresh.bytes) == Result::Applied && matches(grid.terminal, client.current()));
        VERIFY_IS_TRUE(!client.needsSnapshot() && client.apply(refresh.bytes) == Result::Late);
        grid.write(L"!");
        VERIFY_IS_TRUE(client.apply(publisher.next(grid.sample()).bytes) == Result::Applied && matches(grid.terminal, client.current()));
    }

    void ScreenReplicaTests::RejectPartialAndForeignFrames()
    {
        Grid grid;
        Publisher publisher{ testStream };
        Replica client{ testStream };
        const auto original = publisher.next(grid.sample());
        VERIFY_IS_TRUE(client.apply(original.bytes) == Result::Applied);
        grid.write(L"changed\r\n\u4e2d\x1b[?25l");
        const auto next = publisher.next(grid.sample());
        const auto bytes = std::span{ next.bytes };
        for (size_t n = 0; n < bytes.size(); ++n)
        {
            if (client.apply(bytes.first(n)) != Result::Invalid || client.snapshot() != original.bytes)
            {
                VERIFY_FAIL(L"A truncated multi-row patch changed the displayed image");
                break;
            }
        }
        auto extra = next.bytes;
        extra.push_back(1);
        VERIFY_IS_TRUE(client.apply(extra) == Result::Invalid);
        extra = next.bytes;
        extra[0] ^= 1;
        VERIFY_IS_TRUE(client.apply(extra) == Result::Invalid);
        for (const auto stream : { Stream{ { 43 }, 2 }, Stream{ { 42 }, 4 } })
        {
            Replica other{ stream };
            VERIFY_IS_TRUE(other.apply(original.bytes) == Result::OtherStream && other.needsSnapshot());
            Publisher replacement{ stream };
            const auto packet = replacement.next(grid.sample());
            VERIFY_IS_TRUE(client.apply(packet.bytes) == Result::OtherStream);
            VERIFY_IS_TRUE(other.apply(packet.bytes) == Result::Applied);
        }
        VERIFY_IS_TRUE(client.snapshot() == original.bytes);
        VERIFY_IS_TRUE(client.apply(next.bytes) == Result::Applied && matches(grid.terminal, client.current()));
    }

    void ScreenReplicaTests::RejectMalformedRows()
    {
        Grid grid{ { 4, 2 } };
        Publisher publisher{ testStream };
        Replica replica{ testStream };
        const auto first = publisher.next(grid.sample());
        VERIFY_IS_TRUE(replica.apply(first.bytes) == Result::Applied);
        // TS5b: default colors add eight header bytes, and the resolved
        // weight adds one byte to each style run.
        constexpr size_t header = 77, emptyLine = 11 + 19;
        const auto refresh = publisher.next(grid.sample(), true);
        VERIFY_ARE_EQUAL(header + 2 * emptyLine, refresh.bytes.size());
        const auto rejects = [&](const size_t offset, const uint8_t value) {
            auto packet = refresh.bytes;
            packet.at(offset) = value;
            return replica.apply(packet) == Result::Invalid && replica.snapshot() == first.bytes && !replica.needsSnapshot();
        };
        VERIFY_IS_TRUE(rejects(3, 'a')); // Never decode a TS5a packet as TS5b.
        VERIFY_IS_TRUE(rejects(44, 0)); // Zero columns.
        VERIFY_IS_TRUE(rejects(header - 2, 1)); // Incomplete full frame.
        VERIFY_IS_TRUE(rejects(header + 2, 0x80)); // Unknown row flag.
        VERIFY_IS_TRUE(rejects(header + 5, 5)); // Selection past the line end.
        VERIFY_IS_TRUE(rejects(header + 11, 0)); // Empty style run.
        VERIFY_IS_TRUE(rejects(header + emptyLine - 1, 2)); // Invalid font flag.
        VERIFY_IS_TRUE(rejects(header + emptyLine, 0)); // Duplicate row index.
        VERIFY_IS_TRUE(replica.apply(Bytes(MaxBytes + 1)) == Result::Invalid);
        grid.write(L"\u4e2d");
        auto wide = publisher.next(grid.sample(), true);
        VERIFY_IS_TRUE(replica.apply(wide.bytes) == Result::Applied);
        const auto saved = replica.snapshot();
        wide = publisher.next(grid.sample(), true);
        wide.bytes.at(header + 11 + 6) = 0; // First cell of the CJK row would be a trailer.
        VERIFY_IS_TRUE(replica.apply(wide.bytes) == Result::Invalid && replica.snapshot() == saved);
    }

    static Image largestTextFrame()
    {
        Image image;
        image.view.columns = MaxColumns;
        image.view.rows = image.view.bufferHeight = MaxRows;
        Line row;
        for (uint16_t x = 1; x <= MaxColumns; ++x)
        {
            row.text.append(L"e\u0301\u0302\u0303");
            row.ends.push_back(static_cast<uint16_t>(row.text.size()));
            row.runs.push_back({ x, 0, 0, x, 0, x });
        }
        image.lines.assign(MaxRows, row);
        return image;
    }

    void ScreenReplicaTests::LargestTextFrame()
    {
        auto image = largestTextFrame();
        VERIFY_ARE_EQUAL(MaxUnits, image.lines.front().text.size() * image.lines.size());
        Publisher publisher{ testStream };
        Replica replica{ testStream };
        const auto full = publisher.next(std::move(image));
        VERIFY_IS_TRUE(full.bytes.size() <= MaxBytes && full.changed == MaxRows);
        VERIFY_IS_TRUE(replica.apply(full.bytes) == Result::Applied && replica.current() == publisher.current());
        auto excessive = replica.current();
        excessive.lines.back().text += L'\u0300';
        ++excessive.lines.back().ends.back();
        VERIFY_THROWS((void)publisher.next(std::move(excessive)), std::invalid_argument);
        VERIFY_ARE_EQUAL(1ull, publisher.revision());
    }

    void ScreenReplicaTests::CumulativeLimit()
    {
        Grid grid{ { 2, 18 } };
        auto heavy = grid.sample();
        auto light = heavy;
        for (size_t i = 0; i < 16; ++i)
        {
            auto& row = heavy.lines[i];
            row.text.assign(32767, L'\u0301');
            row.text.front() = L'e';
            row.ends = { 32766, 32767 };
        }
        Publisher publisher{ testStream };
        Replica client{ testStream };
        VERIFY_IS_TRUE(client.apply(publisher.next(heavy).bytes) == Result::Applied);
        // An inconsistent sender can submit a small, individually legal patch
        // that exceeds the total limit only when merged with the real base.
        Publisher bad{ testStream };
        (void)bad.next(light);
        light.lines[16] = heavy.lines[0];
        VERIFY_IS_TRUE(client.apply(bad.next(light).bytes) == Result::Invalid);
        VERIFY_IS_TRUE(client.revision() == 1 && client.current() == heavy);
        heavy.lines.back().runs.front().end = 0;
        VERIFY_THROWS((void)publisher.next(heavy), std::invalid_argument);
        VERIFY_ARE_EQUAL(1ull, publisher.revision());
    }

    void ScreenReplicaTests::CoalesceBeforeRevision()
    {
        Grid grid;
        Latest pending;
        Publisher publisher{ testStream };
        Replica client{ testStream };
        VERIFY_IS_TRUE(client.apply(publisher.next(grid.sample()).bytes) == Result::Applied);
        unsigned displaced{};
        for (int n = 0; n < 128; ++n)
        {
            grid.write(fmt::format(L"\x1b[H{:03}", n));
            displaced += pending.offer(grid.sample());
        }
        VERIFY_ARE_EQUAL(127u, displaced);
        auto image = pending.take();
        VERIFY_IS_TRUE(image && !pending.take());
        const auto packet = publisher.next(std::move(*image));
        VERIFY_IS_TRUE(packet.base == 1 && packet.revision == 2 && packet.changed == 1);
        VERIFY_IS_TRUE(client.apply(packet.bytes) == Result::Applied && matches(grid.terminal, client.current()));
        VERIFY_IS_TRUE(client.current().lines[0].text.starts_with(L"127"));
    }

    void ScreenReplicaTests::SynchronizedAndUnsupported()
    {
        Grid grid;
        using Clock = std::chrono::steady_clock;
        static thread_local Clock::time_point now;
        now = {};
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.GetRenderSettings().SetSynchronizedOutputClock([]() noexcept { return now; });
        }
        grid.write(L"ready");
        auto visible = grid.sample();
        grid.write(L"\x1b[?2026h\x1b[Hlater");
        VERIFY_ARE_EQUAL(S_FALSE, Capture(grid.terminal, visible));
        VERIFY_IS_TRUE(visible.lines[0].text.starts_with(L"ready"));
        now += std::chrono::milliseconds{ 100 };
        VERIFY_ARE_EQUAL(S_OK, Capture(grid.terminal, visible));
        VERIFY_IS_TRUE(visible.lines[0].text.starts_with(L"later"));
        Grid oversized{ { 513, 2 } };
        VERIFY_ARE_EQUAL(E_BOUNDS, Capture(oversized.terminal, visible));
        grid.write(L"\x1b[H\x1bPq~\x1b\\");
        VERIFY_ARE_EQUAL(E_NOTIMPL, Capture(grid.terminal, visible));
        VERIFY_IS_TRUE(visible.lines[0].text.starts_with(L"later"));
    }

    void ScreenReplicaTests::ScreenStreamTransport()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:45")
        END_TEST_METHOD_PROPERTIES()
        using namespace ScreenLab;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        Grid grid{ { 120, 40 } };
        grid.write(L"\x1b[38;2;9;220;120mTS5  e\u0301\u4e2d\u6587\x1b[m\r\nrow 2");
        Publisher publisher{ testStream };
        Replica reference{ testStream };
        Transport viewer{ directory, testStream };
        const auto verify = [&](const Packet& packet, const Result outcome) {
            const auto previous = viewer.atlas();
            VERIFY_IS_TRUE(reference.apply(packet.bytes) == outcome);
            VERIFY_IS_TRUE(viewer.send(packet.bytes) == outcome);
            VERIFY_IS_TRUE(viewer.equals(reference));
            if (previous.enabled)
            {
                const auto rendered = viewer.atlas();
                VERIFY_ARE_EQUAL(previous.frames + (outcome == Result::Applied ? 1u : 0u), rendered.frames);
                VERIFY_ARE_EQUAL(reference.revision(), rendered.revision);
                VERIFY_ARE_EQUAL(reference.changedRows().count(), static_cast<size_t>(rendered.projectedRows));
            }
            if (outcome == Result::Applied)
            {
                VERIFY_IS_TRUE(reference.current() == publisher.current() && matches(grid.terminal, reference.current()));
            }
        };
        const auto first = publisher.next(grid.sample());
        verify(first, Result::Applied);
        grid.write(L"\x1b[10;2H\x1b[?25l");
        const auto cursor = publisher.next(grid.sample());
        VERIFY_ARE_EQUAL(0u, cursor.changed);
        verify(cursor, Result::Applied);
        grid.write(L"lost update");
        const auto lost = publisher.next(grid.sample());
        grid.write(L"\x1b[3;1Hnext");
        const auto gap = publisher.next(grid.sample());
        verify(gap, Result::NeedSnapshot);
        verify(lost, Result::Late);
        const auto repair = publisher.next(grid.sample(), true);
        verify(repair, Result::Applied);
        verify(first, Result::Late);
        VERIFY_IS_TRUE(viewer.send({}, Request::Repaint) == Result::Applied && viewer.equals(reference));
        grid.write(L"\x1b[?1049h\x1b[Halt");
        verify(publisher.next(grid.sample()), Result::Applied);
        grid.write(L"\x1b[?1049l");
        verify(publisher.next(grid.sample()), Result::Applied);
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.SelectNewRegion({ 0, 0 }, { 8, 1 });
        }
        const auto selection = publisher.next(grid.sample());
        VERIFY_ARE_EQUAL(2u, selection.changed);
        VERIFY_IS_TRUE(viewer.send(std::span{ selection.bytes }.first(selection.bytes.size() - 1)) == Result::Invalid && viewer.equals(reference));
        verify(selection, Result::Applied);
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.ClearSelection();
        }
        const auto inFlight = publisher.next(grid.sample());
        viewer.park(inFlight);
        Latest pending;
        unsigned displaced{};
        for (int n = 0; n < 128; ++n)
        {
            grid.write(fmt::format(L"\x1b[5;1H{:03}", n));
            displaced += pending.offer(grid.sample());
        }
        VERIFY_ARE_EQUAL(127u, displaced);
        VERIFY_IS_TRUE(viewer.release() == Result::Applied && reference.apply(inFlight.bytes) == Result::Applied && viewer.equals(reference));
        auto queued = pending.take();
        VERIFY_IS_TRUE(queued.has_value() && !pending.take());
        const auto newest = publisher.next(std::move(*queued));
        VERIFY_IS_TRUE(newest.base == inFlight.revision && newest.changed == 1);
        verify(newest, Result::Applied);
        VERIFY_IS_TRUE(viewer.stop());

        // A replacement viewer starts empty, even though the owner, session
        // and terminal remain the same. A complete old snapshot is stale too.
        const Stream replacement{ testStream.session, 4 };
        Transport next{ directory, replacement };
        VERIFY_ARE_NOT_EQUAL(viewer.pid(), next.pid());
        VERIFY_IS_TRUE(next.send(repair.bytes) == Result::OtherStream && !next.revision());
        Publisher newBinding{ replacement };
        Replica fresh{ replacement };
        const auto packet = newBinding.next(grid.sample());
        VERIFY_IS_TRUE(fresh.apply(packet.bytes) == Result::Applied && matches(grid.terminal, fresh.current()));
        VERIFY_IS_TRUE(next.send(packet.bytes) == Result::Applied && next.equals(fresh));
        VERIFY_IS_TRUE(next.send({}, Request::Repaint) == Result::Applied && next.equals(fresh));
        // Exercise the actual slot in both directions with all three limits
        // simultaneously saturated, not just the small 120x40 fixture.
        const auto largest = newBinding.next(largestTextFrame());
        VERIFY_IS_TRUE(!largest.base && largest.bytes.size() < MaxBytes);
        VERIFY_IS_TRUE(fresh.apply(largest.bytes) == Result::Applied && fresh.current() == newBinding.current());
        VERIFY_IS_TRUE(next.send(largest.bytes, Request::VerifyWire) == Result::Applied && next.equals(fresh));
        VERIFY_IS_TRUE(next.stop());
        WEX::Logging::Log::Comment(fmt::format(L"TS5 transport owner={} viewers={}/{} full={} cursor={} gap={} repair={} selection={} max={} raster=2 displaced=127", GetCurrentProcessId(), viewer.pid(), next.pid(), first.bytes.size(), cursor.bytes.size(), gap.revision, repair.revision, selection.bytes.size(), largest.bytes.size()).c_str());
    }

#ifdef _DEBUG
    void ScreenReplicaTests::AtlasPixelParity()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:1:00")
        END_TEST_METHOD_PROPERTIES()
        namespace Render = Microsoft::Console::Render;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        ScreenLab::Transport viewer{ directory, testStream };
        VERIFY_IS_TRUE(viewer.atlas().enabled != 0);
        Publisher publisher{ testStream };
        const wil::unique_hmodule composition{ LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) };
        THROW_LAST_ERROR_IF(!composition);
        Grid grid{ { 40, 8 } };
        Render::AtlasEngine engine;
        Render::ScreenReplicaDraw oracle;
        FontInfo font{ L"Consolas", 0, FW_NORMAL, { 0, 16 }, CP_UTF8 };
        const auto cell = Render::ScreenReplicaDraw::Configure(engine, nullptr, font);
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.SetFontInfo(font);
            auto& settings = grid.terminal.GetRenderSettings();
            settings.SetColorAlias(ColorAlias::DefaultForeground, TextColor::DEFAULT_FOREGROUND, RGB(219, 226, 249));
            settings.SetColorAlias(ColorAlias::DefaultBackground, TextColor::DEFAULT_BACKGROUND, RGB(11, 27, 43));
            settings.SetColorTableEntry(TextColor::SELECTION_BACKGROUND, RGB(215, 171, 65));
            grid.renderer->AddRenderEngine(&engine);
        }
        const auto detach = wil::scope_exit([&]() {
            const auto lock = grid.terminal.LockForWriting();
            grid.renderer->RemoveRenderEngine(&engine);
        });
        size_t cases{}, pixels{};
        std::vector<uint32_t> previous;
        // One path paints the original live Terminal with all rows invalidated.
        // The other only sees packets, reuses unchanged rows and owns a separate
        // D3D device. Compare the two back buffers before DXGI presentation.
        const auto compare = [&](const wchar_t* step, const bool snapshot = false) {
            const auto packet = publisher.next(grid.sample());
            const auto& view = publisher.current().view;
            VERIFY_IS_TRUE(!packet.bytes.empty() && (packet.base == 0) == snapshot);
            VERIFY_IS_TRUE(viewer.send(packet.bytes) == Result::Applied);
            const auto remote = viewer.atlas();
            VERIFY_IS_TRUE(remote.revision == packet.revision && remote.projectedRows == packet.changed);
            VERIFY_IS_TRUE(remote.cellWidth == static_cast<unsigned>(cell.width) && remote.cellHeight == static_cast<unsigned>(cell.height));
            {
                const auto lock = grid.terminal.LockForWriting();
                THROW_IF_FAILED(engine.SetWindowSize({ view.columns * cell.width, view.rows * cell.height }));
                grid.renderer->TriggerRedrawAll();
            }
            engine.WaitUntilCanRender();
            VERIFY_ARE_EQUAL(S_OK, oracle.Paint(*grid.renderer, engine, true));
            const auto actual = viewer.pixels();
            VERIFY_ARE_EQUAL(oracle.pixels.size(), actual.size());
            VERIFY_IS_TRUE(!actual.empty() && std::ranges::any_of(actual, [&](auto pixel) { return pixel != actual.front(); }));
            VERIFY_IS_TRUE(previous != actual); // Two identical stale rasters cannot pass.
            previous = actual;
            const auto [expected, got] = std::ranges::mismatch(oracle.pixels, actual);
            if (expected != oracle.pixels.end())
            {
                const auto index = static_cast<size_t>(expected - oracle.pixels.begin());
                WEX::Logging::Log::Error(fmt::format(L"TS5b {} pixel ({},{}) expected={:08X} got={:08X}", step, index % remote.width, index / remote.width, *expected, *got).c_str());
                VERIFY_FAIL(L"Atlas replica changed a pixel");
            }
            ++cases;
            pixels += actual.size();
            WEX::Logging::Log::Comment(fmt::format(L"TS5b identical step={} revision={} changed={} pixels={}x{}", step, packet.revision, packet.changed, remote.width, remote.height).c_str());
        };
        grid.write(L"\x1b[HAtlas ABxyE   e\u0301\u4e2d\u6587 \U0001f680\r\n\x1b[1;31mindex\x1b[38;2;11;175;47mRGB\x1b[m");
        compare(L"clusters", true);
        grid.write(L"\x1b[1;17H\x1b[2 q");
        compare(L"wide-cursor");
        grid.write(L"\x1b[?25l");
        compare(L"hidden-cursor");
        grid.write(L"\x1b[3;1H\x1b[2;3;4;38;2;55;178;220mA\x1b[m\x1b[7mReverse\x1b[m \x1b[9mstrike\x1b[m");
        compare(L"styles");
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.GetRenderSettings().SetColorTableEntry(9, RGB(111, 170, 231));
        }
        compare(L"palette");
        const auto unselected = oracle.pixels;
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.SelectNewRegion({ 2, 0 }, { 5, 2 });
        }
        compare(L"selection");
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.ClearSelection();
        }
        compare(L"clear-selection");
        VERIFY_IS_TRUE(unselected == oracle.pixels);
        grid.write(L"\x1b[4;1H\x1b#6Double\x1b[5;40H\u4e2d\u6587");
        compare(L"wide-wrap");
        grid.write(L"\x1b[?1049h\x1b[HAlternate screen\x1b[?25h");
        compare(L"alternate", true);
        grid.write(L"\x1b[?1049l");
        compare(L"primary", true);
        grid.write(L"\x1b[8;1H1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7\r\n8\r\n9");
        compare(L"scroll");
        {
            const auto lock = grid.terminal.LockForWriting();
            grid.terminal.UserScrollViewport(0);
        }
        compare(L"history");
        {
            const auto lock = grid.terminal.LockForWriting();
            VERIFY_ARE_EQUAL(S_OK, grid.terminal.UserResize({ 28, 6 }));
        }
        compare(L"resize", true);
        VERIFY_IS_TRUE(viewer.send({}, ScreenLab::Request::Repaint) == Result::Applied);
        VERIFY_IS_TRUE(viewer.atlas().recoveries == 1 && viewer.pixels() == oracle.pixels);
        VERIFY_IS_TRUE(viewer.stop());
        WEX::Logging::Log::Comment(fmt::format(L"TS5b parity cases={} compared={} different=0 recoveries={} viewer={}", cases, pixels, viewer.atlas().recoveries, viewer.pid()).c_str());
    }
#endif

    namespace
    {
        struct Usage
        {
            uint64_t cpu100ns;
            uint64_t cycles;
            size_t privateBytes;
        };

        Usage usage(const HANDLE process)
        {
            FILETIME created{}, exited{}, kernel{}, user{};
            PROCESS_MEMORY_COUNTERS_EX memory{};
            uint64_t cycles{};
            THROW_IF_WIN32_BOOL_FALSE(QueryProcessCycleTime(process, &cycles));
            THROW_IF_WIN32_BOOL_FALSE(GetProcessTimes(process, &created, &exited, &kernel, &user));
            THROW_IF_WIN32_BOOL_FALSE(K32GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)));
            return { std::bit_cast<uint64_t>(kernel) + std::bit_cast<uint64_t>(user), cycles, memory.PrivateUsage };
        }

        struct Timings
        {
            std::array<uint64_t, 120> ns{};
            uint64_t p95us()
            {
                std::ranges::sort(ns);
                return ns[ns.size() * 95 / 100 - 1] / 1000;
            }
        };
    }

    void ScreenReplicaTests::ScreenStreamCost()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:2:00")
        END_TEST_METHOD_PROPERTIES()
        using Clock = std::chrono::steady_clock;
        const auto nanos = [](auto duration) { return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count(); };
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        Grid grid{ { 120, 40 } };
        ScreenLab::Transport viewer{ directory, testStream };
        Publisher publisher{ testStream };
        const auto fill = [&](const wchar_t cell) {
            std::wstring text;
            for (int y = 1; y <= 40; ++y)
            {
                text.append(fmt::format(L"\x1b[{};1H", y)).append(118, cell);
            }
            grid.write(text);
        };
        fill(L'a');
        const auto initial = publisher.next(grid.sample());
        VERIFY_IS_TRUE(viewer.send(initial.bytes) == Result::Applied);
        for (const std::wstring_view mode : { L"cursor", L"sparse", L"forced", L"dense" })
        {
            Timings capture, encode, apply, roundtrip, projection, wait, render;
            const auto before = viewer.atlas();
            size_t bytes{}, changed{};
            const auto ownerStart = usage(GetCurrentProcess());
            const auto viewerStart = usage(viewer.process());
            for (size_t i = 0; i < capture.ns.size(); ++i)
            {
                if (mode == L"cursor")
                {
                    grid.write(fmt::format(L"\x1b[2;{}H", i + 1));
                }
                else if (mode == L"dense")
                {
                    fill(i % 2 ? L'X' : L'Y');
                }
                else
                {
                    grid.write(fmt::format(L"\x1b[2;1H{:06}", i));
                }
                const auto begin = Clock::now();
                auto sample = grid.sample();
                const auto captured = Clock::now();
                const auto frame = publisher.next(std::move(sample), mode == L"forced");
                const auto encoded = Clock::now();
                const auto result = viewer.send(frame.bytes, ScreenLab::Request::Present);
                const auto consumed = Clock::now();
                THROW_HR_IF(E_FAIL, result != Result::Applied || viewer.revision() != frame.revision);
                capture.ns[i] = nanos(captured - begin);
                encode.ns[i] = nanos(encoded - captured);
                apply.ns[i] = viewer.applyNs();
                roundtrip.ns[i] = nanos(consumed - begin);
                if (const auto atlas = viewer.atlas(); atlas.enabled)
                {
                    THROW_HR_IF(E_FAIL, atlas.revision != frame.revision || atlas.projectedRows != frame.changed);
                    projection.ns[i] = atlas.projectionNs;
                    wait.ns[i] = atlas.waitNs;
                    render.ns[i] = atlas.renderNs;
                }
                bytes += frame.bytes.size();
                changed += frame.changed;
            }
            const auto ownerEnd = usage(GetCurrentProcess());
            const auto viewerEnd = usage(viewer.process());
            const auto count = capture.ns.size();
            const auto rows = mode == L"cursor" ? 0u : (mode == L"sparse" ? 1u : 40u);
            VERIFY_ARE_EQUAL(rows * count, changed);
            if (rows < 40)
            {
                VERIFY_IS_TRUE(bytes < initial.bytes.size() * count / 10);
            }
            const auto report = fmt::format(L"TS5 cost mode={} frames={} bytes={} rows={} p95_us[capture,encode,apply,total]={},{},{},{} cpu_ms[owner,viewer]={:.2f},{:.2f} cycles/frame[owner,viewer]={},{} private_KiB[owner,viewer]={},{}",
                                            mode,
                                            count,
                                            bytes,
                                            changed,
                                            capture.p95us(),
                                            encode.p95us(),
                                            apply.p95us(),
                                            roundtrip.p95us(),
                                            (ownerEnd.cpu100ns - ownerStart.cpu100ns) / 10000.0,
                                            (viewerEnd.cpu100ns - viewerStart.cpu100ns) / 10000.0,
                                            (ownerEnd.cycles - ownerStart.cycles) / count,
                                            (viewerEnd.cycles - viewerStart.cycles) / count,
                                            ownerEnd.privateBytes / 1024,
                                            viewerEnd.privateBytes / 1024);
            WEX::Logging::Log::Comment(report.c_str());
            if (const auto atlas = viewer.atlas(); atlas.enabled)
            {
                VERIFY_ARE_EQUAL(count, static_cast<size_t>(atlas.frames - before.frames));
                WEX::Logging::Log::Comment(fmt::format(L"TS5b WARP mode={} frames={} p95_us[project,wait,draw+submit]={},{},{} occluded={}", mode, count, projection.p95us(), wait.p95us(), render.p95us(), atlas.occluded - before.occluded).c_str());
            }
        }
        VERIFY_IS_TRUE(viewer.stop());
    }
}
