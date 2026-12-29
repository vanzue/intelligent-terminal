// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "PaneDirectory.h"
#include "ProtocolParsing.h"

#include <atomic>
#include <string>

namespace Microsoft::Terminal::Protocol
{
    struct PaneEventTarget
    {
        using Route = Parsing::SendEventRoute;
        using Publish = std::function<void(const std::string&)>;

        struct Hook
        {
            winrt::guid paneId{};
            // In-process only. The COM adapter retains the original process
            // evidence. Recheck at UI delivery, never serialize the callback.
            std::function<uint64_t()> rootIfLive;
        };
        struct Message
        {
            Route route;
            winrt::hstring json;
            Hook hook{};
        };

        virtual void Post(const Message& message) const = 0;
        virtual void Observe(const Publish& publish) const = 0;

    protected:
        ~PaneEventTarget() = default;
    };

    // Classify at the transport boundary. Here, choose a destination set
    // exactly once. The GUI owns tab matching and its asynchronous callouts;
    // the publisher enqueues only. COM sink lifetime belongs to the transport.
    class PaneEvents final
    {
    public:
        using Target = PaneEventTarget;
        using Route = Target::Route;
        using Track = std::function<void(const winrt::hstring&)>;
        struct Channels
        {
            Track track;
            Target::Publish publish;
        };

        PaneEvents(const PaneDirectory& directory, const Channels& channels) noexcept :
            _directory{ directory }, _channels{ channels } {}
        PaneEvents(PaneDirectory&&, const Channels&) = delete;
        PaneEvents(const PaneDirectory&, Channels&&) = delete;

        void Observe() const
        {
            if (_channels.publish)
            {
                _live(0, [&](const Target& target) { target.Observe(_channels.publish); });
            }
        }

        [[nodiscard]] HRESULT Dispatch(const Route route, const winrt::hstring& original, const Json::Value& parsed) const noexcept
        try
        {
            switch (route)
            {
            case Route::AutofixState:
            case Route::AgentStatus:
            case Route::AgentAvailability:
            case Route::AgentSwitch:
            case Route::CloseAgentPane:
            case Route::AgentState:
            case Route::PaneAgentSession:
            case Route::AgentChipTarget:
            case Route::AgentSessionsRetired:
                _pages({ route, original });
                break;
            case Route::AgentInstallation:
                _pages({ Route::AgentAvailability, original });
                _publish(winrt::to_string(original));
                break;
            case Route::DefaultPaste:
            case Route::AgentContextMenu:
            case Route::SessionRegistryChanged:
                _postLive({ route, original });
                break;
            case Route::ResumeInNewAgentTab:
                if (const auto window = _resumeWindow(parsed))
                {
                    _postLive({ route, original }, window);
                }
                break;
            case Route::RestartAgentStack:
            {
                // Stamp before fan-out so late dispatchers join the same
                // operation. A supplied nonempty request ID is preserved.
                static std::atomic<uint64_t> nextRequestId{};
                auto stamped = parsed;
                Parsing::EnsureRequestId(stamped, std::to_string(GetCurrentProcessId()) + "-restart-" + std::to_string(++nextRequestId));
                Json::StreamWriterBuilder writer;
                writer["indentation"] = "";
                _postLive({ route, winrt::to_hstring(Json::writeString(writer, stamped)) });
                break;
            }
            case Route::Invalid:
            case Route::Broadcast:
                return E_INVALIDARG; // Broadcast has its own normalized envelope.
            }
            return S_OK;
        }
        CATCH_RETURN()

        [[nodiscard]] HRESULT Broadcast(const std::string& normalized, Target::Hook hook) const noexcept
        try
        {
            // A qualified hook association has to reach the subscriber before
            // the GUI can emit a Reset. Ordinary messages retain mirror-first
            // order. Neither route publishes twice or resolves the active pane.
            const auto publishFirst = static_cast<bool>(hook.rootIfLive);
            if (publishFirst)
            {
                _publish(normalized);
            }
            _pages({ Route::PaneAgentSession, winrt::to_hstring(normalized), std::move(hook) });
            if (!publishFirst)
            {
                _publish(normalized);
            }
            return S_OK;
        }
        CATCH_RETURN()

    private:
        const PaneDirectory& _directory;
        const Channels& _channels;

        static uint64_t _resumeWindow(const Json::Value& event) noexcept
        try
        {
            const auto& params = event["params"];
            return params.isObject() && params["window_id"].isString() ? std::stoull(params["window_id"].asString()) : 0;
        }
        catch (...)
        {
            return 0;
        }

        void _publish(const std::string& payload) const
        {
            if (_channels.publish)
            {
                _channels.publish(payload);
            }
        }

        void _pages(const Target::Message& message) const
        {
            if (!_directory._source)
            {
                return;
            }
            if (message.route == Route::PaneAgentSession && _channels.track)
            {
                _channels.track(message.json);
            }
            _directory._source([&](const PaneDirectory::Reader& page) {
                if (const auto target = page.Events())
                {
                    target->Post(message);
                }
                return false;
            });
        }

        void _postLive(const Target::Message& message, const uint64_t window = 0) const
        {
            _live(window, [&](const Target& target) { target.Post(message); });
        }

        template<typename Action>
        void _live(const uint64_t window, Action action) const
        {
            if (!_directory._live)
            {
                return;
            }
            _directory._live([&](const PaneDirectory::LiveSnapshot& hosts) {
                const auto visit = [&](const uint64_t id, const PaneDirectory::Reader* page) {
                    if (page && (!window || id == window))
                    {
                        if (const auto target = page->Events())
                        {
                            action(*target);
                        }
                    }
                };
                if (window)
                {
                    if (const auto index = hosts.FindWindow(window))
                    {
                        hosts.VisitPage(*index, visit);
                    }
                    return;
                }
                for (size_t i = 0; i < hosts.Count(); ++i)
                {
                    hosts.VisitUnaddressedPage(i, visit);
                }
            });
        }
    };
}
