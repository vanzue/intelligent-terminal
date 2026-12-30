// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#ifdef _DEBUG
#include "AtlasEngine.h"

namespace Microsoft::Console::Render::Atlas
{
    // Synchronous Debug tests can inspect their own back buffer between
    // Render and Present1. No callback on any other engine or paint thread.
    // The observer must finish copying before returning; the frame is borrowed.
    struct FrameProbe
    {
        static inline thread_local FrameProbe* current{};
        const AtlasEngine* engine{};
        HRESULT submission{ E_PENDING };

        static FrameProbe* For(const AtlasEngine* target) noexcept
        {
            return current && current->engine == target ? current : nullptr;
        }
        virtual HRESULT Inspect(const RenderingPayload& frame) noexcept = 0;

    protected:
        ~FrameProbe() = default;
    };
}
#endif
