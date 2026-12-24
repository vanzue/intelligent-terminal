// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>
#include <wil/resource.h>

// One managed terminal shares this account across the decoder and all its
// buffers. The owner callback retains the reservation, never a row or parser.
struct ImageBudget
{
    std::function<HRESULT(int64_t)> adjust;
    std::function<void()> rejectOutput; // Installed only while parsing under the terminal lock.
};

// Charge the vector's actual allocation, not its logical size. In particular,
// growth and row copies need credit for both allocations until the old one is
// freed. Rebound STL allocations (e.g. debug iterator proxies) are not pixels.
template<typename T, typename Pixel = T>
struct ImageAllocator
{
    using value_type = T;
    std::shared_ptr<ImageBudget> budget;

    explicit ImageAllocator(std::shared_ptr<ImageBudget> account = {}) noexcept :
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
                auto failure = wil::scope_exit([&]() noexcept {
                    if (budget->rejectOutput)
                    {
                        budget->rejectOutput();
                    }
                });
                THROW_HR_IF(E_INVALIDARG, count > INT64_MAX / sizeof(T));
                const auto bytes = static_cast<int64_t>(count * sizeof(T));
                THROW_IF_FAILED(budget->adjust(bytes));
                auto rollback = wil::scope_exit([&]() noexcept { LOG_IF_FAILED(budget->adjust(-bytes)); });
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
                LOG_IF_FAILED(budget->adjust(-static_cast<int64_t>(count * sizeof(T))));
            }
        }
    }
};

template<typename Pixel>
using ImagePixels = std::vector<Pixel, ImageAllocator<Pixel>>;
