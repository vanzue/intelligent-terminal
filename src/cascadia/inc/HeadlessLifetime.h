// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace Microsoft::Terminal
{
    // The reservation itself implements this optional private capability.
    // Called with the grid locked: update only the capacity ledger, never the
    // registry, connection, UI or an observer. A denied exchange changes nothing.
    struct __declspec(uuid("518ce320-9b04-4658-91c8-b91f4132cb39")) IHeadlessBudget : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE SetCellCharge(uint64_t cells) noexcept = 0;
    };

    // Private in-process lifetime pin. The owner supplies the same opaque
    // reservation to the grid and connection before either can start work.
    struct __declspec(uuid("1c31ddf5-6767-44c1-9f68-2e29dffec604")) IHeadlessLifetime : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE RetainReservation(::IUnknown* reservation) noexcept = 0;
    };
}
