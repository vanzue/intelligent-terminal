// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ColdBindTrace.h"
#include "ColdBindFocus.h"
#include "../../TerminalApp/ContentManager.h"

namespace winrt::TerminalApp::implementation
{
    // B6/B7 exercise only the fixed console fixture. There is no text
    // parameter, desktop input injection or command routing through a tab.
    struct ColdBindInteraction
    {
        static constexpr unsigned submissions = 5; // character, arrow, down, up, wheel
        bool enabled{};
        unsigned receipts{};
        ColdBindFocus focus;

        unsigned batchSize() const noexcept { return submissions + (focus.enabled ? 1u : 0u); }
        unsigned expectedInputs() const noexcept { return receipts * batchSize() + focus.reports; }

        bool received(const ColdBindTrace& trace) const noexcept
        {
            return enabled && receipts == (trace.returning ? 2u : 1u);
        }

        void verify(const ColdBindTrace& trace, const std::wstring_view text) const
        {
            THROW_HR_IF(E_UNEXPECTED, trace.inputs != expectedInputs() || trace.focus != focus.gains());
            if (enabled)
            {
                THROW_HR_IF(E_FAIL, (text.find(L"ACK-A") != text.npos) != (receipts >= 1));
                THROW_HR_IF(E_FAIL, (text.find(L"ACK-B") != text.npos) != (receipts == 2));
            }
        }

        void exercise(ContentManager& owner, const ContentManager::IndependentBinding binding,
                      const Microsoft::Terminal::Control::TermControl& view, const ColdBindTrace& trace) const
        {
            using Buttons = Microsoft::Terminal::Control::MouseButtonState;
            using Point = Microsoft::Terminal::Core::Point;
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, !enabled || receipts != (trace.returning ? 1u : 0u) || trace.presented != S_OK || trace.panel != S_OK);
            const auto resolve = [&] {
                THROW_IF_FAILED(trace.validate(binding.generation));
                bool readOnly{};
                const auto content = owner.ResolveIndependentView(binding, readOnly);
                THROW_HR_IF(RO_E_CLOSED, !content || readOnly || !view.IsLoaded() || view.ContentId() != binding.contentId || view.Connection() != content.Core().Connection());
                return content;
            };

            if (focus.enabled)
            {
                THROW_HR_IF(E_FAIL, focus.reports % 4 != 3 || !focus.focused(view) || !focus.textOwner(view, true));
            }
            const auto before = trace.writes.load();
            const auto core = resolve().Core();
            const auto cell = core.FontSize();
            THROW_HR_IF(E_BOUNDS, cell.Width <= 0 || cell.Height <= 0);
            // Center of (4,2) on A or (5,3) on B, in physical client pixels.
            const Point point{ static_cast<int>((trace.returning ? 5.5f : 4.5f) * cell.Width),
                               static_cast<int>((trace.returning ? 3.5f : 2.5f) * cell.Height) };

            // Local scrollback and Shift+wheel must not become console input,
            // even though the application has enabled VT mouse reporting.
            const auto bottom = core.BufferHeight() - core.ViewHeight();
            THROW_HR_IF(E_BOUNDS, bottom < 1 || view.ScrollOffset() != bottom);
            view.ScrollViewport(bottom - 1);
            THROW_HR_IF(E_FAIL, view.ScrollOffset() != bottom - 1);
            view.ScrollViewport(bottom);
            THROW_HR_IF(E_FAIL, view.ScrollOffset() != bottom);
            THROW_HR_IF(E_FAIL, resolve().MouseWheel({ SHIFT_PRESSED }, { 0, WHEEL_DELTA }, point, {}));
            UINT lines{};
            if (SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0) && lines)
            {
                THROW_HR_IF(E_FAIL, view.ScrollOffset() >= bottom);
            }
            resolve().UpdateScrollbar(static_cast<float>(bottom));
            THROW_HR_IF(E_FAIL, view.ScrollOffset() != bottom || trace.writes != before || trace.inputs != expectedInputs());

            // Route keys through the mounted control and pointer events through
            // its interactivity, resolving the original binding at delivery.
            const uint16_t arrow = trace.returning ? VK_DOWN : VK_UP;
            const uint16_t scan = trace.returning ? 0x50 : 0x48;
            THROW_IF_FAILED(trace.validate(binding.generation));
            THROW_HR_IF(E_FAIL, !view.RawWriteChar(trace.returning ? L'b' : L'a', 0, {}));
            THROW_IF_FAILED(trace.validate(binding.generation));
            THROW_HR_IF(E_FAIL, !view.RawWriteKeyEvent(arrow, scan, { ENHANCED_KEY }, true));
            THROW_IF_FAILED(trace.validate(binding.generation));
            view.RawWriteKeyEvent(arrow, scan, { ENHANCED_KEY }, false);
            resolve().PointerPressed(1, Buttons::IsLeftButtonDown, WM_LBUTTONDOWN, 1, {}, point);
            resolve().PointerReleased(1, {}, WM_LBUTTONUP, {}, point);
            THROW_HR_IF(E_FAIL, !resolve().MouseWheel({}, { 0, trace.returning ? -WHEEL_DELTA : WHEEL_DELTA }, point, {}));
            if (focus.enabled)
            {
                THROW_HR_IF(E_FAIL, trace.textInput(view, ColdBindTrace::TextAction::FixedCommit) != S_OK);
            }
            THROW_HR_IF(E_FAIL, view.ScrollOffset() != bottom || trace.writes != before + batchSize() || trace.inputs != expectedInputs() + batchSize());
        }
    };
}
