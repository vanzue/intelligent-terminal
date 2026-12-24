// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "ColdBindTrace.h"

// Called on the render thread after Render, before the *first* Present1.
// A correct buffer read, a swap-chain handle or a later redraw is not proof
// of what Atlas submitted. Inspect both the shaped row and its raster.
inline HRESULT checkColdFrame(const Microsoft::Console::Render::Atlas::RenderingPayload& frame, ColdBindTrace& trace) noexcept
try
{
    const auto& settings = *frame.s;
    RETURN_HR_IF(E_BOUNDS, settings.viewportCellCount.x != 120 || settings.viewportCellCount.y != 40);
    const auto cell = settings.font->cellSize;
    trace.width = settings.targetSize.x;
    trace.height = settings.targetSize.y;
    trace.cursorX = frame.cursorRect.left;
    trace.cursorY = frame.cursorRect.top;
    RETURN_HR_IF(E_BOUNDS, !cell.x || !cell.y || trace.width != 120u * cell.x || trace.height != 40u * cell.y);
    const auto& row = *frame.rows[2];
    constexpr UINT32 expected[]{ 'A', 'B', 'x', 'y', 'E' };
    for (const auto& run : row.mappings)
    {
        if (run.fontFace && run.glyphsFrom <= 4 && run.glyphsTo >= 9 && row.glyphIndices.size() >= 9)
        {
            UINT16 glyphs[5]{};
            RETURN_IF_FAILED(run.fontFace->GetGlyphIndices(expected, 5, glyphs));
            for (size_t i = 0; i < 5; ++i)
            {
                if (glyphs[i] && row.glyphIndices[4 + i] == glyphs[i])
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
    const D3D11_BOX box{ 3u * cell.x, 2u * cell.y, 0, 10u * cell.x, 3u * cell.y, 1 };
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
