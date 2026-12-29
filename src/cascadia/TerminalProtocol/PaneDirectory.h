// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <functional>
#include <utility>
#include <vector>
#include <wil/result.h>
#include <winrt/Microsoft.Terminal.Protocol.h>

namespace Microsoft::Terminal::Protocol
{
    // The legacy read side of the presentation directory. Each query visits
    // one fresh snapshot in GUI order. No host, page or control is returned,
    // and a miss is never retried against the independent session registry.
    class PaneDirectory final
    {
    public:
        using Tabs = std::vector<winrt::Microsoft::Terminal::Protocol::TabInfo>;
        using Panes = std::vector<winrt::Microsoft::Terminal::Protocol::PaneInfo>;
        using Output = winrt::Microsoft::Terminal::Protocol::PaneOutput;
        using Status = winrt::Microsoft::Terminal::Protocol::ProcessStatus;
        using Variable = winrt::Microsoft::Terminal::Protocol::SessionVariable;

        struct Reader
        {
            virtual uint64_t WindowId() const = 0;
            virtual Tabs ListTabs() const = 0;
            virtual Panes ListPanes(uint32_t tabId) const = 0;
            virtual Output ReadOutput(winrt::guid sessionId, const winrt::hstring& source, int32_t maxLines) const = 0;
            virtual Status ProcessStatus(winrt::guid sessionId) const = 0;
            virtual Variable SessionVariable(winrt::guid sessionId, const winrt::hstring& name) const = 0;

        protected:
            ~Reader() = default;
        };

        // Synchronous and borrowed. True stops enumeration at the first
        // answering page. A status poll need not fetch any window metadata.
        using Visitor = std::function<bool(const Reader&)>;
        using Source = std::function<void(const Visitor&)>;

        PaneDirectory() = default;
        explicit PaneDirectory(Source source) :
            _source{ std::move(source) } {}

        [[nodiscard]] HRESULT ListTabs(const uint64_t windowId, Tabs& result) const noexcept
        {
            return _list(windowId, result, [](const Reader& page) { return page.ListTabs(); });
        }

        [[nodiscard]] HRESULT ListPanes(const uint64_t windowId, const uint32_t tabId, Panes& result) const noexcept
        {
            // Zero is a real tab index. UINT32_MAX means all tabs.
            return _list(windowId, result, [=](const Reader& page) { return page.ListPanes(tabId); });
        }

        [[nodiscard]] HRESULT ReadPaneOutput(const winrt::guid id, const winrt::hstring& source, const int32_t maxLines, Output& result) const noexcept
        {
            return _lookup(id, result, [&](const Reader& page) {
                return page.ReadOutput(id, source.empty() ? winrt::hstring{ L"scrollback" } : source, maxLines);
            });
        }

        [[nodiscard]] HRESULT GetProcessStatus(const winrt::guid id, Status& result) const noexcept
        {
            return _lookup(id, result, [=](const Reader& page) { return page.ProcessStatus(id); });
        }

        [[nodiscard]] HRESULT GetSessionVariable(const winrt::guid id, const winrt::hstring& name, Variable& result) const noexcept
        {
            return _lookup(id, result, [&](const Reader& page) { return page.SessionVariable(id, name); });
        }

    private:
        Source _source;

        template<typename List, typename Query>
        HRESULT _list(const uint64_t windowId, List& result, Query query) const noexcept
        try
        {
            result.clear();
            RETURN_HR_IF(E_NOT_VALID_STATE, !_source);
            List rows;
            _source([&](const Reader& page) {
                const auto owner = page.WindowId();
                if (!windowId || owner == windowId)
                {
                    for (auto& row : query(page))
                    {
                        row.WindowId = owner;
                        rows.emplace_back(std::move(row));
                    }
                }
                return false;
            });
            result = std::move(rows); // Do not publish a partial enumeration on failure.
            return S_OK;
        }
        CATCH_RETURN()

        template<typename Value, typename Query>
        HRESULT _lookup(const winrt::guid id, Value& result, Query query) const noexcept
        try
        {
            result = {};
            RETURN_HR_IF(E_NOT_VALID_STATE, !_source);
            Value answer{};
            _source([&](const Reader& page) {
                answer = query(page);
                return answer.SessionId != winrt::guid{};
            });
            // An empty variable or empty output can still be a valid answer.
            RETURN_HR_IF(E_FAIL, answer.SessionId == winrt::guid{} || answer.SessionId != id);
            result = std::move(answer);
            return S_OK;
        }
        CATCH_RETURN()
    };
}
