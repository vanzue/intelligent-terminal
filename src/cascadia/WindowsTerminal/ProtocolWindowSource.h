// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "AppHost.h"
#include "../TerminalApp/ProtocolPageSource.h"

namespace Microsoft::Terminal::Protocol
{
    // Borrow one live-host snapshot for the duration of a synchronous query.
    // Inspecting activation times must not enumerate tabs or marshal a page
    // call on every other window. Never cache the host array between calls.
    class ProtocolWindowSource final : public PaneDirectory::LiveSnapshot
    {
    public:
        using Hosts = std::vector<std::shared_ptr<::AppHost>>;

        explicit ProtocolWindowSource(const Hosts& hosts) noexcept :
            _hosts{ hosts } {}

        template<typename Snapshot>
        static PaneDirectory::LiveSource Bind(Snapshot snapshot)
        {
            return [windows = std::move(snapshot)](const PaneDirectory::VisitWindows& visit) {
                const auto hosts = windows();
                visit(ProtocolWindowSource{ hosts });
            };
        }

        void VisitUnaddressedPage(const size_t index, const PaneDirectory::Current& visit) const override
        {
            const auto& host = _hosts.at(index);
            ProtocolPageSource::VisitCurrent(0, host ? _pageOf(host->Logic()) : nullptr, visit);
        }

        size_t Count() const noexcept override { return _hosts.size(); }
        int64_t Activated(const size_t index) const noexcept override { return _hosts[index]->GetLastActivatedTime(); }

        uint64_t WindowId(const size_t index) const override
        {
            const auto logic = _hosts.at(index)->Logic();
            return logic ? logic.WindowProperties().WindowId() : 0;
        }

        bool Describe(const size_t index, PaneDirectory::Window& info) const override
        {
            const auto logic = _hosts.at(index)->Logic();
            if (!logic)
            {
                return false;
            }
            const auto props = logic.WindowProperties();
            info.WindowId = props.WindowId();
            info.Title = props.WindowNameForDisplay();
            info.TabCount = logic.TabCount();
            return true;
        }

        void VisitPage(const size_t index, const PaneDirectory::Current& visit) const override
        {
            const auto logic = _hosts.at(index)->Logic();
            const auto props = logic ? logic.WindowProperties() : nullptr;
            ProtocolPageSource::VisitCurrent(props ? props.WindowId() : 0, _pageOf(logic), visit);
        }

    private:
        static winrt::TerminalApp::TerminalPage _pageOf(const winrt::TerminalApp::TerminalWindow& logic)
        {
            const auto root = logic ? logic.GetRoot() : nullptr;
            return root ? root.try_as<winrt::TerminalApp::TerminalPage>() : nullptr;
        }

        const Hosts& _hosts;
    };
}
