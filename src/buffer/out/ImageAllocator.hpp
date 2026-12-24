// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "BufferBudget.hpp"
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>
#include <wil/resource.h>

// Charge the vector's actual allocation, not its logical size. In particular,
// growth and row copies need credit for both allocations until the old one is
// freed. Rebound STL allocations (e.g. debug iterator proxies) are not pixels.
template<typename T, typename Pixel = T>
struct ImageAllocator
{
    using value_type = T;
    std::shared_ptr<BufferBudget> budget;

    explicit ImageAllocator(std::shared_ptr<BufferBudget> account = {}) noexcept :
        budget{ std::move(account) } {}

    template<typename U>
    ImageAllocator(const ImageAllocator<U, Pixel>& other) noexcept :
        budget{ other.budget }
    {
    }

    bool operator==(const ImageAllocator&) const noexcept = default;

    [[nodiscard]] T* allocate(const size_t count)
    {
        if constexpr (std::is_same_v<T, Pixel>)
        {
            if (budget)
            {
                // Dispatch guards can swallow exceptions. Record the failure
                // before unwinding; an explicit resize is not parser input.
                auto failure = wil::scope_exit([&]() noexcept { budget->Reject(BufferBudget::Storage::Image); });
                THROW_HR_IF(E_INVALIDARG, count > INT64_MAX / sizeof(T));
                const auto bytes = static_cast<int64_t>(count * sizeof(T));
                THROW_IF_FAILED(budget->adjustImages(bytes));
                auto rollback = wil::scope_exit([&]() noexcept { LOG_IF_FAILED(budget->adjustImages(-bytes)); });
                auto ptr = std::allocator<T>{}.allocate(count);
                rollback.release();
                failure.release();
                return ptr;
            }
        }
        return std::allocator<T>{}.allocate(count);
    }

    void deallocate(T* ptr, const size_t count) noexcept
    {
        std::allocator<T>{}.deallocate(ptr, count);
        if constexpr (std::is_same_v<T, Pixel>)
        {
            if (budget)
            {
                LOG_IF_FAILED(budget->adjustImages(-static_cast<int64_t>(count * sizeof(T))));
            }
        }
    }
};

template<typename Pixel>
using ImagePixels = std::vector<Pixel, ImageAllocator<Pixel>>;
