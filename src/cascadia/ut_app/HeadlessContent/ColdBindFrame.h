// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ColdBindTrace.h"

// Called on the render thread after Render, before the *first* Present1.
// A correct buffer read, a swap-chain handle or a later redraw is not proof
// of what Atlas submitted. Inspect both the shaped row and its raster.
inline HRESULT checkColdRow(const Microsoft::Console::Render::Atlas::RenderingPayload& frame, ColdBindTrace& trace, const UINT xCell, const UINT yCell, const UINT32 (&marker)[5]) noexcept
try
{
    const auto& settings = *frame.s;
    const UINT columns = trace.reflowed ? 80 : 120;
    const UINT rows = trace.reflowed ? 25 : 40;
    RETURN_HR_IF(E_BOUNDS, settings.viewportCellCount.x != columns || settings.viewportCellCount.y != rows);
    const auto cell = settings.font->cellSize;
    trace.width = settings.targetSize.x;
    trace.height = settings.targetSize.y;
    trace.cursorX = frame.cursorRect.left;
    trace.cursorY = frame.cursorRect.top;
    RETURN_HR_IF(E_BOUNDS, !cell.x || !cell.y || trace.width != columns * cell.x || trace.height != rows * cell.y);
    const auto& row = *frame.rows[yCell];
    trace.glyphs = trace.ink = 0;
    for (const auto& run : row.mappings)
    {
        if (run.fontFace && run.glyphsFrom <= xCell && run.glyphsTo >= xCell + 5 && row.glyphIndices.size() >= xCell + 5)
        {
            UINT16 glyphs[5]{};
            RETURN_IF_FAILED(run.fontFace->GetGlyphIndices(marker, 5, glyphs));
            for (size_t i = 0; i < 5; ++i)
            {
                if (glyphs[i] && row.glyphIndices[xCell + i] == glyphs[i])
                {
                    trace.glyphs |= 1u << i;
                }
            }
        }
    }

    wil::com_ptr<ID3D11Texture2D> buffer;
    RETURN_IF_FAILED(frame.swapChain.swapChain->GetBuffer(0, IID_PPV_ARGS(buffer.addressof())));
    D3D11_TEXTURE2D_DESC desc{};
    buffer->GetDesc(&desc);
    RETURN_HR_IF(E_UNEXPECTED, desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.Width != trace.width || desc.Height != trace.height);
    // Copy only the seven cells around the marker. No desktop capture.
    const D3D11_BOX box{ (xCell - 1) * cell.x, yCell * cell.y, 0, (xCell + 6) * cell.x, (yCell + 1) * cell.y, 1 };
    desc.Width = box.right - box.left;
    desc.Height = box.bottom - box.top;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    wil::com_ptr<ID3D11Texture2D> copy;
    RETURN_IF_FAILED(frame.device->CreateTexture2D(&desc, nullptr, copy.addressof()));
    frame.deviceContext->CopySubresourceRegion(copy.get(), 0, 0, 0, 0, buffer.get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE pixels{};
    RETURN_IF_FAILED(frame.deviceContext->Map(copy.get(), 0, D3D11_MAP_READ, 0, &pixels));
    const auto unmap = wil::scope_exit([&]() noexcept { frame.deviceContext->Unmap(copy.get(), 0); });
    for (UINT y = 0; y < desc.Height; ++y)
    {
        const auto line = reinterpret_cast<const UINT*>(static_cast<const BYTE*>(pixels.pData) + y * pixels.RowPitch);
        for (UINT x = 0; x < desc.Width; ++x)
        {
            if ((line[x] ^ line[0]) & 0xffffff)
            {
                trace.ink |= 1u << (x / cell.x);
            }
        }
    }
    return trace.ink == 0x3e && trace.glyphs == 0x1f ? S_OK : E_FAIL;
}
CATCH_RETURN()

inline HRESULT checkColdFrame(const Microsoft::Console::Render::Atlas::RenderingPayload& frame, ColdBindTrace& trace) noexcept
{
    if (trace.manual)
    {
        return S_FALSE; // The manual pad has no fixed marker and no GPU readback.
    }
    constexpr UINT32 initial[]{ 'A', 'B', 'x', 'y', 'E' };
    constexpr UINT32 detached[]{ 'N', 'E', 'W', '4', '2' };
    constexpr UINT32 wrapped[]{ 'W', 'R', 'A', 'P', '5' };
    RETURN_IF_FAILED(checkColdRow(frame, trace, 4, 2, initial));
    if (trace.returning)
    {
        RETURN_IF_FAILED(checkColdRow(frame, trace, 5, 3, detached));
    }
    // The tail was at (85,5) in the original 120-column grid.
    return trace.reflowed ? checkColdRow(frame, trace, 5, 6, wrapped) : S_OK;
}
