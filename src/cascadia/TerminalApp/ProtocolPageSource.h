// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../TerminalProtocol/PaneDirectory.h"
#include <winrt/TerminalApp.h>

namespace Microsoft::Terminal::Protocol
{
    // COM worker side of the GUI adapter. Snapshot the live and kept pages
    // before making any projected call. Each page marshals to its dispatcher;
    // never run the synchronous visitor on that dispatcher.
    class ProtocolPageSource final : public PaneDirectory::Reader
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

    private:
        explicit ProtocolPageSource(const winrt::TerminalApp::TerminalPage& page) noexcept :
            _page{ page } {}
        const winrt::TerminalApp::TerminalPage& _page;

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
