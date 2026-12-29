// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace winrt::Microsoft::Terminal::Control
{
    // Private, owner-serialized qualification path. S_OK means the grid was
    // resized and the ConPTY signal submitted, not acknowledged by the client.
    struct __declspec(uuid("5512ab67-cfe4-4669-9172-857824034c5b")) IHeadlessResize : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE ResizeGrid(uint32_t columns, uint32_t rows) noexcept = 0;
    };

    // A single-use measurement, not permission to resize another presentation.
    // Only this value travels through the owner to the resize worker.
    struct GridFit
    {
        uint32_t columns{};
        uint32_t rows{};
        winrt::guid ticket{};
        bool operator==(const GridFit&) const = default;
    };

    struct __declspec(uuid("34c81bf1-5db7-46af-8c6c-7f06d01615fa")) IMeasuredResize : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE ResizeMeasuredGrid(const GridFit& fit) noexcept = 0;
    };

    // Dispatcher-only. The SwapChainPanel, not the surrounding tab, determines
    // usable pixels. S_FALSE requests an owner resize; remeasure after it ends.
    struct PanelMeasurement
    {
        GridFit grid;
        uint32_t width{}, height{};
        uint32_t cellWidth{}, cellHeight{};
    };
}
