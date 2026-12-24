// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#ifndef WT_TEST_COLD_BIND
#error Only the instrumented Debug modules can exchange probe data.
#endif

#include <atomic>

// One client, no external transport. The probe DLL owns this block for the
// process lifetime. Publish the readback once, after Present1 returns.
struct ColdBindTrace
{
    std::atomic<const void*> core{};
    std::atomic<const void*> atlas{};
    std::atomic<unsigned> starts{}, grids{}, resizes{}, writes{}, inputs{}, focus{}, controls{}, panels{}, tabs{};
    std::atomic<unsigned> attempts{};
    // UI-thread only. The owner must revalidate the destination after a
    // layout yield and again when the renderer posts the swap-chain handle.
    HRESULT (*validate)() noexcept {};
    std::atomic<HRESULT> layout{ E_PENDING }, panel{ E_PENDING }, presented{ E_PENDING };
    HRESULT readback{ E_PENDING };
    unsigned width{}, height{}, ink{}, glyphs{};
    int cursorX{}, cursorY{};
};

inline ColdBindTrace& coldTrace() noexcept
{
    static const auto trace = reinterpret_cast<ColdBindTrace*>(GetProcAddress(GetModuleHandleW(L"TerminalApp.dll"), "ColdBindObservations"));
    FAIL_FAST_IF_NULL(trace);
    return *trace;
}
