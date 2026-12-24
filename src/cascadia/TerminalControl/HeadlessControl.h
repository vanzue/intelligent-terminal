// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../TerminalConnection/ConptyDrain.h"

namespace winrt::Microsoft::Terminal::Control
{
    struct FinalScreenInfo
    {
        guid sessionId{};
        uint64_t revision{};
        uint32_t columns{};
        uint32_t rows{};
        int32_t cursorX{};
        int32_t cursorY{};
        BOOL cursorVisible{};
        BOOL primary{};
        TerminalConnection::DrainStatus drain{};
    };

    // A logical text grid, not render instructions or a reference to TextBuffer.
    // Offsets are UTF-16 boundaries. An empty cell slice denotes a continuation.
    struct __declspec(uuid("0ac915aa-df58-448b-8c2b-a7e180a05ab4")) IFinalScreen : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetInfo(FinalScreenInfo* info) noexcept = 0;
        virtual HRESULT STDMETHODCALLTYPE ReadRow(uint32_t row, uint32_t capacity, uint32_t* offsets, uint32_t* readable, BOOL* wrapped, HSTRING* text) noexcept = 0;
    };

    // Private in-process contract between the content owner and TerminalControl.
    // No implementation pointers, UI measurements or process creation cross it.
    // Managed output limits cover DEC pages and decoded image allocations.
    // Older controls must not admit work under a weaker resource contract.
    struct __declspec(uuid("d0ce9bc2-7dfc-4efa-bd9a-8a9c006431c7")) IHeadlessControl : ::IUnknown
    {
        static constexpr size_t MaxSequenceUnits = 64 * 1024;
        virtual HRESULT STDMETHODCALLTYPE InitializeGrid(uint32_t columns, uint32_t rows, uint32_t reservedHistory) noexcept = 0;
        virtual TerminalConnection::DrainStatus STDMETHODCALLTYPE HeadlessDrainStatus() const noexcept = 0;
        virtual uint64_t STDMETHODCALLTYPE FinalizedAtMs() const noexcept = 0; // Monotonic uptime; zero while live.
        virtual HRESULT STDMETHODCALLTYPE GetFinalScreen(IFinalScreen** screen) noexcept = 0;
    };
}
