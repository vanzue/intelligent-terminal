// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace Microsoft::Terminal
{
    // Private in-process lifetime pin. The owner supplies the same opaque
    // reservation to the grid and connection before either can start work.
    struct __declspec(uuid("1c31ddf5-6767-44c1-9f68-2e29dffec604")) IHeadlessLifetime : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE RetainReservation(::IUnknown* reservation) noexcept = 0;
    };
}
