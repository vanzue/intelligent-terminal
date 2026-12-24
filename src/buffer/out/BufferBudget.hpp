// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <cstdint>
#include <functional>

// One managed grid shares these accounts across main, alternate, scratch and
// DEC page storage. Callbacks own the reservation, not the terminal or a row.
struct BufferBudget
{
    enum class Storage
    {
        Image,
        Row
    };

    std::function<HRESULT(int64_t)> adjustImages;
    std::function<HRESULT(int64_t)> adjustRows;
    std::function<void(Storage)> rejectOutput; // Only installed during parsing.

    void Reject(const Storage storage) const noexcept
    {
        if (rejectOutput)
        {
            rejectOutput(storage);
        }
    }
};
