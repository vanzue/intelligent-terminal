// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "precomp.h"
#include "WexTestClass.h"
#include "../../inc/consoletaeftemplates.hpp"

#include "../textBuffer.hpp"
#include "../../renderer/inc/DummyRenderer.hpp"
#include "../../types/inc/GlyphWidth.hpp"

#include <IDataSource.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

template<>
class WEX::TestExecution::VerifyOutputTraits<wchar_t>
{
public:
    static WEX::Common::NoThrowString ToString(const wchar_t& wch)
    {
        return WEX::Common::NoThrowString().Format(L"'%c'", wch);
    }
};

using namespace WEX::Common;
using namespace WEX::Logging;
using namespace WEX::TestExecution;

namespace
{
    struct TestRow
    {
        std::wstring_view text;
        bool wrap;
    };

    struct TestBuffer
    {
        til::size size;
        std::vector<TestRow> rows;
        til::point cursor;
    };

    struct TestCase
    {
        std::wstring_view name;
        std::vector<TestBuffer> buffers;
    };

    static const TestCase testCases[] = {
        TestCase{
            L"No reflow required",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"AB    ", false },
                        { L"$     ", false },
                        { L"CD    ", false },
                        { L"EFG   ", false },
                        { L"      ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        { L"AB   ", false },
                        { L"$    ", false },
                        { L"CD   ", false },
                        { L"EFG  ", false },
                        { L"     ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
                TestBuffer{
                    { 4, 5 },
                    {
                        { L"AB  ", false },
                        { L"$   ", false },
                        { L"CD  ", false },
                        { L"EFG ", false },
                        { L"    ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
            },
        },
        TestCase{
            L"SBCS, cursor remains in buffer, no circling, no original wrap",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        { L"ABCDE", true },
                        { L"F    ", false },
                        { L"$    ", false },
                        { L"     ", false },
                        { L"     ", false },
                    },
                    { 0, 2 }, // cursor on $
                },
                TestBuffer{
                    { 6, 5 }, // grow width back to original
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
                TestBuffer{
                    { 7, 5 }, // grow width wider than original
                    {
                        { L"ABCDEF ", false },
                        { L"$      ", false },
                        { L"       ", false },
                        { L"       ", false },
                        { L"       ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
            },
        },
        TestCase{
            L"SBCS, cursor remains in buffer, no circling, with original wrap",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", true },
                        { L"G$    ", false },
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 1, 1 }, // cursor on $
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        { L"ABCDE", true },
                        { L"FG$  ", false },
                        { L"     ", false },
                        { L"     ", false },
                        { L"     ", false },
                    },
                    { 2, 1 }, // cursor on $
                },
                TestBuffer{
                    { 6, 5 }, // grow width back to original
                    {
                        { L"ABCDEF", true },
                        { L"G$    ", false },
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 1, 1 }, // cursor on $
                },
                TestBuffer{
                    { 7, 5 }, // grow width wider than original
                    {
                        { L"ABCDEFG", true },
                        { L"$      ", false },
                        { L"       ", false },
                        { L"       ", false },
                        { L"       ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
            },
        },
        TestCase{
            L"SBCS line padded with spaces (to wrap)",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"AB    ", true }, // AB    $     CD is one long wrapped line
                        { L"$     ", true },
                        { L"CD    ", false },
                        { L"EFG   ", false },
                        { L"      ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
                TestBuffer{
                    { 7, 5 }, // reduce width by 1
                    {
                        { L"AB    $", true },
                        { L"     CD", false }, // CD ends with a newline -> .wrap = false
                        { L"EFG    ", false },
                        { L"       ", false },
                        { L"       ", false },
                    },
                    { 6, 0 }, // cursor on $
                },
                TestBuffer{
                    { 8, 5 },
                    {
                        { L"AB    $ ", true },
                        { L"    CD  ", false },
                        { L"EFG     ", false },
                        { L"        ", false },
                        { L"        ", false },
                    },
                    { 6, 0 }, // cursor on $
                },
            },
        },
        TestCase{
            L"DBCS, cursor remains in buffer, no circling, with original wrap",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        //--0123456--
                        { L"カタカ", true }, // KA TA KA
                        { L"ナ$   ", false }, // NA
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 2, 1 }, // cursor on $
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        //--012345--
                        { L"カタ ", true }, // KA TA [FORCED SPACER]
                        { L"カナ$", false }, // KA NA
                        { L"     ", false },
                        { L"     ", false },
                        { L"     ", false },
                    },
                    { 4, 1 }, // cursor on $
                },
                TestBuffer{
                    { 6, 5 }, // grow width back to original
                    {
                        //--0123456--
                        { L"カタカ", true }, // KA TA KA
                        { L"ナ$   ", false }, // NA
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 2, 1 }, // cursor on $
                },
                TestBuffer{
                    { 7, 5 }, // grow width wider than original (by one; no visible change!)
                    {
                        //--0123456--
                        { L"カタカ ", true }, // KA TA KA [FORCED SPACER]
                        { L"ナ$    ", false }, // NA
                        { L"       ", false },
                        { L"       ", false },
                        { L"       ", false },
                    },
                    { 2, 1 }, // cursor on $
                },
                TestBuffer{
                    { 8, 5 }, // grow width enough to fit second DBCS
                    {
                        //--01234567--
                        { L"カタカナ", true }, // KA TA KA NA
                        { L"$       ", false },
                        { L"        ", false },
                        { L"        ", false },
                        { L"        ", false },
                    },
                    { 0, 1 }, // cursor on $
                },
            },
        },
        TestCase{
            L"SBCS, cursor remains in buffer, with circling, no original wrap",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"GHIJKL", false },
                        { L"MNOPQR", false },
                        { L"STUVWX", false },
                    },
                    { 0, 1 }, // cursor on $
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        { L"$    ", false },
                        { L"GHIJK", true },
                        { L"L    ", false },
                        { L"MNOPQ", true },
                        { L"R    ", false },
                    },
                    { 0, 0 },
                },
                TestBuffer{
                    { 6, 5 }, // going back to 6,5, the data lost has been destroyed
                    {
                        { L"$     ", false },
                        { L"GHIJKL", false },
                        { L"MNOPQR", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 0, 0 },
                },
            },
        },
        TestCase{
            // The cursor is not found during character insertion.
            // Instead, it is found off the right edge of the text. This triggers
            // a separate cursor found codepath in the original algorithm.
            L"SBCS, cursor off rightmost char in non-wrapped line",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 1, 1 }, // cursor *after* $
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        { L"ABCDE", true },
                        { L"F    ", false },
                        { L"$    ", false },
                        { L"     ", false },
                        { L"     ", false },
                    },
                    { 1, 2 }, // cursor follows space after $ to next line
                },
            },
        },
        TestCase{
            L"SBCS, cursor off rightmost char in wrapped line, which is then pushed off bottom",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", true },
                        { L"GHIJKL", true },
                        { L"MNOPQR", true },
                        { L"STUVWX", true },
                        { L"YZ0 $ ", false },
                    },
                    { 5, 4 }, // cursor *after* $
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        { L"FGHIJ", true },
                        { L"KLMNO", true },
                        { L"PQRST", true },
                        { L"UVWXY", true },
                        { L"Z0 $ ", false },
                    },
                    { 4, 4 }, // cursor follows space after $ to newly introduced bottom line
                },
            },
        },
        TestCase{
            L"SBCS, cursor off in space to far right of text (end of buffer content)",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 5, 1 }, // The cursor is 5 columns to the right of the $ (last column).
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        { L"ABCDE", true },
                        { L"F    ", false },
                        // The reflow implementation marks a wrapped cursor as a forced row-wrap (= the row is padded with whitespace), so that when
                        // the buffer is enlarged again, we restore the original cursor position correctly. That's why it says .cursor={5,1} below.
                        { L"$    ", true },
                        { L"     ", false },
                        { L"     ", false },
                    },
                    { 0, 3 }, // $ is now at 0,2 and the cursor used to be 5 columns to the right. -> 0,3
                },
                TestBuffer{
                    { 6, 5 }, // grow back to original size
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 5, 1 },
                },
            },
        },
        TestCase{
            L"SBCS, cursor off in space to far right of text (middle of buffer content)",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"BLAH  ", false },
                        { L"BLAH  ", false },
                        { L"      ", false },
                    },
                    { 5, 1 }, // The cursor is 5 columns to the right of the $ (last column).
                },
                TestBuffer{
                    { 5, 5 }, // reduce width by 1
                    {
                        { L"F    ", false },
                        // The reflow implementation pads the row with the cursor with whitespace.
                        // Search for "REFLOW_JANK_CURSOR_WRAP" to find the corresponding code.
                        { L"$    ", true },
                        { L"     ", false },
                        { L"BLAH ", false },
                        { L"BLAH ", false },
                    },
                    { 0, 2 },
                },
                TestBuffer{
                    { 6, 5 }, // grow back to original size
                    {
                        { L"F     ", false },
                        { L"$     ", false },
                        { L"BLAH  ", false },
                        { L"BLAH  ", false },
                        { L"      ", false },
                    },
                    { 5, 1 },
                },
            },
        },
        TestCase{
            // Shrinking the buffer this much forces a multi-line wrap before the cursor
            L"SBCS, cursor off in space to far right of text (end of buffer content), aggressive shrink",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"      ", false },
                        { L"      ", false },
                        { L"      ", false },
                    },
                    { 5, 1 }, // The cursor is 5 columns to the right of the $ (last column).
                },
                TestBuffer{
                    { 2, 5 }, // reduce width aggressively
                    {
                        { L"CD", true },
                        { L"EF", false },
                        { L"$ ", true },
                        { L"  ", true },
                        { L"  ", false },
                    },
                    { 1, 4 },
                },
            },
        },
        TestCase{
            L"SBCS, cursor off in space to far right of text (end of buffer content), fully wrapped, aggressive shrink",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", true },
                        { L"$     ", true },
                        { L"      ", true },
                        { L"      ", true },
                        { L"      ", true },
                    },
                    { 5, 1 }, // cursor in space far after $
                },
                TestBuffer{
                    { 2, 5 }, // reduce width aggressively
                    {
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                    },
                    { 1, 0 },
                },
            },
        },
        TestCase{
            L"SBCS, cursor off in space to far right of text (middle of buffer content), fully wrapped, aggressive shrink",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", true },
                        { L"$     ", true },
                        { L"      ", true },
                        { L"      ", true },
                        { L"     Q", true },
                    },
                    { 5, 1 }, // cursor in space far after $
                },
                TestBuffer{
                    { 2, 5 }, // reduce width aggressively
                    {
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                    },
                    { 1, 0 },
                },
            },
        },
        TestCase{
            L"SBCS, cursor off in space to far right of text (middle of buffer content), partially wrapped, aggressive shrink",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"      ", false },
                        { L"      ", true },
                        { L"     Q", true },
                    },
                    { 5, 1 }, // cursor in space far after $
                },
                TestBuffer{
                    { 2, 5 }, // reduce width aggressively
                    {
                        { L"  ", false },
                        { L"  ", false },
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                    },
                    { 1, 0 },
                },
            },
        },
        TestCase{
            // This triggers the cursor being walked forward w/ newlines to maintain
            // distance from the last char in the buffer
            L"SBCS, cursor at end of buffer; otherwise, same as previous test",
            {
                TestBuffer{
                    { 6, 5 },
                    {
                        { L"ABCDEF", false },
                        { L"$     ", false },
                        { L"     Q", true },
                        { L"      ", true },
                        { L"      ", true },
                    },
                    { 5, 4 }, // cursor at end of buffer
                },
                TestBuffer{
                    { 2, 5 }, // reduce width aggressively
                    {
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", true },
                        { L"  ", false },
                    },
                    { 1, 4 },
                },
            },
        },
    };
}

