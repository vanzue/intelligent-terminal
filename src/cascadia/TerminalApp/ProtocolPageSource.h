// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../TerminalProtocol/PaneCommands.h"
#include "ProtocolPageEvents.h"
#include <winrt/TerminalApp.h>

namespace Microsoft::Terminal::Protocol
{
    // Borrow a page only for the current snapshot visit. Queries and commands
    // wait for dispatcher work and must run off the UI thread. Event observation
    // also runs during window creation and never waits for a dispatcher.
    class ProtocolPageSource final : public PaneDirectory::Reader, private PaneCommandTarget
    {
    public:
        template<typename Snapshot>
        static PaneDirectory Bind(Snapshot snapshot, PaneDirectory::LiveSource live = {})
        {
            auto source = [pages = std::move(snapshot)](const PaneDirectory::Visitor& visit) {
                for (const auto& page : pages())
                {
                    if (page && visit(ProtocolPageSource{ page }))
                    {
                        break;
                    }
                }
            };
            return PaneDirectory{ std::move(source), std::move(live) };
        }

        static void VisitCurrent(const uint64_t windowId, const winrt::TerminalApp::TerminalPage& page, const PaneDirectory::Current& visit)
        {
            const ProtocolPageSource reader{ page };
            visit(windowId, page ? &reader : nullptr);
        }

        uint64_t WindowId() const override { return _page.WindowProperties().WindowId(); }

        PaneDirectory::Tabs ListTabs() const override
        {
            return _copy<PaneDirectory::Tabs>(_page.GetProtocolTabs().get());
        }

        PaneDirectory::Panes ListPanes(const uint32_t tabId) const override
        {
            return _copy<PaneDirectory::Panes>(_page.GetProtocolPanes(tabId).get());
        }

        PaneDirectory::Output ReadOutput(const winrt::guid id, const winrt::hstring& source, const int32_t maxLines) const override
        {
            return _page.ReadProtocolPaneOutput(id, source, maxLines).get();
        }

        PaneDirectory::Status ProcessStatus(const winrt::guid id) const override
        {
            return _page.GetProtocolProcessStatus(id).get();
        }

        PaneDirectory::Variable SessionVariable(const winrt::guid id, const winrt::hstring& name) const override
        {
            return _page.GetProtocolSessionVariable(id, name).get();
        }

        PaneDirectory::Profiles ListProfiles() const override
        {
            return _copy<PaneDirectory::Profiles>(_page.GetProtocolProfiles().get());
        }

        PaneDirectory::Pane ActivePane() const override
        {
            return _page.GetProtocolActivePane().get();
        }

        PaneDirectory::Context ReadContext(const PaneDirectory::ContextRequest& request) const override
        {
            return _page.GetProtocolPaneContext(request.source, request.explicitSource, request.maxLines, request.maxCharacters).get();
        }

        bool IsBackground(const winrt::guid id) const override
        {
            return _page.GetProtocolPaneIsBackground(id).get();
        }

        const PaneCommandTarget* Writer() const noexcept override { return this; }
        const PaneEventTarget* Events() const noexcept override { return &_events; }

    private:
        using Args = winrt::Microsoft::Terminal::Settings::Model::NewTerminalArgs;

        static Args _arguments(const Launch& launch)
        {
            const Args args;
            args.NativeAgentProviderId(launch.nativeAgentProviderId);
            if (!launch.profile.empty())
            {
                args.Profile(launch.profile);
            }
            if (!launch.commandline.empty())
            {
                args.Commandline(launch.commandline);
            }
            return args;
        }

        Creation CreateTab(const TabRequest& request) const override
        {
            const auto args = _arguments(request.launch);
            if (!request.startingDirectory.empty())
            {
                args.StartingDirectory(request.startingDirectory);
            }
            if (!request.title.empty())
            {
                args.TabTitle(request.title);
                if (request.suppressAppTitle)
                {
                    args.SuppressApplicationTitle(true);
                }
            }
            return _page.CreateProtocolTab(args, request.launch.background).get();
        }

        Creation SplitPane(const SplitRequest& request) const override
        {
            using Direction = winrt::Microsoft::Terminal::Settings::Model::SplitDirection;
            const auto direction = static_cast<Direction>(request.direction);
            return _page.SplitProtocolPane(request.sessionId, direction, request.size, _arguments(request.launch), request.launch.background).get();
        }

        winrt::hstring ResumeTab(const winrt::hstring& eventJson) const override
        {
            return _page.CreateNativeProfileResumeTab(eventJson).get();
        }

        bool ClosePane(const winrt::guid id) const override { return _page.CloseProtocolPane(id).get(); }
        bool SendInput(const winrt::guid id, const winrt::hstring& text) const override { return _page.SendProtocolInput(id, text).get(); }
        bool FocusPane(const winrt::guid id) const override { return _page.FocusProtocolPane(id).get(); }
        bool SetVariable(const winrt::guid id, const winrt::hstring& name, const winrt::hstring& value) const override
        {
            return _page.SetProtocolSessionVariable(id, name, value).get();
        }

        explicit ProtocolPageSource(const winrt::TerminalApp::TerminalPage& page) noexcept :
            _page{ page } {}
        const winrt::TerminalApp::TerminalPage& _page;
        const ProtocolPageEvents _events{ _page };

        template<typename List, typename Items>
        static List _copy(const Items& items)
        {
            List rows;
            const auto count = items.Size();
            rows.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
            {
                rows.emplace_back(items.GetAt(i));
            }
            return rows;
        }
    };
}
