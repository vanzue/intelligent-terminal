// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../../TerminalCore/Screen/Replica.h"

namespace ControlUnitTests::ScreenLab
{
    namespace Sync = Microsoft::Terminal::ScreenSync;

    // Test transport only. One anonymous mapping per viewer, one writer at
    // a time, ownership transferred by request/response events. No named
    // endpoint and no commands from the viewer to a terminal.
    enum class Request : uint32_t
    {
        Verify, // Return the client's reconstructed full image as an oracle.
        Park, // Wait for a second request signal before consuming this frame.
        Present, // Acknowledgement only, no readback in the benchmark.
        Repaint, // Recreate a local raster surface without receiving a frame.
        ReadPixels, // Test-only BGRA readback of the last verified Atlas frame.
        VerifyWire // Exercise the maximum packet without allocating a maximum GPU target.
    };

    // R exits this viewer. The fixture owner, not the viewer, creates a
    // successor with a new generation while the application keeps running.
    inline constexpr uint32_t ReplaceViewer = 42;
    enum class Presentation : uint32_t
    {
        None,
        Manual,
        Smoke
    };

    // Diagnostics for the isolated Atlas executable, never part of the
    // screen stream. Submission and the applied model revision are distinct.
    struct AtlasReceipt
    {
        uint64_t revision;
        uint32_t enabled, frames, visible, occluded, recoveries;
        uint32_t width, height, cellWidth, cellHeight, projectedRows;
        int32_t submission, recoverySubmission, failure;
        uint64_t projectionNs, waitNs, renderNs;
    };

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
    };
    static_assert(std::is_trivially_copyable_v<Slot> && offsetof(Slot, data) == 64);
}
