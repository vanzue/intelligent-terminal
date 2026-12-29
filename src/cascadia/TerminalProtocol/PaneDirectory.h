// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <functional>
#include <optional>
#include <utility>
#include <vector>
#include <wil/result.h>
#include <winrt/Microsoft.Terminal.Protocol.h>

namespace Microsoft::Terminal::Protocol
{
    struct PaneCommandTarget;
    struct PaneEventTarget;
    class PaneCommands;
    class PaneEvents;

    // The legacy presentation directory. Each operation visits one fresh
    // snapshot in GUI order. No host, page or control is returned,
    // and a miss is never retried against the independent session registry.
    class PaneDirectory final
    {
    public:
        using Tabs = std::vector<winrt::Microsoft::Terminal::Protocol::TabInfo>;
        using Panes = std::vector<winrt::Microsoft::Terminal::Protocol::PaneInfo>;
        using Output = winrt::Microsoft::Terminal::Protocol::PaneOutput;
        using Status = winrt::Microsoft::Terminal::Protocol::ProcessStatus;
        using Variable = winrt::Microsoft::Terminal::Protocol::SessionVariable;
        using Window = winrt::Microsoft::Terminal::Protocol::WindowInfo;
        using Windows = std::vector<Window>;
        using Pane = winrt::Microsoft::Terminal::Protocol::PaneInfo;
        using Profiles = std::vector<winrt::Microsoft::Terminal::Protocol::ProfileInfo>;
        using Context = winrt::Microsoft::Terminal::Protocol::PaneContext;

        struct ContextRequest
        {
            winrt::guid source{};
            bool explicitSource{};
            int32_t maxLines{};
            int32_t maxCharacters{};
        };
        struct ContextResult
        {
            Context info{};
            bool background{}; // Response-only; not part of the PaneContext ABI.
        };
        struct ContextFailure
        {
            const char* reason{};
            uint64_t windowId{};
        };

        struct Reader
        {
            virtual uint64_t WindowId() const = 0;
            virtual Tabs ListTabs() const = 0;
            virtual Panes ListPanes(uint32_t tabId) const = 0;
            virtual Output ReadOutput(winrt::guid sessionId, const winrt::hstring& source, int32_t maxLines) const = 0;
            virtual Status ProcessStatus(winrt::guid sessionId) const = 0;
            virtual Variable SessionVariable(winrt::guid sessionId, const winrt::hstring& name) const = 0;
            virtual Profiles ListProfiles() const = 0;
            virtual Pane ActivePane() const = 0;
            virtual Context ReadContext(const ContextRequest& request) const = 0;
            virtual bool IsBackground(winrt::guid sessionId) const = 0;
            // A command must target this exact page within the same visit.
            // Read-only sources cannot accidentally accept mutations.
            virtual const PaneCommandTarget* Writer() const noexcept { return nullptr; }
            virtual const PaneEventTarget* Events() const noexcept { return nullptr; }

        protected:
            ~Reader() = default;
        };

        // Synchronous and borrowed. True stops enumeration at the first
        // answering page. A status poll need not fetch any window metadata.
        using Visitor = std::function<bool(const Reader&)>;
        using Source = std::function<void(const Visitor&)>;

        // Live hosts and protocol pages are intentionally different sets. A
        // kept page may answer an explicit read, but it is not a live window.
        using Current = std::function<void(uint64_t, const Reader*)>;
        struct LiveSnapshot
        {
            virtual size_t Count() const noexcept = 0;
            virtual int64_t Activated(size_t index) const noexcept = 0;
            virtual uint64_t WindowId(size_t index) const = 0; // No title or tab-count query.
            virtual bool Describe(size_t index, Window& info) const = 0;
            virtual void VisitPage(size_t index, const Current& visit) const = 0;
            // VT registration can run before a window has properties. Live
            // fan-out needs only the page, not its ID or activation time.
            virtual void VisitUnaddressedPage(size_t index, const Current& visit) const { VisitPage(index, visit); }

            std::optional<size_t> FindWindow(const uint64_t id) const
            {
                for (size_t i = 0; id && i < Count(); ++i)
                {
                    if (WindowId(i) == id)
                    {
                        return i;
                    }
                }
                return std::nullopt;
            }

            std::optional<size_t> MostRecent() const noexcept
            {
                // Preserve the first host on a tie, including the historical
                // no-selection case when every timestamp is INT64_MIN.
                std::optional<size_t> selected;
                auto latest = INT64_MIN;
                for (size_t i = 0; i < Count(); ++i)
                {
                    if (const auto stamp = Activated(i); stamp > latest)
                    {
                        selected = i;
                        latest = stamp;
                    }
                }
                return selected;
            }