extern "C" HRESULT __declspec(dllexport) __cdecl ReflowTestDataSource(IDataSource** ppDataSource, void*)
{
    auto source{ Microsoft::WRL::Make<ArrayIndexTaefAdapterSource>() };
    return source.CopyTo(ppDataSource);
}

class ReflowTests
{
    TEST_CLASS(ReflowTests);

    static DummyRenderer renderer;
    static std::unique_ptr<TextBuffer> _textBufferFromTestBuffer(const TestBuffer& testBuffer)
    {
        auto buffer = std::make_unique<TextBuffer>(testBuffer.size, TextAttribute{ 0x7 }, 0, false, &renderer);

        til::CoordType y = 0;
        for (const auto& testRow : testBuffer.rows)
        {
            auto& row{ buffer->GetMutableRowByOffset(y) };

            row.SetWrapForced(testRow.wrap);

            til::CoordType x = 0;
            for (const auto& ch : testRow.text)
            {
                const til::CoordType width = IsGlyphFullWidth(ch) ? 2 : 1;
                row.ReplaceCharacters(x, width, { &ch, 1 });
                x += width;
            }

            y++;
        }

        buffer->GetCursor().SetPosition(testBuffer.cursor);
        return buffer;
    }

    static std::unique_ptr<TextBuffer> _textBufferByReflowingTextBuffer(TextBuffer& originalBuffer, const til::size newSize)
    {
        auto buffer = std::make_unique<TextBuffer>(newSize, TextAttribute{ 0x7 }, 0, false, &renderer);
        TextBuffer::Reflow(originalBuffer, *buffer);
        return buffer;
    }

