// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../../TerminalCore/Screen/Replica.h"
#include "Interaction.h"

namespace ControlUnitTests::ScreenLab
{
    namespace Sync = Microsoft::Terminal::ScreenSync;

    // Test transport only. One anonymous mapping per viewer, one writer at
    // a time, ownership transferred by request/response events. Only the
    // dedicated TS5c shell presentation includes a return path for local input.
    enum class Request : uint32_t
    {
        Verify, // Return the client's reconstructed full image as an oracle.
        Park, // Wait for a second request signal before consuming this frame.
        Present, // Acknowledgement only, no readback in the benchmark.
        Repaint, // Recreate a local raster surface without receiving a frame.
        ReadPixels, // Test-only BGRA readback of the last verified Atlas frame.
        VerifyWire, // Exercise the maximum packet without allocating a maximum GPU target.
        Poll // TS5c: collect input even when the screen has not changed.
    };

    // R exits this viewer. The fixture owner, not the viewer, creates a
    // successor with a new generation while the application keeps running.
    inline constexpr uint32_t ReplaceViewer = 42;
    enum class Presentation : uint32_t
    {
        None,
        Manual,
        Smoke,
        Shell,
        ShellSmoke,
        StopSmoke,
        InputSmoke // The B7 console client, never PowerShell.
    };

    inline bool simulatedInput(const Presentation mode) noexcept
    {
        return mode == Presentation::ShellSmoke || mode == Presentation::StopSmoke || mode == Presentation::InputSmoke;
    }

    inline bool interactive(const Presentation mode) noexcept
    {
        return mode == Presentation::Shell || simulatedInput(mode);
    }

    // Diagnostics for the isolated Atlas executable, never part of the
    // screen stream. Submission and the applied model revision are distinct.
    struct AtlasReceipt
    {
        uint64_t revision;
        uint32_t enabled, frames, visible, occluded, recoveries;
        uint32_t width, height, cellWidth, cellHeight, projectedRows, dpi, software, readbacks, hasInk;
        int32_t submission, recoverySubmission, failure;
        uint64_t projectionNs, waitNs, renderNs;
    };

    // Never count a WARP readback as a visible frame. An explicitly hidden
    // test can inspect a complete back buffer even with no desktop scan-out.
    // Real input always requires the actual HWND submission to have succeeded.
    inline bool inputReady(const AtlasReceipt& receipt, const bool offscreen) noexcept
    {
        if (offscreen)
        {
            return receipt.software && receipt.hasInk && !receipt.visible && receipt.readbacks && receipt.readbacks == receipt.frames &&
                   (receipt.submission == S_OK || receipt.submission == DXGI_STATUS_OCCLUDED);
        }
        return receipt.frames && receipt.visible && receipt.submission == S_OK;
    }

    struct Slot
    {
        Sync::Stream stream;
        Presentation presentation;
        uint32_t viewerPid;
        Request request;
        uint32_t size;
        Sync::Result result;
        uint32_t ownerPid;
        uint64_t revision;
        uint64_t applyNs;
        uint8_t data[Sync::MaxBytes];
        AtlasReceipt atlas;
        Interaction::Grid initial;
        uint32_t applicationPid, offscreen, promptGlyphs;
        uint64_t accepted;
        Interaction::Batch input;
    };
    static_assert(std::is_trivially_copyable_v<Slot> && offsetof(Slot, data) == 64);
}
