// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "PaneDirectory.h"
#include "ProtocolParsing.h"

namespace Microsoft::Terminal::Protocol
{
    // Value requests for the existing pane commands. The transport still
    // validates native providers. Only the GUI adapter builds NewTerminalArgs.
    struct PaneCommandTarget
    {
        using Creation = winrt::Microsoft::Terminal::Protocol::TabCreationResult;
        struct Launch
        {
            winrt::hstring profile;
            winrt::hstring commandline;
            winrt::hstring nativeAgentProviderId;
            bool background{};
        };
        struct TabRequest
        {
            uint64_t windowId{};
            Launch launch;
            winrt::hstring title;
            winrt::hstring startingDirectory;
            bool suppressAppTitle{};
        };
        struct SplitRequest
        {
            winrt::guid sessionId{};
            Parsing::SplitDirection direction{ Parsing::SplitDirection::Right };
            float size{ 0.5f };
            Launch launch;
        };

        virtual Creation CreateTab(const TabRequest& request) const = 0;
        virtual Creation SplitPane(const SplitRequest& request) const = 0;
        virtual winrt::hstring ResumeTab(const winrt::hstring& eventJson) const = 0;
        virtual bool ClosePane(winrt::guid id) const = 0;
        virtual bool SendInput(winrt::guid id, const winrt::hstring& text) const = 0;
        virtual bool FocusPane(winrt::guid id) const = 0;
        virtual bool SetVariable(winrt::guid id, const winrt::hstring& name, const winrt::hstring& value) const = 0;

    protected:
        ~PaneCommandTarget() = default;
    };

    // A synchronous, non-owning command facade over the same sources used for
    // reads. Never resolve with a read and then mutate a second snapshot: the
    // page must find its own leaf on the dispatcher that performs the action.
    class PaneCommands final
    {
    public:
        using Target = PaneCommandTarget;
        explicit PaneCommands(const PaneDirectory& directory) noexcept :
            _directory{ directory } {}
        PaneCommands(PaneDirectory&&) = delete;

        [[nodiscard]] HRESULT CreateTab(const Target::TabRequest& request, Target::Creation& result) const noexcept
        {
            result = {};
            return _oneWindow(request.windowId, E_FAIL, [&](const uint64_t window, const Target& target) {
                return _publish(target.CreateTab(request), window, result);
            });
        }

        [[nodiscard]] HRESULT ResumeTab(const uint64_t windowId, const winrt::hstring& eventJson, winrt::hstring& receipt) const noexcept
        {
            receipt.clear();
            RETURN_HR_IF(E_NOT_VALID_STATE, !_directory._live);
            RETURN_HR_IF(E_INVALIDARG, !windowId);
            return _oneWindow(windowId, HRESULT_FROM_WIN32(ERROR_NOT_FOUND), [&](uint64_t, const Target& target) {
                receipt = target.ResumeTab(eventJson);
                return true;
            });
        }

        [[nodiscard]] HRESULT SplitPane(const Target::SplitRequest& request, Target::Creation& result) const noexcept
        {
            result = {};
            return _livePane(request.sessionId, false, [&](const uint64_t window, const Target& target) {
                return _publish(target.SplitPane(request), window, result);
            });
        }

        [[nodiscard]] HRESULT FocusPane(const winrt::guid id) const noexcept
        {
            return _livePane(id, true, [&](uint64_t, const Target& target) { return target.FocusPane(id); });
        }

        [[nodiscard]] HRESULT ClosePane(const winrt::guid id) const noexcept
        {
            return _protocolPane(id, [&](const Target& target) { return target.ClosePane(id); });
        }

        [[nodiscard]] HRESULT SendInput(const winrt::guid id, const winrt::hstring& text) const noexcept
        {
            RETURN_HR_IF(E_NOT_VALID_STATE, !_directory._source);
            RETURN_HR_IF(E_INVALIDARG, id == winrt::guid{});
            // Preserve the legacy no-op even if the pane is no longer present.
            // LF-to-CR normalization remains in the page, including for --raw.
            return text.empty() ? S_OK : _protocolPane(id, [&](const Target& target) { return target.SendInput(id, text); });
        }

        [[nodiscard]] HRESULT SetSessionVariable(const winrt::guid id, const winrt::hstring& name, const winrt::hstring& value) const noexcept
        {
            RETURN_HR_IF(E_NOT_VALID_STATE, !_directory._source);
            RETURN_HR_IF(E_INVALIDARG, name.empty());
            return _protocolPane(id, [&](const Target& target) { return target.SetVariable(id, name, value); });
        }

    private:
        const PaneDirectory& _directory;

        static const Target& _writer(const PaneDirectory::Reader& page)
        {
            const auto writer = page.Writer();
            THROW_HR_IF_NULL(E_NOTIMPL, writer);
            return *writer;
        }

        static bool _publish(Target::Creation created, const uint64_t window, Target::Creation& result) noexcept
        {
            if (created.SessionId == winrt::guid{})
            {
                return false;
            }
            created.WindowId = window;
            result = created;
            return true;
        }

        // A nonzero window is an exact selection, not a preference. A failed
        // creation or a missing page must never trigger another launch.
        template<typename Command>
        HRESULT _oneWindow(const uint64_t id, const HRESULT missing, Command command) const noexcept
        try
        {
            RETURN_HR_IF(E_NOT_VALID_STATE, !_directory._live);
            HRESULT result = missing;
            _directory._live([&](const PaneDirectory::LiveSnapshot& hosts) {
                if (const auto index = id ? hosts.FindWindow(id) : hosts.MostRecent())
                {
                    result = E_FAIL;
                    hosts.VisitPage(*index, [&](const uint64_t window, const PaneDirectory::Reader* page) {
                        if (page && (!id || window == id) && command(window, _writer(*page)))
                        {
                            result = S_OK;
                        }
                    });
                }
            });
            return result;
        }
        CATCH_RETURN()

        // Split uses snapshot order. Focus moves just the most recent live
        // host to the front, retaining the relative order of all other hosts.
        template<typename Command>
        HRESULT _livePane(const winrt::guid id, const bool recentFirst, Command command) const noexcept
        try
        {
            RETURN_HR_IF(E_NOT_VALID_STATE, !_directory._live);
            RETURN_HR_IF(E_INVALIDARG, id == winrt::guid{});
            bool handled{};
            _directory._live([&](const PaneDirectory::LiveSnapshot& hosts) {
                const auto visit = [&](const uint64_t window, const PaneDirectory::Reader* page) {
                    handled = page && command(window, _writer(*page));
                };
                const auto recent = recentFirst ? hosts.MostRecent() : std::nullopt;
                if (recent)
                {
                    hosts.VisitPage(*recent, visit);
                }
                for (size_t i = 0; !handled && i < hosts.Count(); ++i)
                {
                    if (recent != i)
                    {
                        hosts.VisitPage(i, visit);
                    }
                }
            });
            return handled ? S_OK : E_FAIL;
        }
        CATCH_RETURN()

        // Hidden and kept pane trees participate in this search. Only a page
        // miss can continue the walk; a thrown failure stops it immediately.
        template<typename Command>
        HRESULT _protocolPane(const winrt::guid id, Command command) const noexcept
        try
        {
            RETURN_HR_IF(E_NOT_VALID_STATE, !_directory._source);
            RETURN_HR_IF(E_INVALIDARG, id == winrt::guid{});
            bool handled{};
            _directory._source([&](const PaneDirectory::Reader& page) {
                handled = command(_writer(page));
                return handled;
            });
            return handled ? S_OK : E_FAIL;
        }
        CATCH_RETURN()
    };
}