    static void _compareTextBufferAgainstTestBuffer(const TextBuffer& buffer, const TestBuffer& testBuffer)
    {
        VERIFY_ARE_EQUAL(testBuffer.cursor, buffer.GetCursor().GetPosition());
        VERIFY_ARE_EQUAL(testBuffer.size, buffer.GetSize().Dimensions());

        til::CoordType y = 0;
        for (const auto& testRow : testBuffer.rows)
        {
            NoThrowString indexString;
            const auto& row{ buffer.GetRowByOffset(y) };

            indexString.Format(L"[Row %d]", y);
            VERIFY_ARE_EQUAL(testRow.wrap, row.WasWrapForced(), indexString);

            til::CoordType x = 0;
            til::CoordType j = 0;
            for (const auto& ch : testRow.text)
            {
                indexString.Format(L"[Cell %d, %d; Text line index %d]", x, y, j);

                if (IsGlyphFullWidth(ch))
                {
                    // Char is full width in test buffer, so
                    // ensure that real buffer is LEAD, TRAIL (ch)
                    VERIFY_ARE_EQUAL(row.DbcsAttrAt(x), DbcsAttribute::Leading, indexString);
                    VERIFY_ARE_EQUAL(ch, row.GlyphAt(x).front(), indexString);
                    ++x;

                    VERIFY_ARE_EQUAL(row.DbcsAttrAt(x), DbcsAttribute::Trailing, indexString);
                    VERIFY_ARE_EQUAL(ch, row.GlyphAt(x).front(), indexString);
                    ++x;
                }
                else
                {
                    VERIFY_ARE_EQUAL(row.DbcsAttrAt(x), DbcsAttribute::Single, indexString);
                    VERIFY_ARE_EQUAL(ch, row.GlyphAt(x).front(), indexString);
                    ++x;
                }

                j++;
            }

            y++;
        }
    }

