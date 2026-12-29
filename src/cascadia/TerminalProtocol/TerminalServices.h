// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "EventSubscriptions.h"
#include "PaneCommands.h"
#include "PaneEvents.h"

namespace Microsoft::Terminal::Protocol
{
    // Installed before class registration and immutable while serving. The
    // snapshot providers, not this object, own platform-specific UI access.
    class TerminalServices final
    {
    public:
        explicit TerminalServices(PaneDirectory directory = {}, PaneEvents::Track track = {}) :
            _directory{ std::move(directory) },
            _channels{ std::move(track), [listeners = _listeners](const std::string& json) { listeners->Publish(json); } } {}

        bool Installed() const noexcept { return _directory.Installed(); }
        const PaneDirectory& Queries() const& noexcept { return _directory; }
        PaneCommands Commands() const& noexcept { return PaneCommands{ _directory }; }
        PaneEvents Events() const& noexcept { return PaneEvents{ _directory, _channels }; }
        const std::shared_ptr<EventSubscriptions>& Subscriptions() const& noexcept { return _listeners; }

    private:
        PaneDirectory _directory;
        // A page's VT handler retains only the queue broker, not the GUI
        // snapshot providers, COM clients or the lifetime of this facade.
        std::shared_ptr<EventSubscriptions> _listeners{ std::make_shared<EventSubscriptions>() };
        PaneEvents::Channels _channels;
    };
}
