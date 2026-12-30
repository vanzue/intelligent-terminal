// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Common to the local oracle and the standalone client. Both use the stock
// renderer and Atlas D3D11 backend; only their IRenderData implementations
// differ. No window or swap-chain handle is shared between the processes.
#include "Channel.h"
#include "../../../renderer/base/renderer.hpp"
#include "../../../renderer/atlas/FrameProbe.h"

namespace Microsoft::Console::Render
{
    struct ScreenReplicaDraw final : Atlas::FrameProbe
    {
        using Receipt = ControlUnitTests::ScreenLab::AtlasReceipt;
        Receipt receipt{};
        std::vector<uint32_t> pixels;

        static til::size Configure(AtlasEngine& atlas, const HWND window, FontInfo& font, const int dpi = 96)
        {
            // Use the same adapter class and font for deterministic readbacks.
            // An interactive HWND uses the system adapter, not forced WARP.
            atlas.SetSoftwareRendering(!window);
            atlas.SetGraphicsAPI(Atlas::GraphicsAPI::Direct3D11);
            atlas.SetAntialiasingMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            THROW_IF_FAILED(atlas.SetHwnd(window));
            return Measure(atlas, font, dpi);
        }

        static til::size Measure(AtlasEngine& atlas, FontInfo& font, const int dpi)
        {
            THROW_IF_FAILED(atlas.UpdateDpi(dpi));
            const FontInfoDesired desired{ L"Consolas", 0, FW_NORMAL, 12.0f, CP_UTF8 };
            THROW_IF_FAILED(atlas.UpdateFont(desired, font));
            til::size cell{};
            THROW_IF_FAILED(atlas.GetFontSize(&cell));
            THROW_HR_IF(E_UNEXPECTED, cell.width <= 0 || cell.height <= 0);
            return cell;
        }

        [[nodiscard]] HRESULT Paint(Renderer& renderer, AtlasEngine& atlas, const bool readback, const bool removeDevice = false) noexcept
        {
            // Never race the threaded renderer or borrow another engine's frame.
            RETURN_HR_IF(E_ILLEGAL_METHOD_CALL, current || renderer._thread || renderer._engines.size() != 1 || renderer._engines[0] != &atlas);
            engine = &atlas;
            current = this;
            const auto release = wil::scope_exit([&]() noexcept {
                current = nullptr;
                engine = nullptr;
            });
            _readback = readback;
            _removeDevice = removeDevice;
            submission = E_PENDING;
            renderer.AllowCursorVisibility(InhibitionSource::Host, true);
            renderer.AllowCursorBlinking(InhibitionSource::User, false);
            RETURN_IF_FAILED(renderer._PaintFrame());
            // AtlasEngine::Present returns S_OK even on occlusion. Preserve
            // the actual DXGI return value from this exact presentation.
            receipt.submission = submission;
            RETURN_HR_IF(E_UNEXPECTED, submission == E_PENDING);
            RETURN_IF_FAILED(submission);
            ++receipt.frames;
            return S_OK;
        }

        HRESULT Inspect(const Atlas::RenderingPayload& frame) noexcept override
        try
        {
            if (_removeDevice)
            {
                _previousDevice = frame.device;
                return DXGI_ERROR_DEVICE_REMOVED; // Only this probe, never a system device reset.
            }
            // Retain the old device only across this test transition, so a
            // reused address cannot masquerade as recovery on a new device.
            if (_previousDevice)
            {
                RETURN_HR_IF(E_UNEXPECTED, _previousDevice.get() == frame.device.get());
                _previousDevice.reset();
                ++receipt.recoveries;
            }
            const auto cell = frame.s->font->cellSize;
            const auto size = frame.s->targetSize;
            RETURN_HR_IF(E_BOUNDS, frame.s->viewportCellCount.x * cell.x != size.x || frame.s->viewportCellCount.y * cell.y != size.y);
            receipt.width = size.x;
            receipt.height = size.y;
            receipt.cellWidth = cell.x;
            receipt.cellHeight = cell.y;
            receipt.dpi = frame.s->font->dpi;
            receipt.software = (frame.dxgi.adapterFlags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            receipt.hasInk = 0;
            if (!_readback)
            {
                pixels.clear();
                return S_OK;
            }
            // Offscreen comparisons require WARP. The fixed PSReadLine
            // smoke case also checks its own HWND back buffer before Present1.
            RETURN_HR_IF(E_UNEXPECTED, !frame.s->target->hwnd && !receipt.software);
            const auto count = static_cast<size_t>(size.x) * size.y;
            RETURN_HR_IF(E_BOUNDS, !count || count > ::Microsoft::Terminal::ScreenSync::MaxBytes / sizeof(uint32_t));
            wil::com_ptr<ID3D11Texture2D> buffer;
            RETURN_IF_FAILED(frame.swapChain.swapChain->GetBuffer(0, IID_PPV_ARGS(buffer.addressof())));
            D3D11_TEXTURE2D_DESC desc{};
            buffer->GetDesc(&desc);
            RETURN_HR_IF(E_UNEXPECTED, desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.Width != size.x || desc.Height != size.y);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.BindFlags = desc.MiscFlags = 0;
            wil::com_ptr<ID3D11Texture2D> staging;
            RETURN_IF_FAILED(frame.device->CreateTexture2D(&desc, nullptr, staging.addressof()));
            frame.deviceContext->CopyResource(staging.get(), buffer.get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            RETURN_IF_FAILED(frame.deviceContext->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
            auto unmap = wil::scope_exit([&]() noexcept { frame.deviceContext->Unmap(staging.get(), 0); });
            pixels.resize(count);
            for (size_t y = 0; y < size.y; ++y)
            {
                std::memcpy(pixels.data() + y * size.x, static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch, size.x * sizeof(uint32_t));
            }
            ++receipt.readbacks;
            receipt.hasInk = std::ranges::any_of(pixels, [&](auto pixel) { return pixel != pixels.front(); });
            return S_OK;
        }
        CATCH_RETURN()

    private:
        bool _readback{}, _removeDevice{};
        wil::com_ptr<ID3D11Device2> _previousDevice;
    };
}
