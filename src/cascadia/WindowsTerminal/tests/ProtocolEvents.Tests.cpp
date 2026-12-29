// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

// Exercise the actual classic COM adapter and delivery workers in this process.
// Do not register a factory, discover a Terminal instance or start a GUI.
#include "pch.h"
#include "TerminalProtocolComServer.h"

#include <condition_variable>
#include <stdexcept>

namespace
{
    using namespace Microsoft::WRL;
    using Server = TerminalProtocolComServer;

    void require(const bool value, const char* message)
    {
        if (!value)
        {
            throw std::runtime_error{ message };
        }
    }

    struct Sink final : RuntimeClass<RuntimeClassFlags<ClassicCom>, ITerminalProtocolEventSink, IAgileObject>
    {
        const DWORD producer{ GetCurrentThreadId() };
        wil::unique_event entered{ wil::EventOptions::ManualReset };
        std::function<HRESULT()> callback;

        STDMETHODIMP OnEvent(BSTR json) override
        try
        {
            entered.SetEvent();
            const auto result = callback ? callback() : S_OK;
            {
                std::lock_guard guard{ mutex };
                offProducer = offProducer && GetCurrentThreadId() != producer;
                status = result;
                messages.emplace_back(json, SysStringLen(json));
            }
            changed.notify_one();
            return result;
        }
        CATCH_RETURN()

        void expect(const std::vector<std::wstring>& expected, const HRESULT result = S_OK)
        {
            std::unique_lock guard{ mutex };
            require(changed.wait_for(guard, std::chrono::seconds{ 5 }, [&] { return messages.size() >= expected.size(); }), "callback timed out");
            require(messages == expected, "unexpected payload, order or delivery count");
            require(offProducer && status == result, "callback ran on producer or returned unexpected status");
        }

    private:
        std::mutex mutex;
        std::condition_variable changed;
        std::vector<std::wstring> messages;
        HRESULT status{};
        bool offProducer{ true };
    };

    HRESULT send(ITerminalProtocol* server, const wchar_t* json)
    {
        const wil::unique_bstr message{ SysAllocString(json) };
        require(static_cast<bool>(message), "BSTR allocation failed");
        return server->SendEvent(message.get());
    }

    void independentListeners()
    {
        // Install an empty presentation directory. It can record the exact
        // session mirror, but cannot resolve a real host, pane or command.
        const auto mirrors = std::make_shared<std::vector<winrt::hstring>>();
        Server::s_InstallServices(Microsoft::Terminal::Protocol::PaneDirectory{ [](const auto&) {}, [](const auto&) {} },
                                  [mirrors](const auto& json) { mirrors->push_back(json); });
        const auto slow = Make<Server>();
        const auto fast = Make<Server>();
        const auto stalled = Make<Sink>();
        const auto receiving = Make<Sink>();
        const auto fresh = Make<Sink>();
        const auto release = std::make_shared<wil::unique_event>(wil::EventOptions::ManualReset);
        const auto cleanup = wil::scope_exit([&]() noexcept { release->SetEvent(); });
        stalled->callback = [release] { return release->wait(10000) ? S_OK : E_ABORT; };
        wil::unique_bstr tabs;
        winrt::check_hresult(slow->ListTabs(0, tabs.addressof()));
        require(tabs && std::wstring_view{ tabs.get() } == L"[]", "empty directory returned tabs");
        const GUID missing{ 42 };
        require(slow->SendInput(missing, nullptr) == S_OK && slow->ClosePane(missing) == E_FAIL, "empty directory command mismatch");
        require(slow->Subscribe(nullptr) == E_INVALIDARG, "null sink accepted");
        winrt::check_hresult(slow->Subscribe(stalled.Get()));
        winrt::check_hresult(fast->Subscribe(receiving.Get()));
        winrt::check_hresult(fast->Subscribe(receiving.Get()));
        require(send(fast.Get(), L"[]") == E_INVALIDARG, "invalid event accepted");
        winrt::check_hresult(send(fast.Get(), LR"({"method":"agent_status"})"));
        winrt::check_hresult(send(fast.Get(), LR"({"params":{"event":"fixture"}})"));
        constexpr auto normalized = LR"({"method":"agent_event","params":{"event":"fixture"},"type":"event"})";
        require(stalled->entered.wait(5000), "slow sink did not start");
        Server::s_NotifyEventToComClients(R"({"method":"kept"})");
        constexpr auto kept = LR"({"method":"kept"})";
        receiving->expect({ normalized, kept });

        // Drop the first listener's backlog while its callback is still
        // blocked. A fresh subscription must work before the old one returns.
        winrt::check_hresult(slow->Unsubscribe());
        winrt::check_hresult(slow->Subscribe(fresh.Get()));
        constexpr auto install = LR"({ "method":"agent_availability_changed", "params":{"installation_completed":true} })";
        winrt::check_hresult(send(fast.Get(), install));
        fresh->expect({ install });
        receiving->expect({ normalized, kept, install });
        require(mirrors->size() == 1 && mirrors->front() == normalized, "unexpected session association");
        release->SetEvent();
        stalled->expect({ normalized });
        winrt::check_hresult(fast->Unsubscribe());
        winrt::check_hresult(slow->Unsubscribe());
        puts("Isolated delivery, exact envelopes and fresh subscription passed.");
    }

    void replaceInFlight()
    {
        const auto server = Make<Server>();
        const auto old = Make<Sink>();
        const auto current = Make<Sink>();
        const auto release = std::make_shared<wil::unique_event>(wil::EventOptions::ManualReset);
        const auto cleanup = wil::scope_exit([&]() noexcept { release->SetEvent(); });
        old->callback = [release] { return release->wait(10000) ? E_FAIL : E_ABORT; };
        current->callback = [server] { return server->Unsubscribe(); };
        winrt::check_hresult(server->Subscribe(old.Get()));
        Server::s_NotifyEventToComClients("first");
        require(old->entered.wait(5000), "original callback did not start");
        winrt::check_hresult(server->Subscribe(current.Get()));
        Server::s_NotifyEventToComClients("second");
        release->SetEvent();
        old->expect({ L"first" }, E_FAIL);
        // The failed callback cannot close the replacement sink's gate. The
        // replacement can synchronously unsubscribe from its own OnEvent.
        current->expect({ L"second" });
        puts("In-flight replacement and reentrant unsubscribe passed.");
    }

    void releaseDuringCallback()
    {
        auto server = Make<Server>();
        const auto sink = Make<Sink>();
        const auto release = std::make_shared<wil::unique_event>(wil::EventOptions::ManualReset);
        const auto cleanup = wil::scope_exit([&]() noexcept { release->SetEvent(); });
        sink->callback = [release] { return release->wait(10000) ? S_OK : E_ABORT; };
        winrt::check_hresult(server->Subscribe(sink.Get()));
        Server::s_NotifyEventToComClients("in-flight");
        require(sink->entered.wait(5000), "final callback did not start");
        server.Reset();
        Server::s_NotifyEventToComClients("late");
        release->SetEvent();
        sink->expect({ L"in-flight" });
        puts("Release during slow callback passed.");
    }
}

int wmain()
try
{
    const auto apartment = wil::CoInitializeEx(COINIT_MULTITHREADED);
    independentListeners();
    replaceInFlight();
    releaseDuringCallback();
    return 0;
}
catch (const std::exception& error)
{
    fprintf(stderr, "%s\n", error.what());
    return 1;
}
catch (...)
{
    fprintf(stderr, "Protocol event test failed: %08X\n", static_cast<unsigned>(wil::ResultFromCaughtException()));
    return 1;
}