    // Each source row owns a separate 256 KiB pixel allocation. Keep one
    // row and drop one; both source rows must be destroyed after copying.
    // Use the Debug CRT's outstanding allocations, not the working set:
    // the process heap can retain pages even after the vectors are freed.
    TEST_METHOD(ResizeTraditionalReleasesRowStorage)
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

#ifdef _DEBUG
        _CrtMemState before{}, populated{}, after{};
        _CrtMemCheckpoint(&before);
#endif
        bool copied = true;
        for (int i = 0; i < 4; ++i)
        {
            TextBuffer buffer{ til::size{ 512, 2 }, TextAttribute{}, 0, false, &renderer };
            for (int y = 0; y < 2; ++y)
            {
                auto image = std::make_unique<ImageSlice>(til::size{ 8, 16 });
                image->MutablePixels(0, 512)->rgbBlue = static_cast<BYTE>(42 + y);
                buffer.GetMutableRowByOffset(y).SetImageSlice(std::move(image));
            }
#ifdef _DEBUG
            if (i == 0)
            {
                _CrtMemCheckpoint(&populated);
            }
#endif
            buffer.ResizeTraditional({ 512, 1 });
            const auto image = buffer.GetRowByOffset(0).GetImageSlice();
            copied = copied && image && image->Pixels().size() == 65536 && image->Pixels().front().rgbBlue == 42;
        }
#ifdef _DEBUG
        _CrtMemCheckpoint(&after);
        const auto baseline = before.lSizes[_NORMAL_BLOCK];
        Log::Comment(NoThrowString().Format(L"Normal-block bytes: before=%zu populated=%zu after=%zu", baseline, populated.lSizes[_NORMAL_BLOCK], after.lSizes[_NORMAL_BLOCK]));
        constexpr size_t slice = 256 * 1024;
        VERIFY_IS_TRUE(populated.lSizes[_NORMAL_BLOCK] >= baseline + 2 * slice);
        VERIFY_IS_TRUE(after.lSizes[_NORMAL_BLOCK] < baseline + slice);
#endif
        VERIFY_IS_TRUE(copied);
    }

    TEST_METHOD(ManagedHyperlinkStorage)
    {
        TextBuffer buffer{ til::size{ 80, 25 }, TextAttribute{}, 0, false, &renderer };
        buffer.EnableHyperlinkLimits();
        // A legacy split registration must not bypass the managed charge.
        VERIFY_THROWS(buffer.GetHyperlinkId(L"link", L"key"), wil::ResultException);
        VERIFY_THROWS(buffer.AddHyperlinkToMap(L"link", 42), wil::ResultException);
        TextBuffer legacy{ til::size{ 80, 25 }, TextAttribute{}, 0, false, &renderer };
        legacy.AddHyperlinkToMap(L"link", 42);
        VERIFY_THROWS(legacy.EnableHyperlinkLimits(), wil::ResultException);
        VERIFY_THROWS(buffer.CopyHyperlinkMaps(legacy), wil::ResultException);
        constexpr std::wstring_view uri = L"https://example.invalid/one";
        constexpr std::wstring_view key = L"custom";
        const auto first = buffer.RegisterHyperlink(uri, key);
        VERIFY_IS_TRUE(first != 0);
        const auto keyUnits = buffer.GetCustomIdFromId(first).size();
        VERIFY_IS_TRUE(keyUnits > key.size());
        const auto remaining = 524288 - uri.size() - keyUnits;
        const auto second = buffer.RegisterHyperlink(std::wstring(remaining, L'v'), {});
        VERIFY_IS_TRUE(second != 0 && second != first);
        VERIFY_ARE_EQUAL(first, buffer.RegisterHyperlink(uri, key)); // Identical key is free even at capacity.
        VERIFY_ARE_EQUAL(0u, buffer.RegisterHyperlink(L"x", {}));
        VERIFY_ARE_EQUAL(0u, buffer.RegisterHyperlink(L"x", key));
        VERIFY_IS_TRUE(buffer.GetHyperlinkUriFromId(first) == uri);
        buffer.RemoveHyperlinkFromMap(first);
        buffer.RemoveHyperlinkFromMap(first); // No second refund.
        const auto replacement = buffer.RegisterHyperlink(uri, key);
        VERIFY_IS_TRUE(replacement != 0 && replacement != first);
        VERIFY_ARE_EQUAL(0u, buffer.RegisterHyperlink(L"x", {}));
        buffer.RemoveHyperlinkFromMap(second);
        VERIFY_IS_TRUE(buffer.RegisterHyperlink(std::wstring(remaining, L'v'), {}) != 0);
    }

    TEST_METHOD(ManagedHyperlinkEntryLimit)
    {
        TextBuffer buffer{ til::size{ 80, 25 }, TextAttribute{}, 0, false, &renderer };
        buffer.EnableHyperlinkLimits();
        const auto first = buffer.RegisterHyperlink(L"first", L"a");
        for (uint32_t i = 1; i < 4096; ++i)
        {
            THROW_HR_IF(E_UNEXPECTED, !buffer.RegisterHyperlink(L"x", {}));
        }
        VERIFY_ARE_EQUAL(0u, buffer.RegisterHyperlink(L"one too many", {}));
        VERIFY_ARE_EQUAL(first, buffer.RegisterHyperlink(L"first", L"a"));
        // Reuse a single slot through numeric wrap without aliasing the live ID.
        uint16_t available = 2;
        for (uint32_t i = 0; i < 65536; ++i)
        {
            buffer.RemoveHyperlinkFromMap(available);
            available = buffer.RegisterHyperlink(L"other", {});
            THROW_HR_IF(E_UNEXPECTED, !available || available == first);
        }
        VERIFY_IS_TRUE(buffer.GetHyperlinkUriFromId(first) == L"first");
        VERIFY_ARE_EQUAL(0u, buffer.RegisterHyperlink(L"still full", {}));
    }

    TEST_METHOD(ManagedImageSliceGrowth)
    {
        const auto account = std::make_shared<BufferBudget>();
        int64_t limit = 800;
        int64_t used = 0;
        int64_t peak = 0;
        account->adjustImages = [&](const int64_t delta) noexcept -> HRESULT {
            if (delta > limit - used)
            {
                return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            }
            used += delta;
            peak = std::max(peak, used);
            return S_OK;
        };
        {
            TextBuffer buffer{ til::size{ 10, 3 }, TextAttribute{}, 0, false, &renderer };
            auto& source = buffer.GetMutableRowByOffset(0);
            auto& target = buffer.GetMutableRowByOffset(1);
            auto image = source.SetImageSlice(std::make_unique<ImageSlice>(til::size{ 10, 20 }, account));
            image->MutablePixels(3, 4)->rgbRed = 42;
            VERIFY_ARE_EQUAL(800ll, used);
            // A failed copy cannot leave an empty slice attached to a row.
            VERIFY_THROWS(ImageSlice::CopyCells(source, 3, target, 1, 2), wil::ResultException);
            VERIFY_IS_NULL(target.GetImageSlice());
            VERIFY_ARE_EQUAL(800ll, used);
            limit = 3199;
            VERIFY_THROWS(image->MutablePixels(1, 2), wil::ResultException);
            VERIFY_ARE_EQUAL(3, image->ColumnOffset());
            VERIFY_ARE_EQUAL(10, image->PixelWidth());
            VERIFY_ARE_EQUAL(42, static_cast<int>(image->Pixels(3)->rgbRed));
            VERIFY_ARE_EQUAL(800ll, used);
            limit = 3200;
            image->MutablePixels(1, 2)->rgbBlue = 17;
            VERIFY_ARE_EQUAL(3200ll, peak);
            VERIFY_ARE_EQUAL(2400ll, used);
            VERIFY_ARE_EQUAL(42, static_cast<int>(image->Pixels(3)->rgbRed));
            ImageSlice::CopyCells(source, 3, target, 1, 2);
            VERIFY_ARE_EQUAL(3200ll, used);
            VERIFY_ARE_EQUAL(42, static_cast<int>(target.GetImageSlice()->Pixels(1)->rgbRed));
            ImageSlice::EraseCells(source, 1, 2);
            VERIFY_ARE_EQUAL(3200ll, used); // Erasing pixels is not freeing the array.
            ImageSlice::EraseCells(source, 1, 4);
            VERIFY_ARE_EQUAL(800ll, used);
        }
        VERIFY_ARE_EQUAL(0ll, used);
    }

    TEST_METHOD(ManagedRowStorage)
    {
        const auto account = std::make_shared<BufferBudget>();
        int64_t used = 0;
        int64_t peak = 0;
        int64_t limit = 240;
        account->adjustRows = [&](const int64_t delta) noexcept -> HRESULT {
            if (delta > limit - used)
            {
                return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            }
            used += delta;
            peak = std::max(peak, used);
            return S_OK;
        };
        constexpr int64_t run = sizeof(RowAttributes::rle_type);
        {
            TextBuffer buffer{ til::size{ 16, 2 }, TextAttribute{}, 0, false, &renderer, account };
            auto& source = buffer.GetMutableRowByOffset(0);
            source.ReplaceCharacters(0, 1, L"e" + std::wstring(32, L'\u0301'));
            source.ReplaceCharacters(0, 1, L"e" + std::wstring(33, L'\u0301'));
            VERIFY_ARE_EQUAL(240ll, peak);
            VERIFY_ARE_EQUAL(144ll, used);
            source.ClearCell(0);
            VERIFY_ARE_EQUAL(144ll, used); // The heap capacity is still live.
            auto color = TextAttribute{};
            color.SetIntense(true);
            source.ReplaceAttributes(2, 3, color);
            VERIFY_ARE_EQUAL(144 + 3 * run, used);
            const auto saved = source.Attributes();
            limit = used + 5 * run - 1;
            VERIFY_THROWS(source.ReplaceAttributes(6, 7, color), wil::ResultException);
            VERIFY_IS_TRUE(saved == source.Attributes());
            VERIFY_ARE_EQUAL(144 + 3 * run, used);
            ++limit;
            source.ReplaceAttributes(6, 7, color);
            VERIFY_ARE_EQUAL(144 + 5 * run, used);
            VERIFY_ARE_EQUAL(limit, peak);
            auto& scratch = buffer.GetScratchpadRow();
            limit = used + 5 * run;
            scratch.CopyFrom(source);
            VERIFY_ARE_EQUAL(limit, used);
            scratch.Reset(TextAttribute{});
            VERIFY_ARE_EQUAL(144 + 5 * run, used);
            source.Reset(TextAttribute{});
            VERIFY_ARE_EQUAL(0ll, used);
            source.ReplaceAttributes(1, 2, color);
            buffer.ResizeTraditional({ 12, 1 });
            VERIFY_ARE_EQUAL(3 * run, used);
            buffer.Reset();
            VERIFY_ARE_EQUAL(0ll, used);
            buffer.GetMutableRowByOffset(0).ReplaceAttributes(1, 2, color);
            VERIFY_ARE_EQUAL(3 * run, used);
        }
        VERIFY_ARE_EQUAL(0ll, used);
    }

    TEST_METHOD(TestReflowCases)
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"DataSource", L"Export:ReflowTestDataSource")
        END_TEST_METHOD_PROPERTIES()

        WEX::TestExecution::DisableVerifyExceptions disableVerifyExceptions{};
        WEX::TestExecution::SetVerifyOutput verifyOutputScope{ WEX::TestExecution::VerifyOutputSettings::LogOnlyFailures };

        unsigned int i{};
        TestData::TryGetValue(L"index", i); // index is produced by the ArrayIndexTaefAdapterSource above
        const auto& testCase{ testCases[i] };
        Log::Comment(NoThrowString().Format(L"[%zu.0] Test case \"%.*s\"", i, testCase.name.size(), testCase.name.data()));

        // Create initial text buffer from Buffer 0
        auto textBuffer{ _textBufferFromTestBuffer(testCase.buffers.front()) };
        for (size_t bufferIndex{ 1 }; bufferIndex < testCase.buffers.size(); ++bufferIndex)
        {
            const auto& testBuffer{ til::at(testCase.buffers, bufferIndex) };
            Log::Comment(NoThrowString().Format(L"[%zu.%zu] Resizing to %dx%d", i, bufferIndex, testBuffer.size.width, testBuffer.size.height));

            auto newBuffer{ _textBufferByReflowingTextBuffer(*textBuffer, testBuffer.size) };

            // All future operations are based on the new buffer
            std::swap(textBuffer, newBuffer);

            _compareTextBufferAgainstTestBuffer(*textBuffer, testBuffer);
        }
    }
};

DummyRenderer ReflowTests::renderer{};
