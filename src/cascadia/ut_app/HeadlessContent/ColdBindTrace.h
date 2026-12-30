// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#if !defined(WT_TEST_COLD_BIND) && !(defined(_DEBUG) && defined(UNIT_TESTING))
#error Only the instrumented Debug modules and their test host can exchange probe data.
#endif

#include <atomic>
#include <wil/resource.h>

namespace winrt::Microsoft::Terminal::Control
{
    struct TermControl;
    struct ControlCore;
    struct PanelMeasurement;
}

// One observation block per retained shell. The launch reservation pins it
// across the reader, control and renderer. Single-client frame probes keep
// using the original process block. No current-view lookup on worker threads.
struct ColdBindTrace
{
    std::atomic<const void*> core{};
    std::atomic<const void*> atlas{};
    std::atomic<unsigned> starts{}, grids{}, resizes{}, writes{}, inputs{}, focus{}, controls{}, panels{}, tabs{};
    std::atomic<unsigned> attempts{}, engines{}, retired{};
    // One optional, bounded stop after signal submission, with no grid lock.
    // The UI dispatcher observes the worker but never waits for it.
    DWORD ownerThread{};
    wil::unique_event resumeResize;
    std::atomic<bool> resizePaused{};
    // UI-thread only. The owner must revalidate the destination after a
    // layout yield and again when the renderer posts the swap-chain handle.
    uint64_t lastCookie{}; // Allocated only on the root block, on the owner dispatcher.
    uint64_t binding{}; // Per-presentation cookie, not a session identifier.
    uint64_t presentingContent{}; // B8/B9 can show a grid other than the newest.
    HRESULT (*validate)(uint64_t) noexcept {};
    enum class TextAction
    {
        Inactive,
        Active,
        FixedCommit,
        PrepareDetach
    };
    HRESULT (*textInput)(const winrt::Microsoft::Terminal::Control::TermControl&, TextAction) noexcept {};
    bool manual{}; // Never read back a user's text or pixels in the hands-on fixture.
    bool measurePanel{};
    HRESULT (*fitPanel)(const winrt::Microsoft::Terminal::Control::TermControl&, winrt::Microsoft::Terminal::Control::PanelMeasurement&) noexcept {};
    // Publish one coherent geometry after a successful post-panel Present1.
    std::atomic<uint64_t> visibleGeometry{};
    static constexpr uint64_t Geometry(uint64_t width, uint64_t height, uint64_t columns, uint64_t rows) noexcept
    {
        return (width << 48) | (height << 32) | (columns << 16) | rows;
    }
    HRESULT (*redraw)(const winrt::Microsoft::Terminal::Control::ControlCore&, uint64_t) noexcept {};
    std::atomic<HRESULT> afterPanel{ E_PENDING }; // Separate from the first-frame oracle.
    bool returning{};
    bool reflowed{}; // Set after the client's size and CPR acknowledgement, before Atlas starts.
    std::atomic<HRESULT> layout{ E_PENDING }, panel{ E_PENDING }, presented{ E_PENDING };
    HRESULT readback{ E_PENDING };
    unsigned width{}, height{}, ink{}, glyphs{};
    int cursorX{}, cursorY{};

    // Only after the previous renderer has joined. Detach, not the test
    // driver, must clear the engine pointer and balance lifetime counters.
    void beginRebind(const bool previouslyPresented = true) noexcept
    {
        panels = attempts = 0;
        visibleGeometry = 0;
        layout = panel = presented = afterPanel = E_PENDING;
        readback = E_PENDING;
        returning = previouslyPresented;
    }
};

// In-process test modules only. The pointer is borrowed for the lifetime of
// the same reservation that the connection and control already retain.
struct __declspec(uuid("a9ad176d-4a92-47f0-9f17-6d377dbd15bc")) IColdBindObservation : ::IUnknown
{
    virtual ColdBindTrace* STDMETHODCALLTYPE Observation() noexcept = 0;
};

inline ColdBindTrace& coldTrace() noexcept
{
    static const auto trace = reinterpret_cast<ColdBindTrace*>(GetProcAddress(GetModuleHandleW(L"TerminalApp.dll"), "ColdBindObservations"));
    FAIL_FAST_IF_NULL(trace);
    return *trace;
}
