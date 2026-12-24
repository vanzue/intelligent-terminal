// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <deque>
#include <winrt/Windows.System.Threading.h>

namespace winrt::Microsoft::Terminal::Control::implementation
{
    // One optional notification stream per connection. The parser reserves a
    // batch in parse order, but only releases it after submitting its replies.
    // A reentrant output callback can finish first without overtaking it.
    class HeadlessVtQueue final : public std::enable_shared_from_this<HeadlessVtQueue>
    {
    public:
        explicit HeadlessVtQueue(winrt::com_ptr<::IUnknown> reservation = {}) :
            _reservation{ std::move(reservation) } {}

        struct Batch
        {
            std::vector<hstring> sequences;
            size_t bytes{};
            bool ready{};
        };

        void Append(std::shared_ptr<Batch>& batch, std::wstring_view text) noexcept
        try
        {
            const auto guard = _lock.lock_exclusive();
            if (_gap)
            {
                return;
            }
            if (_count >= 256 || text.size() > (1024 * 1024 - _bytes) / sizeof(wchar_t))
            {
                // Never silently skip a sequence and then resume the stream.
                _gap = true;
                _batches.clear();
                return;
            }
            if (!batch)
            {
                batch = std::make_shared<Batch>();
                _batches.push_back(batch);
            }
            batch->sequences.emplace_back(text);
            batch->bytes += text.size() * sizeof(wchar_t);
            _bytes += text.size() * sizeof(wchar_t);
            ++_count;
        }
        catch (...)
        {
            Disconnect();
        }

        void Submit(const std::shared_ptr<Batch>& batch, auto deliver) noexcept
        try
        {
            if (_commit(batch))
            {
                // Do not move a blocked observer onto the owner's dispatcher.
                Windows::System::Threading::ThreadPool::RunAsync([weak = weak_from_this(), deliver = std::move(deliver)](auto&&) {
                    if (const auto queue = weak.lock())
                    {
                        queue->_drain(deliver);
                    }
                });
            }
        }
        catch (...)
        {
            Disconnect();
        }

        void Disconnect() noexcept
        {
            const auto guard = _lock.lock_exclusive();
            _gap = true;
            _batches.clear();
        }

        bool HasGap() const noexcept { return _gap.load(); }

    private:
        // Return true only for the producer responsible for scheduling a drain.
        bool _commit(const std::shared_ptr<Batch>& batch) noexcept
        {
            const auto guard = _lock.lock_exclusive();
            if (_gap || !batch)
            {
                return false;
            }
            batch->ready = true;
            if (_scheduled || !_batches.front()->ready)
            {
                return false;
            }
            _scheduled = true;
            return true;
        }

        void _drain(auto&& deliver) noexcept
        try
        {
            for (;;)
            {
                std::shared_ptr<Batch> batch;
                {
                    const auto guard = _lock.lock_exclusive();
                    if (_batches.empty() || !_batches.front()->ready)
                    {
                        _scheduled = false;
                        return;
                    }
                    batch = std::move(_batches.front());
                    _batches.pop_front();
                }
                // Keep the charge until the observer returns, but never hold
                // the queue lock across a callback (including reentrant close).
                for (const auto& text : batch->sequences)
                {
                    if (_gap || !deliver(text))
                    {
                        Disconnect();
                        return;
                    }
                }
                const auto guard = _lock.lock_exclusive();
                _count -= batch->sequences.size();
                _bytes -= batch->bytes;
            }
        }
        catch (...)
        {
            Disconnect();
        }

        // An executing observer can outlive disconnect and the grid itself.
        winrt::com_ptr<::IUnknown> _reservation;
        wil::srwlock _lock;
        std::deque<std::shared_ptr<Batch>> _batches;
        size_t _count{};
        size_t _bytes{};
        bool _scheduled{};
        std::atomic<bool> _gap{};
    };
}