        protected:
            ~LiveSnapshot() = default;
        };
        using VisitWindows = std::function<void(const LiveSnapshot&)>;
        using LiveSource = std::function<void(const VisitWindows&)>;

        PaneDirectory() = default;
        explicit PaneDirectory(Source source, LiveSource live = {}) :
            _source{ std::move(source) }, _live{ std::move(live) } {}

        bool Installed() const noexcept { return _source && _live; }

        [[nodiscard]] HRESULT ListWindows(Windows& result) const noexcept
        try
        {
            result.clear();
            RETURN_HR_IF(E_NOT_VALID_STATE, !_live);
            Windows rows;
            _live([&](const LiveSnapshot& hosts) {
                const auto recent = hosts.MostRecent();
                rows.reserve(hosts.Count());
                for (size_t i = 0; i < hosts.Count(); ++i)
                {
                    Window info{};
                    if (hosts.Describe(i, info))
                    {
                        info.IsFocused = recent == i;
                        rows.emplace_back(std::move(info));
                    }
                }
            });
            result = std::move(rows);
            return S_OK;
        }
        CATCH_RETURN()

        [[nodiscard]] HRESULT ListProfiles(Profiles& result) const noexcept
        {
            result.clear();
            return _current([&](uint64_t, const Reader& page) {
                result = page.ListProfiles();
                return S_OK;
            });
        }

        [[nodiscard]] HRESULT GetActivePane(Pane& result) const noexcept
        {
            result = {};
            return _current([&](const uint64_t window, const Reader& page) -> HRESULT {
                auto pane = page.ActivePane();
                RETURN_HR_IF(E_FAIL, pane.SessionId == winrt::guid{});
                pane.WindowId = window;
                result = std::move(pane);
                return S_OK;
            });
        }

        [[nodiscard]] HRESULT GetPaneContext(ContextRequest request, ContextResult& result, ContextFailure& failure) const noexcept
        try
        {
            result = {};
            failure = {};
            if (request.explicitSource ? !_source : !_live)
            {
                failure.reason = "server_not_initialized";
                return E_NOT_VALID_STATE;
            }
            RETURN_HR_IF(E_INVALIDARG, request.maxLines < 0 || request.maxLines > 1000 || request.maxCharacters < 0 || request.maxCharacters > 100000);
            RETURN_HR_IF(E_INVALIDARG, request.explicitSource && request.source == winrt::guid{});

            const auto read = [&](const uint64_t window, const Reader& page) {
                failure = { "page_context_exception", window };
                auto info = page.ReadContext(request);
                failure = {};
                if (info.Pane.SessionId == winrt::guid{})
                {
                    return false;
                }
                if (request.explicitSource && info.Pane.SessionId != request.source)
                {
                    return true; // Stop on an inconsistent answer. Do not retarget.
                }
                info.Pane.WindowId = request.explicitSource ? page.WindowId() : window;
                const auto background = page.IsBackground(info.Pane.SessionId);
                result = { std::move(info), background };
                return true;
            };
            if (request.explicitSource)
            {
                _source([&](const Reader& page) { return read(0, page); });
                if (result.info.Pane.SessionId == winrt::guid{})
                {
                    failure.reason = "explicit_source_unresolved";
                    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                }
                return S_OK;
            }
            // An implicit query deliberately ignores the incoming GUID. Only
            // the selected live page may choose its effective source pane.
            request.source = {};
            const auto active = [&](const uint64_t window, const Reader& page) {
                if (!read(window, page))
                {
                    failure = { "page_returned_no_pane", window };
                    return E_FAIL;
                }
                return S_OK;
            };
            return _current(active, &failure);
        }
        CATCH_RETURN()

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
        friend class PaneCommands;
        friend class PaneEvents;
        Source _source;
        LiveSource _live;

        template<typename Query>
        HRESULT _current(Query query, ContextFailure* failure = nullptr) const noexcept
        try
        {
            RETURN_HR_IF(E_NOT_VALID_STATE, !_live);
            HRESULT status = E_FAIL;
            _live([&](const LiveSnapshot& hosts) {
                if (const auto index = hosts.MostRecent())
                {
                    hosts.VisitPage(*index, [&](const uint64_t window, const Reader* page) {
                        if (page)
                        {
                            status = query(window, *page);
                        }
                        else if (failure)
                        {
                            *failure = { "page_unavailable", window };
                        }
                    });
                }
                else if (failure)
                {
                    failure->reason = "no_recent_host";
                }
            });
            return status;
        }
        CATCH_RETURN()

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
