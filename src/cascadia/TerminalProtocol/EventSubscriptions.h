// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../inc/BoundedDispatchQueue.h"
#include "../inc/PendingAgentEvents.h"
#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace Microsoft::Terminal::Protocol
{
    // Fan out to queues, never to transport objects. Publishers do not enter
    // the COM adapter or call a sink. One lock orders membership changes,
    // pending-event replay and live publication across all producers.
    class EventSubscriptions final
    {
    public:
        using Queue = BoundedDispatchQueue<std::string>;
        using Listener = std::shared_ptr<Queue>;
        static constexpr size_t MaxQueuedEvents = 4096;

        static Listener CreateListener()
        {
            return std::make_shared<Queue>(MaxQueuedEvents);
        }

        void Subscribe(const Listener& listener, const bool master)
        {
            std::lock_guard guard{ _mutex };
            if (std::ranges::find(_listeners, listener) == _listeners.end())
            {
                _listeners.emplace_back(listener);
            }
            listener->set_active(true);
            if (master)
            {
                _master = listener;
                _pending.Drain(PendingAgentEvents::Clock::now(), [&](const auto& event) { listener->try_push(event); });
            }
        }

        // A later subscription after teardown gets a fresh queue. A blocked
        // worker can finish its in-flight call but cannot consume new work.
        void Unsubscribe(const Listener& listener) noexcept
        {
            std::lock_guard guard{ _mutex };
            if (_master == listener)
            {
                _master.reset();
            }
            std::erase(_listeners, listener);
            listener->set_active(false);
            listener->stop();
        }

        void Publish(const std::string& json)
        {
            std::lock_guard guard{ _mutex };
            if (!_master)
            {
                _pending.Push(json, PendingAgentEvents::Clock::now());
            }
            for (const auto& listener : _listeners)
            {
                listener->try_push(json);
            }
        }

    private:
        std::mutex _mutex;
        std::vector<Listener> _listeners;
        Listener _master;
        PendingAgentEvents _pending;
    };
}
