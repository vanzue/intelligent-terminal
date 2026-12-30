// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "../../UnitTests_Control/pch.h"
#include "../../UnitTests_Control/MockControlSettings.h"
#include "../../../buffer/out/Row.hpp"
#include "../../TerminalApp/ContentManager.h"
#include "../../TerminalApp/WorkspaceActions.h"
#include "../../TerminalApp/WorkspaceLayout.h"
#include "../../inc/IndependentHost.h"
#include "../../inc/NotificationIconRegistration.h"
#include "../../TerminalControl/HeadlessControl.h"
#include "../../TerminalControl/HeadlessResize.h"
#include "../../TerminalConnection/ConptyLaunch.h"
#include <fstream>
#include <psapi.h>
#include <tlhelp32.h>
#include <winstring.h>

using namespace WEX::TestExecution;
using namespace winrt::Microsoft::Terminal;
using Manager = winrt::TerminalApp::implementation::ContentManager;

namespace TerminalAppUnitTests
{
    // No App, XAML island, window or pane. Construct the real ContentManager
    // on its dispatcher and activate controls through the staged WinRT DLL.
    class HeadlessContentTests
    {
        BEGIN_TEST_CLASS(HeadlessContentTests)
            TEST_CLASS_PROPERTY(L"TestTimeout", L"0:0:45")
        END_TEST_CLASS()

        TEST_CLASS_SETUP(Setup)
        {
            winrt::init_apartment();
            return true;
        }

        TEST_CLASS_CLEANUP(Cleanup)
        {
            winrt::uninit_apartment();
            return true;
        }

        TEST_METHOD(OrdinaryContent);
        TEST_METHOD(SessionSnapshotIdentity);
        TEST_METHOD(OwnerRetainsFastExit);
        TEST_METHOD(OwnerRejectsBeforeLaunch);
        TEST_METHOD(OwnerClosesDuringOutput);
        TEST_METHOD(OwnerClosesDuringObserver);
        void _closeDuringCallback(bool optionalObserver);
        TEST_METHOD(OwnerRecordLimit);
        TEST_METHOD(OwnerAutomaticExpiry);
        TEST_METHOD(OwnerPressureOrder);
        TEST_METHOD(OwnerResourceStress);
        TEST_METHOD(OwnerResourceSoak);
        TEST_METHOD(OwnerReaderFailure);
        TEST_METHOD(OwnerQuitBarrier);
        TEST_METHOD(OwnerRecoveryAdmission);
        TEST_METHOD(IconRegistrationFailure);
        TEST_METHOD(OwnerResizeReservations);
        TEST_METHOD(OwnerSequenceBudget);
        TEST_METHOD(OwnerPageBudget);
        TEST_METHOD(OwnerImageBudget);
        TEST_METHOD(OwnerRowBudget);
        TEST_METHOD(OwnerClaimCompetition);
        TEST_METHOD(OwnerClaimRetention);
        TEST_METHOD(OwnerClaimInvalidation);
        TEST_METHOD(OwnerClaimLayout);
        TEST_METHOD(WorkspaceSplitAdmission);
        TEST_METHOD(WorkspaceLayoutValues);
        TEST_METHOD(OwnerWorkspaceCommit);
        TEST_METHOD(OwnerBoundPeerSplit);
        TEST_METHOD(OwnerSplitAnchorAndStaleClose);
        TEST_METHOD(OwnerBoundExit);
        TEST_METHOD(OwnerBoundResize);
        void _claimCompetition(bool bindBeforeExit);
        void _resourceStress(int cycles);

        struct Owner
        {
            winrt::Windows::System::DispatcherQueueController dispatcher{ winrt::Windows::System::DispatcherQueueController::CreateOnDedicatedThread() };
            winrt::com_ptr<Manager> manager;

            explicit Owner(uint32_t retentionMs = 0, uint64_t rowLimit = UINT64_MAX, uint64_t ownerRowLimit = UINT64_MAX)
            {
                run([&] { manager = retentionMs ? winrt::make_self<Manager>(retentionMs, rowLimit, ownerRowLimit) : winrt::make_self<Manager>(); });
            }

            ~Owner()
            {
                try
                {
                    run([&] { manager = nullptr; });
                    dispatcher.ShutdownQueueAsync().get();
                }
                CATCH_LOG();
            }

            void run(auto callback)
            {
                wil::unique_event finished;
                finished.create();
                std::exception_ptr error;
                THROW_HR_IF(E_ABORT, !dispatcher.DispatcherQueue().TryEnqueue([&] {
                    try
                    {
                        callback();
                    }
                    catch (...)
                    {
                        error = std::current_exception();
                    }
                    finished.SetEvent();
                }));
                // TAEF owns the hard timeout. Never abandon a callback which
                // still has references into the test stack.
                finished.wait();
                if (error)
                {
                    std::rethrow_exception(error);
                }
            }
        };

        static wil::shared_event finalized(const Control::ControlInteractivity& content)
        {
            // Subscribe then recheck; native clients can finish before Start returns.
            wil::shared_event ready;
            ready.create(wil::EventOptions::ManualReset);
            const auto core = content.Core();
            core.ConnectionStateChanged([ready](const winrt::Windows::Foundation::IInspectable& sender, auto&&) {
                if (sender.as<Control::IHeadlessControl>()->FinalizedAtMs())
                {
                    ready.SetEvent();
                }
            });
            if (core.as<Control::IHeadlessControl>()->FinalizedAtMs())
            {
                ready.SetEvent();
            }
            return ready;
        }

        struct ResourceSample
        {
            SIZE_T privateBytes{};
            SIZE_T workingSet{};
            DWORD handles{};
            uint32_t threads{};
        };

        static ResourceSample sampleResources(const wchar_t* phase, int cycle)
        {
            PROCESS_MEMORY_COUNTERS_EX memory{};
            memory.cb = sizeof(memory);
            const auto process = GetCurrentProcess();
            VERIFY_WIN32_BOOL_SUCCEEDED(K32GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)));
            DWORD handles{};
            VERIFY_WIN32_BOOL_SUCCEEDED(GetProcessHandleCount(process, &handles));
            const wil::unique_hfile snapshot{ CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0) };
            THROW_LAST_ERROR_IF(!snapshot);
            THREADENTRY32 thread{};
            thread.dwSize = sizeof(thread);
            uint32_t threads = 0;
            VERIFY_WIN32_BOOL_SUCCEEDED(Thread32First(snapshot.get(), &thread));
            do
            {
                threads += thread.th32OwnerProcessID == GetCurrentProcessId();
            } while (Thread32Next(snapshot.get(), &thread));
            if (phase)
            {
                const auto sample = fmt::format(L"OwnerResources cycle={} phase={} private={} workingSet={} handles={} threads={}", cycle, phase, memory.PrivateUsage, memory.WorkingSetSize, handles, threads);
                WEX::Logging::Log::Comment(sample.c_str());
            }
            return { memory.PrivateUsage, memory.WorkingSetSize, handles, threads };
        }

        static winrt::Windows::Foundation::Collections::ValueSet recipe(const winrt::hstring& role)
        {
            using winrt::Windows::Foundation::PropertyValue;
            const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
            const auto client = directory / L"HeadlessConptyClient.exe";
            const winrt::hstring args[]{ role };
            const winrt::Windows::Foundation::Collections::ValueSet launch;
            launch.Insert(L"applicationOutputOnly", winrt::box_value(true));
            launch.Insert(L"nativeExecutable", PropertyValue::CreateString(client.c_str()));
            launch.Insert(L"nativeArguments", PropertyValue::CreateStringArray(args));
            launch.Insert(L"startingDirectory", PropertyValue::CreateString(directory.c_str()));
            launch.Insert(L"initialRows", winrt::box_value(24u));
            launch.Insert(L"initialCols", winrt::box_value(80u));
            return launch;
        }
    };

    void HeadlessContentTests::OrdinaryContent()
    {
        Owner owner;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            const TerminalConnection::EchoConnection connection;
            const auto content = owner.manager->CreateCore(*settings, *settings, connection);
            VERIFY_IS_TRUE(owner.manager->TryLookupCore(content.Id()) == content);
            VERIFY_IS_TRUE(static_cast<bool>(content.Core().try_as<Control::IHeadlessControl>()));
            content.Close();
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupCore(content.Id())));
            VERIFY_IS_FALSE(owner.manager->HasKeptSessions());
        });
    }

    void HeadlessContentTests::SessionSnapshotIdentity()
    {
        Owner owner;
        const winrt::guid id{ L"{13f7aa41-8837-473e-92a3-f1e682ab1014}" };
        const winrt::guid next{ L"{0771c815-f421-42a1-a2c5-a381c07ce842}" };
        VERIFY_THROWS_SPECIFIC(
            (void)owner.manager->TryGetSessionSnapshot(id),
            wil::ResultException,
            [](const wil::ResultException& e) { return e.GetErrorCode() == RPC_E_WRONG_THREAD; });
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            const auto makeConnection = [](const winrt::guid session) {
                const winrt::Windows::Foundation::Collections::ValueSet args;
                args.Insert(L"sessionId", winrt::box_value(session));
                const TerminalConnection::ConptyConnection connection;
                connection.Initialize(args);
                return connection;
            };
            const auto content = owner.manager->CreateCore(*settings, *settings, makeConnection(id));
            const auto snapshot = owner.manager->TryGetSessionSnapshot(id);
            VERIFY_IS_TRUE(snapshot && !snapshot->independent && snapshot->sessionId == id && snapshot->contentId == content.Id());
            VERIFY_IS_TRUE(snapshot->process.state == TerminalConnection::ConnectionState::NotConnected);
            VERIFY_IS_TRUE(!snapshot->process.root.pid && !snapshot->process.root.hasExitCode);
            VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot({}).has_value());
            VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(next).has_value());

            const auto duplicate = owner.manager->CreateCore(*settings, *settings, makeConnection(id));
            VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(id).has_value());
            duplicate.Close();
            VERIFY_IS_TRUE(owner.manager->TryGetSessionSnapshot(id).has_value());

            // Registration precedes the actual connection swap, even when a
            // profile supplies the original GUID again. Never sample the old root.
            for (const auto target : { id, next })
            {
                const auto replacement = makeConnection(target);
                owner.manager->RestartNativeAgentConnectionTracking(content.Id(), replacement);
                VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(id).has_value());
                VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(next).has_value());
                content.Core().Connection(replacement);
                const auto live = owner.manager->TryGetSessionSnapshot(target);
                VERIFY_IS_TRUE(live && live->contentId == content.Id() && live->sessionId == target);
            }
            VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(id).has_value());
            owner.manager->MarkAgentHelper(content.Id());
            VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(next).has_value());
            content.Close();
            VERIFY_ARE_EQUAL(id, snapshot->sessionId); // Pure values survive removal.
        });
    }

    void HeadlessContentTests::OwnerRetainsFastExit()
    {
        Owner owner;
        Manager::IndependentStart receipt;
        Control::ControlInteractivity borrowed{ nullptr };
        std::optional<Manager::SessionSnapshot> snapshot;
        wil::unique_handle root;
        wil::shared_event exited;
        wil::shared_event closed;
        closed.create();
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(20);
            receipt = owner.manager->StartIndependent(*settings, recipe(L"fast exit"), 120, 40);
            VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
            VERIFY_IS_TRUE(receipt.launch.stage == TerminalConnection::LaunchStage::Ready);
            VERIFY_IS_TRUE(receipt.launch.rootPid != 0);
            VERIFY_ARE_EQUAL(120u, receipt.launch.columns);
            VERIFY_ARE_EQUAL(40u, receipt.launch.rows);
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupCore(receipt.contentId)));
            VERIFY_IS_FALSE(owner.manager->HasKeptSessions());
            VERIFY_IS_FALSE(owner.manager->IsKeptContent(receipt.contentId));
            VERIFY_IS_FALSE(owner.manager->AcceptsAgentSessionEvents(receipt.launch.sessionId));
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent({})));
            const winrt::Windows::Foundation::Collections::ValueSet collision;
            collision.Insert(L"sessionId", winrt::box_value(receipt.launch.sessionId));
            const TerminalConnection::ConptyConnection other;
            other.Initialize(collision);
            VERIFY_THROWS_SPECIFIC(
                owner.manager->CreateCore(*settings, *settings, other),
                wil::ResultException,
                [](const wil::ResultException& e) { return e.GetErrorCode() == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS); });
            VERIFY_IS_FALSE(other.ProcessStarted());
            const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
            VERIFY_IS_TRUE(static_cast<bool>(content));
            const auto conn = content.Core().Connection();
            VERIFY_THROWS(content.Core().Connection(other), winrt::hresult_error);
            VERIFY_IS_TRUE(content.Core().Connection() == conn);
            VERIFY_SUCCEEDED(conn.as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
            exited = finalized(content);
        });
        VERIFY_IS_TRUE(exited.wait(8000));
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 5000));
        VERIFY_THROWS_SPECIFIC(
            owner.manager->CloseIndependent(receipt.launch.sessionId),
            wil::ResultException,
            [](const wil::ResultException& e) { return e.GetErrorCode() == RPC_E_WRONG_THREAD; });
        owner.run([&] {
            borrowed = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
            VERIFY_IS_TRUE(static_cast<bool>(borrowed));
            VERIFY_ARE_EQUAL(receipt.contentId, borrowed.Id());
            borrowed.Closed([closed](auto&&, auto&&) { closed.SetEvent(); });
            VERIFY_IS_TRUE(borrowed.Core().as<Control::IHeadlessControl>()->HeadlessDrainStatus() == TerminalConnection::DrainStatus::Complete);
            snapshot = owner.manager->TryGetSessionSnapshot(receipt.launch.sessionId);
            VERIFY_IS_TRUE(snapshot && snapshot->independent && snapshot->independent->drain == TerminalConnection::DrainStatus::Complete);
            VERIFY_IS_TRUE(snapshot->process.root.hasExitCode && snapshot->process.root.exitCode == 37);
            VERIFY_IS_TRUE(owner.manager->CloseIndependent(receipt.launch.sessionId));
            VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(receipt.launch.sessionId).has_value());
            VERIFY_IS_FALSE(owner.manager->CloseIndependent(receipt.launch.sessionId));
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(receipt.launch.sessionId)));
        });
        VERIFY_IS_TRUE(closed.wait(5000));
        VERIFY_IS_FALSE(receipt.released.wait(0));
        VERIFY_ARE_EQUAL(1u, owner.manager->IndependentCharges().records);
        VERIFY_ARE_EQUAL(12000ull, owner.manager->IndependentCharges().cells);
        borrowed = nullptr;
        VERIFY_IS_TRUE(receipt.released.wait(5000));
        VERIFY_ARE_EQUAL(receipt.launch.rootPid, snapshot->process.root.pid); // A snapshot is not a lifetime pin.
        VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
    }

    void HeadlessContentTests::OwnerClosesDuringOutput()
    {
        _closeDuringCallback(false);
    }

    void HeadlessContentTests::OwnerClosesDuringObserver()
    {
        _closeDuringCallback(true);
    }

    void HeadlessContentTests::_closeDuringCallback(const bool optionalObserver)
    {
        Owner owner;
        Manager::IndependentStart receipt;
        wil::unique_handle root;
        const auto nonce = ::Microsoft::Console::Utils::GuidToPlainString(::Microsoft::Console::Utils::CreateGuid());
        const auto prefix = L"Local\\WT.Grid." + nonce;
        wil::unique_event acknowledged;
        wil::unique_event resume;
        wil::shared_event entered;
        wil::shared_event release;
        wil::shared_event closed;
        wil::shared_event ready;
        const auto timedOut = std::make_shared<std::atomic<bool>>(false);
        acknowledged.create(wil::EventOptions::None, (prefix + L".ack").c_str());
        resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
        entered.create();
        release.create(wil::EventOptions::ManualReset);
        closed.create();
        const auto cleanup = wil::scope_exit([&]() noexcept {
            resume.SetEvent();
            release.SetEvent();
        });
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(20);
            const auto launch = recipe(L"owner fixture");
            const winrt::hstring environment[]{ L"GRID_PROBE=120x40", L"GRID_LITERAL=%SystemRoot%", L"GRID_EMPTY=", L"tmp", winrt::hstring{ L"GRID_OWNER_BARRIER=" + nonce } };
            launch.Insert(L"nativeEnvironment", winrt::Windows::Foundation::PropertyValue::CreateStringArray(environment));
            receipt = owner.manager->StartIndependent(*settings, launch, 120, 40);
            VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
        });
        VERIFY_IS_TRUE(acknowledged.wait(8000));
        owner.run([&] {
            // No content reference escaped the launch. Resolve the live grid
            // through the same manager, using only the fresh session ID.
            const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
            VERIFY_IS_TRUE(static_cast<bool>(content));
            VERIFY_ARE_EQUAL(receipt.contentId, content.Id());
            const auto core = content.Core();
            VERIFY_IS_TRUE(core.Connection().SessionId() == receipt.launch.sessionId);
            VERIFY_IS_TRUE(std::wstring_view{ core.ReadEntireBuffer() }.find(L"ABxyE") != std::wstring_view::npos);
            VERIFY_ARE_EQUAL(0ull, core.SwapChainHandle());
            winrt::com_ptr<Control::IFinalScreen> screen;
            VERIFY_ARE_EQUAL(E_PENDING, owner.manager->GetIndependentFinalScreen(receipt.launch.sessionId, screen.put()));
            VERIFY_ARE_EQUAL(0u, owner.manager->SweepIndependent(16)); // A parked live client is not eligible.
            // Reject the very same connection before constructing an ordinary
            // control. Destruction of a temporary control would close the client.
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            const auto live = core.Connection();
            VERIFY_SUCCEEDED(live.as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
            VERIFY_THROWS_SPECIFIC(
                owner.manager->CreateCore(*settings, *settings, live),
                wil::ResultException,
                [](const wil::ResultException& e) { return e.GetErrorCode() == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS); });
            VERIFY_IS_TRUE(live.State() == TerminalConnection::ConnectionState::Connected);
            content.Closed([closed, timedOut](const winrt::Windows::Foundation::IInspectable& sender, auto&&) {
                const auto retiring = sender.as<Control::ControlInteractivity>();
                const auto drain = retiring.Core().Connection().as<TerminalConnection::IConptyDrain>();
                timedOut->store(drain->TransportEnd() == TerminalConnection::DrainStatus::DeadlineExpired);
                closed.SetEvent();
            });
            if (optionalObserver)
            {
                ready = finalized(content);
                core.VtSequenceReceived([entered, release](auto&&, const winrt::hstring& text) {
                    if (std::wstring_view{ text }.ends_with(L"owner-tail"))
                    {
                        entered.SetEvent();
                        release.wait(20000);
                    }
                });
            }
            else
            {
                core.Connection().TerminalOutput([entered, release](auto&&) {
                    entered.SetEvent();
                    release.wait(20000);
                });
            }
        });
        resume.SetEvent();
        VERIFY_IS_TRUE(entered.wait(5000));
        if (optionalObserver)
        {
            VERIFY_IS_TRUE(ready.wait(5000));
        }
        owner.run([&] {
            if (optionalObserver)
            {
                VERIFY_ARE_EQUAL(1u, owner.manager->SweepIndependent(1));
            }
            else
            {
                VERIFY_IS_TRUE(owner.manager->CloseIndependent(receipt.launch.sessionId));
            }
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(receipt.launch.sessionId)));
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupCore(receipt.contentId)));
        });
        // Raw delivery blocks drain. The optional observer does not, but
        // neither can relinquish the charge while its callback is executing.
        VERIFY_IS_TRUE(closed.wait(9000));
        VERIFY_ARE_EQUAL(!optionalObserver, timedOut->load());
        VERIFY_IS_FALSE(receipt.released.wait(0));
        VERIFY_ARE_EQUAL(12000ull, owner.manager->IndependentCharges().cells);
        release.SetEvent();
        VERIFY_IS_TRUE(receipt.released.wait(5000));
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 5000));
        VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
    }

    void HeadlessContentTests::OwnerRecordLimit()
    {
        Owner owner;
        std::array<Manager::IndependentStart, 16> receipts;
        std::array<wil::unique_handle, 16> roots;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(20);
            const auto launch = recipe(L"fast exit");
            for (size_t i = 0; i < receipts.size(); ++i)
            {
                auto& receipt = receipts[i];
                receipt = owner.manager->StartIndependent(*settings, launch, 120, 40);
                VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
                const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
                VERIFY_SUCCEEDED(content.Core().Connection().as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(roots[i].addressof()));
            }
        });
        // Wait for the fixture processes independently of the owner ledger.
        // Cancellation or a zero charge is not evidence of process exit.
        for (const auto& root : roots)
        {
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 5000));
        }
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(20);
            const auto launch = recipe(L"fast exit");
            VERIFY_THROWS_SPECIFIC(
                owner.manager->StartIndependent(*settings, launch, 120, 40),
                wil::ResultException,
                [](const wil::ResultException& e) { return e.GetErrorCode() == HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA); });
            VERIFY_ARE_EQUAL(16u, owner.manager->IndependentCharges().records);
            VERIFY_ARE_EQUAL(16ull * 12000, owner.manager->IndependentCharges().cells);
            for (const auto& receipt : receipts)
            {
                const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
                VERIFY_IS_TRUE(static_cast<bool>(content));
                VERIFY_ARE_EQUAL(receipt.contentId, content.Id());
                VERIFY_IS_TRUE(owner.manager->CloseIndependent(receipt.launch.sessionId));
            }
        });
        for (const auto& receipt : receipts)
        {
            VERIFY_IS_TRUE(receipt.released.wait(5000));
        }
        VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
    }

    void HeadlessContentTests::OwnerAutomaticExpiry()
    {
        Owner owner{ 1000 }; // Short qualification interval; no explicit sweep or close.
        Manager::IndependentStart receipt;
        wil::shared_event ready;
        wil::shared_event closed;
        closed.create();
        winrt::com_ptr<Control::IFinalScreen> screen;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(20);
            receipt = owner.manager->StartIndependent(*settings, recipe(L"final screen"), 120, 40);
            VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
            const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
            content.Closed([closed](auto&&, auto&&) { closed.SetEvent(); });
            ready = finalized(content);
        });
        VERIFY_IS_TRUE(ready.wait(8000));
        owner.run([&] {
            VERIFY_SUCCEEDED(owner.manager->GetIndependentFinalScreen(receipt.launch.sessionId, screen.put()));
            const auto core = owner.manager->TryLookupIndependent(receipt.launch.sessionId).Core();
            VERIFY_IS_FALSE(core.SendCharEvent(L'\r', 0, {}));
            VERIFY_IS_FALSE(core.SendCharEvent(4, 0, {}));
            VERIFY_THROWS(core.SendInput(L"late"), winrt::hresult_error);
            VERIFY_THROWS(core.ClearBuffer(Control::ClearBufferType::All), winrt::hresult_error);
            VERIFY_THROWS(core.HardResetWithoutErase(), winrt::hresult_error);
        });
        VERIFY_IS_TRUE(closed.wait(5000));
        owner.run([&] {
            winrt::com_ptr<Control::IFinalScreen> late;
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), owner.manager->GetIndependentFinalScreen(receipt.launch.sessionId, late.put()));
            VERIFY_IS_FALSE(owner.manager->CloseIndependent(receipt.launch.sessionId));
        });
        VERIFY_IS_FALSE(receipt.released.wait(0));
        VERIFY_ARE_EQUAL(12000ull, owner.manager->IndependentCharges().cells);
        Control::FinalScreenInfo info;
        VERIFY_SUCCEEDED(screen->GetInfo(&info));
        VERIFY_IS_TRUE(info.sessionId == receipt.launch.sessionId);
        VERIFY_IS_TRUE(info.drain == TerminalConnection::DrainStatus::Complete);
        VERIFY_ARE_EQUAL(120u, info.columns);
        VERIFY_ARE_EQUAL(40u, info.rows);
        VERIFY_ARE_EQUAL(8, info.cursorX);
        VERIFY_ARE_EQUAL(2, info.cursorY);
        uint32_t offsets[121]{};
        uint32_t readable{};
        BOOL wrapped{};
        wil::unique_any<HSTRING, decltype(&::WindowsDeleteString), ::WindowsDeleteString> text;
        VERIFY_SUCCEEDED(screen->ReadRow(2, 121, offsets, &readable, &wrapped, text.addressof()));
        VERIFY_IS_TRUE(std::wstring_view{ WindowsGetStringRawBuffer(text.get(), nullptr) }.starts_with(L"    ABxyE"));
        screen = nullptr;
        VERIFY_IS_TRUE(receipt.released.wait(5000));
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
    }

    void HeadlessContentTests::OwnerPressureOrder()
    {
        Owner owner;
        Manager::IndependentStart records[2];
        for (auto& record : records)
        {
            wil::shared_event ready;
            owner.run([&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                record = owner.manager->StartIndependent(*settings, recipe(L"final screen"), 80, 25);
                VERIFY_ARE_EQUAL(S_OK, record.launch.result);
                ready = finalized(owner.manager->TryLookupIndependent(record.launch.sessionId));
            });
            VERIFY_IS_TRUE(ready.wait(8000));
        }
        owner.run([&] {
            VERIFY_ARE_EQUAL(0u, owner.manager->SweepIndependent());
            VERIFY_ARE_EQUAL(1u, owner.manager->SweepIndependent(1));
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(records[0].launch.sessionId)));
            VERIFY_ARE_EQUAL(records[1].contentId, owner.manager->TryLookupIndependent(records[1].launch.sessionId).Id());
            VERIFY_ARE_EQUAL(1u, owner.manager->SweepIndependent(16));
            VERIFY_ARE_EQUAL(0u, owner.manager->SweepIndependent(16));
        });
        for (const auto& record : records)
        {
            VERIFY_IS_TRUE(record.released.wait(5000));
        }
    }

    void HeadlessContentTests::OwnerResourceStress()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:2:00")
        END_TEST_METHOD_PROPERTIES()
        _resourceStress(8);
    }

    void HeadlessContentTests::OwnerResourceSoak()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:10:00")
        END_TEST_METHOD_PROPERTIES()
        _resourceStress(128);
    }

    void HeadlessContentTests::_resourceStress(const int cycles)
    {
        Owner owner;
        ResourceSample warm{};
        sampleResources(L"baseline", 0);
        for (int cycle = 1; cycle <= cycles; ++cycle)
        {
            const bool fill = cycle > 2;
            // Eight records fill the cell ledger before reaching the record
            // limit: 8 * 512 * (3584 + 2 * 256) = 16,777,216 cells.
            {
                std::array<Manager::IndependentStart, 8> records;
                std::array<wil::shared_event, 8> ready;
                std::array<wil::unique_handle, 8> roots;
                owner.run([&] {
                    const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                    settings->HistorySize(3584);
                    const auto launch = recipe(fill ? L"fill history" : L"final screen");
                    for (size_t i = 0; i < records.size(); ++i)
                    {
                        auto& record = records[i];
                        record = owner.manager->StartIndependent(*settings, launch, 512, 256);
                        VERIFY_ARE_EQUAL(S_OK, record.launch.result);
                        const auto content = owner.manager->TryLookupIndependent(record.launch.sessionId);
                        ready[i] = finalized(content);
                        VERIFY_SUCCEEDED(content.Core().Connection().as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(roots[i].addressof()));
                    }
                    VERIFY_THROWS_SPECIFIC(
                        owner.manager->StartIndependent(*settings, launch, 1, 1),
                        wil::ResultException,
                        [](const wil::ResultException& e) { return e.GetErrorCode() == HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA); });
                });
                for (size_t i = 0; i < records.size(); ++i)
                {
                    VERIFY_IS_TRUE(ready[i].wait(15000));
                    VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(roots[i].get(), 5000));
                    DWORD exitCode{};
                    VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(roots[i].get(), &exitCode));
                    VERIFY_ARE_EQUAL(0u, exitCode);
                    roots[i].reset();
                }
                VERIFY_ARE_EQUAL(8u, owner.manager->IndependentCharges().records);
                VERIFY_ARE_EQUAL(16777216ull, owner.manager->IndependentCharges().cells);
                owner.run([&] {
                    for (const auto& record : records)
                    {
                        winrt::com_ptr<Control::IFinalScreen> screen;
                        VERIFY_SUCCEEDED(owner.manager->GetIndependentFinalScreen(record.launch.sessionId, screen.put()));
                        Control::FinalScreenInfo info;
                        VERIFY_SUCCEEDED(screen->GetInfo(&info));
                        VERIFY_IS_TRUE(info.drain == TerminalConnection::DrainStatus::Complete);
                        if (fill)
                        {
                            VERIFY_ARE_EQUAL(6, info.cursorX);
                            VERIFY_ARE_EQUAL(255, info.cursorY);
                            uint32_t offsets[513]{};
                            uint32_t readable{};
                            BOOL wrapped{};
                            wil::unique_any<HSTRING, decltype(&::WindowsDeleteString), ::WindowsDeleteString> text;
                            VERIFY_SUCCEEDED(screen->ReadRow(255, 513, offsets, &readable, &wrapped, text.addressof()));
                            VERIFY_IS_TRUE(std::wstring_view{ WindowsGetStringRawBuffer(text.get(), nullptr) }.starts_with(L"END-42"));
                        }
                    }
                    sampleResources(fill ? L"filled" : L"sparse", cycle);
                    VERIFY_ARE_EQUAL(8u, owner.manager->SweepIndependent(8));
                });
                for (const auto& record : records)
                {
                    VERIFY_IS_TRUE(record.released.wait(8000));
                }
            }
            VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
            VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
            const auto released = sampleResources(L"released", cycle);
            if (cycle >= 17 && cycle <= 32)
            {
                warm.privateBytes = std::max(warm.privateBytes, released.privateBytes);
                warm.handles = std::max(warm.handles, released.handles);
                warm.threads = std::max(warm.threads, released.threads);
            }
            else if (cycle > 32)
            {
                // Regression tripwires for sustained growth, not product budgets.
                VERIFY_IS_TRUE(released.privateBytes <= warm.privateBytes + 16 * 1024 * 1024);
                VERIFY_IS_TRUE(released.handles <= warm.handles + 32);
                VERIFY_IS_TRUE(released.threads <= warm.threads + 8);
            }
            if (cycles > 32 && (cycle == 8 || cycle == cycles))
            {
                // A cold host has not activated the WinRT components. Compare
                // matched idle windows on the same dispatcher after warm-up
                // and after another 120 cycles. Do not force a pool trim.
                Sleep(15000);
                sampleResources(L"idle15", cycle);
                Sleep(45000);
                sampleResources(L"idle60", cycle);
                Sleep(60000);
                sampleResources(L"idle120", cycle);
                VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
                VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
            }
        }
    }

    void HeadlessContentTests::OwnerReaderFailure()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
        END_TEST_METHOD_PROPERTIES()
        using namespace TerminalConnection;
        constexpr auto failure = HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES);
        const auto log = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path() / L"reader-starts.txt";
        std::filesystem::remove(log);

        // The child records its own WT_SESSION and PID before the injected
        // failure. This oracle is independent of both the pipe and the owner.
        Owner owner;
        Manager::IndependentStart failed;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            failed = owner.manager->StartIndependent(*settings, recipe(L"reader failure"), 120, 40);
            VERIFY_ARE_EQUAL(failure, failed.launch.result);
            VERIFY_ARE_EQUAL(0ull, failed.contentId);
            VERIFY_IS_TRUE(failed.launch.rootPid != 0);
            VERIFY_ARE_EQUAL(120u, failed.launch.columns);
            VERIFY_ARE_EQUAL(40u, failed.launch.rows);
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(failed.launch.sessionId)));
            VERIFY_IS_FALSE(owner.manager->CloseIndependent(failed.launch.sessionId));
            winrt::com_ptr<Control::IFinalScreen> screen;
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), owner.manager->GetIndependentFinalScreen(failed.launch.sessionId, screen.put()));
        });
        VERIFY_IS_TRUE(failed.released.wait(5000));
        VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
        std::wifstream starts{ log };
        std::wstring session;
        DWORD pid{};
        VERIFY_IS_TRUE(static_cast<bool>(starts >> session >> pid));
        VERIFY_ARE_EQUAL(::Microsoft::Console::Utils::GuidToPlainString(failed.launch.sessionId), session);
        VERIFY_ARE_EQUAL(failed.launch.rootPid, pid);
        VERIFY_IS_FALSE(static_cast<bool>(starts >> session));
        VERIFY_IS_TRUE(failed.launch.stage == LaunchStage::StartingReader);

        // Exercise the connection directly as well: no second Start, no
        // success banner and no loss of process evidence at Close.
        const ConptyConnection connection;
        connection.Initialize(recipe(L"fast exit"));
        const auto evidence = connection.as<IConptyLaunch>();
        bool output = false;
        const auto token = connection.TerminalOutput(winrt::auto_revoke, [&](auto&&) { output = true; });
        VERIFY_THROWS_SPECIFIC(connection.Start(), winrt::hresult_error, [](const winrt::hresult_error& e) { return e.code() == failure; });
        VERIFY_IS_TRUE(connection.ProcessStarted());
        VERIFY_IS_TRUE(connection.State() == ConnectionState::Failed);
        VERIFY_IS_TRUE(connection.as<IConptyDrain>()->TransportEnd() == DrainStatus::LaunchFailed);
        wil::unique_handle root;
        VERIFY_SUCCEEDED(evidence->DuplicateRootProcess(root.addressof()));
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 5000));
        DWORD code{};
        VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
        VERIFY_ARE_EQUAL(37u, code);
        VERIFY_THROWS_SPECIFIC(connection.Start(), winrt::hresult_error, [](const winrt::hresult_error& e) { return e.code() == E_ILLEGAL_METHOD_CALL; });
        connection.Close();
        LaunchEvidence facts;
        VERIFY_SUCCEEDED(evidence->GetLaunchEvidence(&facts));
        VERIFY_ARE_EQUAL(failure, facts.result);
        VERIFY_IS_TRUE(facts.stage == LaunchStage::StartingReader);
        VERIFY_ARE_EQUAL(GetProcessId(root.get()), facts.rootPid);
        VERIFY_IS_TRUE(facts.sessionId == connection.SessionId());
        VERIFY_IS_FALSE(output);
    }

    void HeadlessContentTests::OwnerQuitBarrier()
    {
        Owner owner;
        const auto host = owner.manager.try_as<::Microsoft::Terminal::IIndependentHost>();
        VERIFY_IS_TRUE(static_cast<bool>(host));
        VERIFY_ARE_EQUAL(RPC_E_WRONG_THREAD, host->TryCommitQuit());
        Manager::IndependentStart first;
        Manager::IndependentStart second;
        wil::shared_event ready;
        Control::ControlInteractivity borrowed{ nullptr };
        const auto start = [&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            return owner.manager->StartIndependent(*settings, recipe(L"fast exit"), 120, 40);
        };
        owner.run([&] {
            VERIFY_ARE_EQUAL(S_FALSE, host->HasIndependentLifetime());
            first = start();
            VERIFY_ARE_EQUAL(S_OK, first.launch.result);
            VERIFY_ARE_EQUAL(S_OK, host->HasIndependentLifetime());
            VERIFY_ARE_EQUAL(S_FALSE, host->TryCommitQuit());
            VERIFY_ARE_EQUAL(S_OK, host->BeginQuit());
            VERIFY_ARE_EQUAL(S_FALSE, host->BeginQuit());
            VERIFY_THROWS(start(), wil::ResultException);
            VERIFY_ARE_EQUAL(S_OK, host->FinishQuit(FALSE));
            VERIFY_ARE_EQUAL(first.contentId, owner.manager->TryLookupIndependent(first.launch.sessionId).Id());
            VERIFY_IS_TRUE(owner.manager->IndependentSessions() == std::vector{ first.launch.sessionId });
            ready = finalized(owner.manager->TryLookupIndependent(first.launch.sessionId));
        });
        VERIFY_IS_TRUE(ready.wait(8000));
        owner.run([&] { VERIFY_IS_TRUE(owner.manager->CloseIndependent(first.launch.sessionId)); });
        VERIFY_IS_TRUE(first.released.wait(5000));
        owner.run([&] {
            // A worker has refunded A. Before the dispatcher handles that
            // notice, B can reserve a new lifetime. Recheck the live ledger.
            second = start();
            VERIFY_ARE_EQUAL(S_OK, second.launch.result);
            VERIFY_ARE_EQUAL(S_FALSE, host->TryCommitQuit());
            borrowed = owner.manager->TryLookupIndependent(second.launch.sessionId);
            ready = finalized(borrowed);
        });
        VERIFY_IS_TRUE(ready.wait(8000));
        owner.run([&] {
            VERIFY_ARE_EQUAL(S_OK, host->BeginQuit());
            VERIFY_ARE_EQUAL(S_OK, host->FinishQuit(TRUE));
            VERIFY_FAILED(host->FinishQuit(FALSE));
            VERIFY_IS_TRUE(owner.manager->IndependentSessions().empty());
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(second.launch.sessionId)));
            VERIFY_ARE_EQUAL(S_FALSE, host->TryCommitQuit());
            VERIFY_THROWS(start(), wil::ResultException);
        });
        borrowed = nullptr;
        VERIFY_IS_TRUE(second.released.wait(5000));
        owner.run([&] {
            VERIFY_ARE_EQUAL(S_OK, host->TryCommitQuit());
            VERIFY_THROWS(start(), wil::ResultException);
            VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
        });

        Owner idle;
        idle.run([&] {
            const auto other = idle.manager.as<::Microsoft::Terminal::IIndependentHost>();
            VERIFY_ARE_EQUAL(S_OK, other->BeginQuit());
            VERIFY_ARE_EQUAL(S_FALSE, other->TryCommitQuit());
            VERIFY_ARE_EQUAL(S_OK, other->FinishQuit(FALSE));
            VERIFY_ARE_EQUAL(S_OK, other->TryCommitQuit());
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            VERIFY_THROWS(idle.manager->StartIndependent(*settings, recipe(L"fast exit"), 120, 40), wil::ResultException);
        });
    }

    void HeadlessContentTests::OwnerResizeReservations()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:2:00")
        END_TEST_METHOD_PROPERTIES()
        for (const auto cancel : { false, true })
        {
            Owner owner;
            const auto nonce = ::Microsoft::Console::Utils::GuidToPlainString(::Microsoft::Console::Utils::CreateGuid());
            const auto prefix = L"Local\\WT.Grid." + nonce;
            wil::unique_event ack;
            wil::unique_event resume;
            ack.create(wil::EventOptions::None, (prefix + L".ack").c_str());
            resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
            Manager::IndependentStart first;
            Manager::IndependentStart second;
            wil::unique_handle root;
            wil::shared_event ready;
            winrt::com_ptr<Control::IHeadlessResize> grid;
            const auto cleanup = wil::scope_exit([&]() noexcept {
                resume.SetEvent();
                try
                {
                    owner.run([&] {
                        owner.manager->CloseIndependent(first.launch.sessionId);
                        owner.manager->CloseIndependent(second.launch.sessionId);
                    });
                }
                CATCH_LOG();
                if (root)
                {
                    WaitForSingleObject(root.get(), 5000);
                }
            });
            owner.run([&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                settings->HistorySize(10000);
                const auto launch = recipe(L"resize fixture");
                const winrt::hstring environment[]{ winrt::hstring{ L"GRID_OWNER_BARRIER=" + nonce } };
                launch.Insert(L"nativeEnvironment", winrt::Windows::Foundation::PropertyValue::CreateStringArray(environment));
                first = owner.manager->StartIndependent(*settings, launch, 1000, 40);
                VERIFY_ARE_EQUAL(S_OK, first.launch.result);
                const auto content = owner.manager->TryLookupIndependent(first.launch.sessionId);
                const auto core = content.Core();
                ready = finalized(content);
                VERIFY_SUCCEEDED(core.Connection().as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
                grid = core.try_as<Control::IHeadlessResize>();
            });
            VERIFY_IS_TRUE(static_cast<bool>(grid));
            const auto waitForClient = [&](const bool measure = false) {
                const HANDLE waits[]{ ack.get(), root.get() };
                const auto start = GetTickCount64();
                ResourceSample peak{};
                uint32_t count = 0;
                DWORD result;
                while ((result = WaitForMultipleObjects(2, waits, FALSE, measure ? 1 : 15000)) == WAIT_TIMEOUT && measure && GetTickCount64() - start < 15000)
                {
                    // Sampling never unlocks the barrier. Only the client's
                    // next CPR proves the reader has completed the main reflow.
                    const auto sample = sampleResources(nullptr, 0);
                    peak.privateBytes = std::max(peak.privateBytes, sample.privateBytes);
                    peak.workingSet = std::max(peak.workingSet, sample.workingSet);
                    peak.handles = std::max(peak.handles, sample.handles);
                    peak.threads = std::max(peak.threads, sample.threads);
                    ++count;
                }
                VERIFY_ARE_EQUAL(WAIT_OBJECT_0, result);
                if (measure)
                {
                    const auto log = fmt::format(L"ReflowInterval samples={} private={} workingSet={} handles={} threads={}", count, peak.privateBytes, peak.workingSet, peak.handles, peak.threads);
                    WEX::Logging::Log::Comment(log.c_str());
                }
            };
            waitForClient(); // The native client received its CPR after entering alt.
            VERIFY_ARE_EQUAL(10080000ull, owner.manager->IndependentCharges().cells);
            const auto initialRows = owner.manager->IndependentCharges().rowBytes;
            VERIFY_IS_TRUE(initialRows >= 10040ull * 1500 * sizeof(wchar_t));
            sampleResources(L"alt", cancel);
            VERIFY_ARE_EQUAL(S_FALSE, grid->ResizeGrid(1000, 40));
            VERIFY_ARE_EQUAL(E_INVALIDARG, grid->ResizeGrid(80, 22768));
            VERIFY_ARE_EQUAL(E_INVALIDARG, grid->ResizeGrid(UINT32_MAX, 1));
            const auto resizeAlt = [&](const uint32_t width) {
                VERIFY_ARE_EQUAL(S_OK, grid->ResizeGrid(width, 40));
                resume.SetEvent();
                waitForClient();
                VERIFY_ARE_EQUAL(10040000ull + width * 10080ull, owner.manager->IndependentCharges().cells);
            };
            resizeAlt(100);
            constexpr auto quota = HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            const auto competitor = [&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                settings->HistorySize(10000);
                return owner.manager->StartIndependent(*settings, recipe(L"fast exit"), 1000, 40);
            };
            owner.run([&] {
                VERIFY_THROWS_SPECIFIC(competitor(), wil::ResultException, [](const wil::ResultException& e) { return e.GetErrorCode() == quota; });
            });
            VERIFY_ARE_EQUAL(11048000ull, owner.manager->IndependentCharges().cells);
            VERIFY_ARE_EQUAL(11088000ull, owner.manager->IndependentCharges().peakCells);
            VERIFY_ARE_EQUAL(initialRows, owner.manager->IndependentCharges().rowBytes);
            sampleResources(L"pending", cancel);
            if (!cancel)
            {
                resizeAlt(500);
                resizeAlt(600); // Fits only if the superseded promise is exchanged.
                VERIFY_ARE_EQUAL(quota, grid->ResizeGrid(700, 40));
                VERIFY_ARE_EQUAL(16088000ull, owner.manager->IndependentCharges().cells);
                VERIFY_ARE_EQUAL(16108000ull, owner.manager->IndependentCharges().peakCells);
                sampleResources(L"superseded", cancel);
                resizeAlt(100);
                resume.SetEvent(); // Exit alt and reflow the old primary.
                waitForClient(true);
                VERIFY_ARE_EQUAL(1008000ull, owner.manager->IndependentCharges().cells);
                const auto reflow = owner.manager->IndependentCharges();
                VERIFY_IS_TRUE(reflow.rowBytes < initialRows && reflow.peakRowBytes > initialRows);
                WEX::Logging::Log::Comment(fmt::format(L"RowStorage before={} reflowed={} peak={}", initialRows, reflow.rowBytes, reflow.peakRowBytes).c_str());
                sampleResources(L"reflowed", cancel);
                owner.run([&] {
                    const auto core = owner.manager->TryLookupIndependent(first.launch.sessionId).Core();
                    const auto marker = L"ROW-42:e" + std::wstring(32, L'\u0301') + L"\u4e2dlink";
                    VERIFY_IS_TRUE(std::wstring_view{ core.ReadBufferTail(4, 4096) }.find(marker) != std::wstring_view::npos);
                });
                wil::shared_event otherReady;
                owner.run([&] {
                    second = competitor();
                    VERIFY_ARE_EQUAL(S_OK, second.launch.result);
                    otherReady = finalized(owner.manager->TryLookupIndependent(second.launch.sessionId));
                });
                VERIFY_IS_TRUE(otherReady.wait(8000));
                VERIFY_ARE_EQUAL(11088000ull, owner.manager->IndependentCharges().cells);
                VERIFY_ARE_EQUAL(quota, grid->ResizeGrid(1000, 40));
                VERIFY_ARE_EQUAL(11088000ull, owner.manager->IndependentCharges().cells);
                sampleResources(L"deniedGrowth", cancel);
                owner.run([&] { VERIFY_IS_TRUE(owner.manager->CloseIndependent(second.launch.sessionId)); });
                VERIFY_IS_TRUE(second.released.wait(8000));
                VERIFY_ARE_EQUAL(S_OK, grid->ResizeGrid(1000, 40));
                VERIFY_ARE_EQUAL(10080000ull, owner.manager->IndependentCharges().cells);
                resume.SetEvent();
                VERIFY_IS_TRUE(ready.wait(15000));
                VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 5000));
                DWORD code{};
                VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
                VERIFY_ARE_EQUAL(0u, code);
                VERIFY_ARE_EQUAL(RO_E_CLOSED, grid->ResizeGrid(200, 40));
                owner.run([&] {
                    winrt::com_ptr<Control::IFinalScreen> screen;
                    VERIFY_SUCCEEDED(owner.manager->GetIndependentFinalScreen(first.launch.sessionId, screen.put()));
                    Control::FinalScreenInfo info;
                    VERIFY_SUCCEEDED(screen->GetInfo(&info));
                    VERIFY_ARE_EQUAL(1000u, info.columns);
                    VERIFY_IS_TRUE(info.primary && info.sessionId == first.launch.sessionId && info.drain == TerminalConnection::DrainStatus::Complete);
                    uint32_t offsets[1001]{};
                    uint32_t readable{};
                    BOOL wrapped{};
                    wil::unique_any<HSTRING, decltype(&::WindowsDeleteString), ::WindowsDeleteString> text;
                    VERIFY_SUCCEEDED(screen->ReadRow(0, 1001, offsets, &readable, &wrapped, text.addressof()));
                    VERIFY_IS_TRUE(std::wstring_view{ WindowsGetStringRawBuffer(text.get(), nullptr) }.starts_with(L"RESIZED-42"));
                });
            }
            owner.run([&] { VERIFY_IS_TRUE(owner.manager->CloseIndependent(first.launch.sessionId)); });
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 8000));
            VERIFY_IS_FALSE(first.released.wait(0));
            VERIFY_ARE_EQUAL(cancel ? 11048000ull : 10080000ull, owner.manager->IndependentCharges().cells);
            grid = nullptr;
            VERIFY_IS_TRUE(first.released.wait(8000));
            VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
            VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
            VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().rowBytes);
            sampleResources(L"resizeReleased", cancel);
        }
    }

    void HeadlessContentTests::IconRegistrationFailure()
    {
        ::Microsoft::Terminal::NotificationIconRegistration icon;
        std::vector<DWORD> calls;
        DWORD fail = NIM_ADD;
        const auto notify = [&](DWORD operation) {
            calls.push_back(operation);
            return operation != fail;
        };
        VERIFY_IS_FALSE(icon.Update(true, notify));
        VERIFY_IS_FALSE(icon.Registered());
        VERIFY_IS_TRUE(calls == std::vector<DWORD>{ NIM_ADD });
        calls.clear();
        fail = NIM_SETVERSION;
        VERIFY_IS_FALSE(icon.Update(true, notify));
        VERIFY_IS_FALSE(icon.Registered());
        VERIFY_IS_TRUE((calls == std::vector<DWORD>{ NIM_ADD, NIM_SETVERSION, NIM_DELETE }));
        calls.clear();
        fail = MAXDWORD;
        VERIFY_IS_FALSE(icon.Update(true, notify));
        VERIFY_IS_TRUE(icon.Registered());
        VERIFY_IS_FALSE(icon.Update(true, notify));
        VERIFY_IS_TRUE((calls == std::vector<DWORD>{ NIM_ADD, NIM_SETVERSION }));
        icon.TaskbarCreated();
        VERIFY_IS_FALSE(icon.Registered());
        calls.clear();
        fail = NIM_ADD;
        VERIFY_IS_FALSE(icon.Update(true, notify));
        VERIFY_IS_FALSE(icon.Registered());
        // A failed re-add does not cancel the need to recall hidden windows
        // if the user subsequently disables the tray preference.
        VERIFY_IS_TRUE(icon.Update(false, notify));
        VERIFY_IS_FALSE(icon.Update(false, notify));
        VERIFY_IS_TRUE(calls == std::vector<DWORD>{ NIM_ADD });
        fail = MAXDWORD;
        VERIFY_IS_FALSE(icon.Update(true, notify));
        VERIFY_IS_TRUE(icon.Registered());
        VERIFY_IS_TRUE(icon.Update(false, notify));
        VERIFY_IS_FALSE(icon.Registered());
        VERIFY_ARE_EQUAL(static_cast<DWORD>(NIM_DELETE), calls.back());
    }

    void HeadlessContentTests::OwnerRecoveryAdmission()
    {
        struct Route : winrt::implements<Route, ::Microsoft::Terminal::IIndependentRoute>
        {
            int allowedChecks{};
            HRESULT STDMETHODCALLTYPE CheckRoute() noexcept override
            {
                return allowedChecks-- > 0 ? S_OK : S_FALSE;
            }
        };
        Owner owner;
        const auto route = winrt::make_self<Route>();
        const auto host = owner.manager.as<::Microsoft::Terminal::IIndependentHost>();
        VERIFY_ARE_EQUAL(RPC_E_WRONG_THREAD, host->EnablePreview(route.get()));
#ifdef _DEBUG
        Manager::IndependentStart denied;
        Manager::IndependentStart live;
        wil::shared_event ready;
        owner.run([&] {
            VERIFY_ARE_EQUAL(E_POINTER, host->EnablePreview(nullptr));
            VERIFY_SUCCEEDED(host->EnablePreview(route.get()));
            VERIFY_FAILED(host->EnablePreview(route.get()));
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            const auto start = [&] { return owner.manager->StartIndependent(*settings, recipe(L"fast exit"), 120, 40); };
            VERIFY_THROWS_SPECIFIC(start(), wil::ResultException, [](const wil::ResultException& e) { return e.GetErrorCode() == HRESULT_FROM_WIN32(ERROR_NOT_READY); });
            VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
            VERIFY_ARE_EQUAL(S_FALSE, host->NeedsRecoveryWindow());
            route->allowedChecks = 1; // Pass admission, lose the route before process handoff.
            denied = start();
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_READY), denied.launch.result);
            VERIFY_ARE_EQUAL(0u, denied.launch.rootPid);
            VERIFY_ARE_EQUAL(0ull, denied.contentId);
            VERIFY_IS_TRUE(owner.manager->IndependentSessions().empty());
            VERIFY_ARE_EQUAL(S_FALSE, host->NeedsRecoveryWindow());
        });
        VERIFY_IS_TRUE(denied.released.wait(5000));
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            route->allowedChecks = 2;
            live = owner.manager->StartIndependent(*settings, recipe(L"fast exit"), 120, 40);
            VERIFY_ARE_EQUAL(S_OK, live.launch.result);
            ready = finalized(owner.manager->TryLookupIndependent(live.launch.sessionId));
        });
        VERIFY_IS_TRUE(ready.wait(8000));
        owner.run([&] {
            VERIFY_ARE_EQUAL(S_OK, host->NeedsRecoveryWindow());
            VERIFY_ARE_EQUAL(S_OK, host->BeginQuit());
            VERIFY_ARE_EQUAL(S_FALSE, host->NeedsRecoveryWindow());
            VERIFY_ARE_EQUAL(S_OK, host->FinishQuit(FALSE));
            VERIFY_ARE_EQUAL(S_OK, host->NeedsRecoveryWindow());
            route->allowedChecks = 1;
            VERIFY_ARE_EQUAL(S_FALSE, host->NeedsRecoveryWindow());
            VERIFY_ARE_EQUAL(live.contentId, owner.manager->TryLookupIndependent(live.launch.sessionId).Id());
            VERIFY_IS_TRUE(owner.manager->CloseIndependent(live.launch.sessionId));
            VERIFY_ARE_EQUAL(S_FALSE, host->NeedsRecoveryWindow());
        });
        VERIFY_IS_TRUE(live.released.wait(5000));
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
#else
        owner.run([&] { VERIFY_ARE_EQUAL(E_NOTIMPL, host->EnablePreview(route.get())); });
#endif
    }

    void HeadlessContentTests::OwnerSequenceBudget()
    {
        using TerminalConnection::DrainStatus;
        Owner owner;
        for (const auto expected : { DrainStatus::SequenceLimitExceeded, DrainStatus::HyperlinkLimitExceeded, DrainStatus::Complete })
        {
            const auto role = expected == DrainStatus::SequenceLimitExceeded  ? L"sequence overflow" :
                              expected == DrainStatus::HyperlinkLimitExceeded ? L"link overflow" :
                                                                                L"sequence boundary";
            Manager::IndependentStart receipt;
            wil::shared_event ready;
            wil::unique_handle root;
            owner.run([&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                settings->HistorySize(20);
                receipt = owner.manager->StartIndependent(*settings, recipe(role), 120, 40);
                VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
                const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
                ready = finalized(content);
                VERIFY_SUCCEEDED(content.Core().Connection().as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
            });
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 15000));
            DWORD code{};
            VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
            VERIFY_ARE_EQUAL(0u, code);
            VERIFY_IS_TRUE(ready.wait(8000));
            owner.run([&] {
                const auto core = owner.manager->TryLookupIndependent(receipt.launch.sessionId).Core();
                const auto grid = core.as<Control::IHeadlessControl>();
                VERIFY_IS_TRUE(core.Connection().as<TerminalConnection::IConptyDrain>()->TransportEnd() == DrainStatus::TransportEof);
                VERIFY_IS_TRUE(grid->HeadlessDrainStatus() == expected);
                winrt::com_ptr<Control::IFinalScreen> screen;
                const auto result = owner.manager->GetIndependentFinalScreen(receipt.launch.sessionId, screen.put());
                if (expected != DrainStatus::Complete)
                {
                    VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NO_DATA), result);
                    VERIFY_IS_FALSE(static_cast<bool>(screen));
                    VERIFY_IS_TRUE(std::wstring_view{ core.ReadBufferTail(1, 120) }.starts_with(L"BEFORE"));
                }
                else
                {
                    VERIFY_SUCCEEDED(result);
                    uint32_t offsets[121]{};
                    uint32_t readable{};
                    BOOL wrapped{};
                    wil::unique_any<HSTRING, decltype(&::WindowsDeleteString), ::WindowsDeleteString> text;
                    VERIFY_SUCCEEDED(screen->ReadRow(0, 121, offsets, &readable, &wrapped, text.addressof()));
                    VERIFY_IS_TRUE(std::wstring_view{ WindowsGetStringRawBuffer(text.get(), nullptr) }.starts_with(L"AFTER"));
                }
                VERIFY_ARE_EQUAL(12000ull, owner.manager->IndependentCharges().cells);
                VERIFY_IS_TRUE(owner.manager->CloseIndependent(receipt.launch.sessionId));
            });
            VERIFY_IS_TRUE(receipt.released.wait(8000));
            VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
        }
    }

    void HeadlessContentTests::OwnerPageBudget()
    {
        using TerminalConnection::DrainStatus;
        Owner owner;
        Manager::IndependentStart pressure;
        wil::shared_event sealed;
        owner.run([&] {
            // A retained, completed terminal leaves room for one 120 x 40
            // backing store in addition to the second terminal's base charge.
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(32223);
            pressure = owner.manager->StartIndependent(*settings, recipe(L"fast exit"), 512, 256);
            VERIFY_ARE_EQUAL(S_OK, pressure.launch.result);
            sealed = finalized(owner.manager->TryLookupIndependent(pressure.launch.sessionId));
        });
        VERIFY_IS_TRUE(sealed.wait(8000));
        constexpr uint64_t retained = 512ull * (32223 + 2 * 256);
        VERIFY_ARE_EQUAL(retained, owner.manager->IndependentCharges().cells);
        for (const auto constrained : { true, false })
        {
            Manager::IndependentStart receipt;
            wil::unique_handle root;
            wil::shared_event ready;
            winrt::com_ptr<Control::IHeadlessControl> grid;
            owner.run([&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                settings->HistorySize(20);
                receipt = owner.manager->StartIndependent(*settings, recipe(L"page switch"), 120, 40);
                VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
                const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
                grid = content.Core().as<Control::IHeadlessControl>();
                ready = finalized(content);
                VERIFY_SUCCEEDED(content.Core().Connection().as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
            });
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 15000));
            DWORD code{};
            VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
            VERIFY_ARE_EQUAL(0u, code);
            VERIFY_IS_TRUE(ready.wait(8000));
            const auto others = constrained ? retained : 0ull;
            const auto expected = constrained ? 16800ull : 21600ull;
            owner.run([&] {
                const auto core = owner.manager->TryLookupIndependent(receipt.launch.sessionId).Core();
                VERIFY_IS_TRUE(core.Connection().as<TerminalConnection::IConptyDrain>()->TransportEnd() == DrainStatus::TransportEof);
                VERIFY_IS_TRUE(grid->HeadlessDrainStatus() == (constrained ? DrainStatus::PageStorageFailed : DrainStatus::Complete));
                VERIFY_IS_TRUE(std::wstring_view{ core.ReadBufferTail(1, 120) }.starts_with(constrained ? L"BEFORE" : L"AFTER"));
                winrt::com_ptr<Control::IFinalScreen> screen;
                VERIFY_ARE_EQUAL(constrained ? HRESULT_FROM_WIN32(ERROR_NO_DATA) : S_OK, grid->GetFinalScreen(screen.put()));
                VERIFY_ARE_EQUAL(others + expected, owner.manager->IndependentCharges().cells);
                VERIFY_IS_TRUE(owner.manager->CloseIndependent(receipt.launch.sessionId));
            });
            VERIFY_IS_FALSE(receipt.released.wait(0));
            VERIFY_ARE_EQUAL(others + expected, owner.manager->IndependentCharges().cells);
            grid = nullptr;
            VERIFY_IS_TRUE(receipt.released.wait(8000));
            VERIFY_ARE_EQUAL(others, owner.manager->IndependentCharges().cells);
            if (constrained)
            {
                owner.run([&] { VERIFY_IS_TRUE(owner.manager->CloseIndependent(pressure.launch.sessionId)); });
                VERIFY_IS_TRUE(pressure.released.wait(8000));
            }
        }
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
        VERIFY_ARE_EQUAL(retained + 16800ull, owner.manager->IndependentCharges().peakCells);
    }

    void HeadlessContentTests::OwnerImageBudget()
    {
        using TerminalConnection::DrainStatus;
        Owner owner;
        const auto launch = [&](const bool oversized, const bool refused) {
            Manager::IndependentStart receipt;
            wil::unique_handle root;
            wil::shared_event ready;
            owner.run([&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                settings->HistorySize(0);
                receipt = owner.manager->StartIndependent(*settings, recipe(oversized ? L"image overflow" : L"retain image"), 128, oversized ? 128 : 96);
                VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
                const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
                ready = finalized(content);
                VERIFY_SUCCEEDED(content.Core().Connection().as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
            });
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 15000));
            DWORD code{};
            VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
            VERIFY_ARE_EQUAL(0u, code);
            VERIFY_IS_TRUE(ready.wait(10000));
            owner.run([&] {
                const auto core = owner.manager->TryLookupIndependent(receipt.launch.sessionId).Core();
                const auto grid = core.as<Control::IHeadlessControl>();
                VERIFY_IS_TRUE(core.Connection().as<TerminalConnection::IConptyDrain>()->TransportEnd() == DrainStatus::TransportEof);
                VERIFY_IS_TRUE(grid->HeadlessDrainStatus() == (refused ? DrainStatus::ImageStorageFailed : DrainStatus::Complete));
                VERIFY_IS_TRUE(std::wstring_view{ core.ReadBufferTail(1, 128) }.starts_with(refused ? L"BEFORE" : L"AFTER!"));
                winrt::com_ptr<Control::IFinalScreen> screen;
                VERIFY_ARE_EQUAL(refused ? HRESULT_FROM_WIN32(ERROR_NO_DATA) : S_OK, grid->GetFinalScreen(screen.put()));
            });
            return receipt;
        };
        const auto close = [&](const Manager::IndependentStart& receipt) {
            owner.run([&] { VERIFY_IS_TRUE(owner.manager->CloseIndependent(receipt.launch.sessionId)); });
            VERIFY_IS_TRUE(receipt.released.wait(8000));
        };
        constexpr uint64_t row = 128 * 10 * 20 * 4;
        constexpr uint64_t retained = row * 96;
        sampleResources(L"beforeImages", 0);
        const auto large = launch(true, true);
        VERIFY_ARE_EQUAL(row * 99, owner.manager->IndependentCharges().imageBytes);
        close(large);
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().imageBytes);
        std::vector<Manager::IndependentStart> held;
        for (size_t i = 1; i <= 6; ++i)
        {
            held.push_back(launch(false, false));
            VERIFY_ARE_EQUAL(retained * i, owner.manager->IndependentCharges().imageBytes);
        }
        // The seventh copy fits per terminal, but only 31 RGB rows fit next
        // to the six retained images and the in-progress indexed raster.
        sampleResources(L"retainedImages", 6);
        const auto seventh = launch(false, true);
        sampleResources(L"refusedImage", 7);
        VERIFY_ARE_EQUAL(6 * retained + 31 * row, owner.manager->IndependentCharges().imageBytes);
        VERIFY_ARE_EQUAL(6 * retained + 31 * row + retained / 2, owner.manager->IndependentCharges().peakImageBytes);
        close(seventh);
        winrt::com_ptr<Control::IHeadlessControl> borrowed;
        owner.run([&] {
            borrowed = owner.manager->TryLookupIndependent(held.back().launch.sessionId).Core().as<Control::IHeadlessControl>();
            VERIFY_IS_TRUE(owner.manager->CloseIndependent(held.back().launch.sessionId));
        });
        VERIFY_IS_FALSE(held.back().released.wait(0));
        VERIFY_ARE_EQUAL(6 * retained, owner.manager->IndependentCharges().imageBytes);
        borrowed = nullptr;
        VERIFY_IS_TRUE(held.back().released.wait(8000));
        held.pop_back();
        VERIFY_ARE_EQUAL(5 * retained, owner.manager->IndependentCharges().imageBytes);
        held.push_back(launch(false, false));
        for (const auto& receipt : held)
        {
            close(receipt);
        }
        const auto usage = owner.manager->IndependentCharges();
        VERIFY_ARE_EQUAL(0ull, usage.imageBytes);
        VERIFY_ARE_EQUAL(0ull, usage.cells);
        VERIFY_ARE_EQUAL(0u, usage.records);
        sampleResources(L"releasedImages", 0);
    }

    void HeadlessContentTests::OwnerRowBudget()
    {
        using TerminalConnection::DrainStatus;
        constexpr uint64_t row = 96 * sizeof(wchar_t) + 3 * sizeof(RowAttributes::rle_type);
        // The fourth row can hold its characters but is one byte short of
        // the third attribute run. The first record must not be evicted.
        constexpr auto shared = 4 * row - 1;
        Owner owner{ 600000, 2 * row, shared };
        const auto launch = [&](const bool overflow, const bool refused) {
            Manager::IndependentStart receipt;
            wil::shared_event ready;
            wil::unique_handle root;
            owner.run([&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                settings->HistorySize(0);
                receipt = owner.manager->StartIndependent(*settings, recipe(overflow ? L"row overflow" : L"row storage"), 64, 4);
                VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
                const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
                ready = finalized(content);
                VERIFY_SUCCEEDED(content.Core().Connection().as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
            });
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 15000));
            DWORD code{};
            VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
            VERIFY_ARE_EQUAL(0u, code);
            VERIFY_IS_TRUE(ready.wait(8000));
            owner.run([&] {
                const auto core = owner.manager->TryLookupIndependent(receipt.launch.sessionId).Core();
                const auto grid = core.as<Control::IHeadlessControl>();
                VERIFY_IS_TRUE(core.Connection().as<TerminalConnection::IConptyDrain>()->TransportEnd() == DrainStatus::TransportEof);
                VERIFY_IS_TRUE(grid->HeadlessDrainStatus() == (refused ? DrainStatus::RowStorageFailed : DrainStatus::Complete));
                winrt::com_ptr<Control::IFinalScreen> screen;
                VERIFY_ARE_EQUAL(refused ? HRESULT_FROM_WIN32(ERROR_NO_DATA) : S_OK, grid->GetFinalScreen(screen.put()));
                const auto text = core.ReadEntireBuffer();
                VERIFY_IS_TRUE(std::wstring_view{ text }.starts_with(L"A\u0301B"));
                VERIFY_ARE_EQUAL(!refused, std::wstring_view{ text }.find(L"END-ROW") != std::wstring_view::npos);
                if (refused)
                {
                    const auto window = owner.manager->CreateIndependentWindow(1);
                    const Manager::IndependentTarget target{ window, window->Revision(), ::Microsoft::Console::Utils::CreateGuid(), ::Microsoft::Console::Utils::CreateGuid() };
                    Manager::IndependentClaim claim;
                    VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NO_DATA), owner.manager->ClaimIndependent(receipt.launch.sessionId, target, claim));
                    VERIFY_ARE_EQUAL(0ull, claim.ticket);
                }
            });
            return receipt;
        };
        const auto close = [&](const Manager::IndependentStart& receipt) {
            owner.run([&] { VERIFY_IS_TRUE(owner.manager->CloseIndependent(receipt.launch.sessionId)); });
            VERIFY_IS_TRUE(receipt.released.wait(8000));
        };
        const auto large = launch(true, true);
        VERIFY_ARE_EQUAL(2 * row, owner.manager->IndependentCharges().rowBytes);
        close(large);
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().rowBytes);
        const auto first = launch(false, false);
        VERIFY_ARE_EQUAL(2 * row, owner.manager->IndependentCharges().rowBytes);
        const auto second = launch(false, true);
        VERIFY_ARE_EQUAL(3 * row + 96 * sizeof(wchar_t), owner.manager->IndependentCharges().rowBytes);
        VERIFY_ARE_EQUAL(2u, owner.manager->IndependentCharges().records);
        close(second);
        VERIFY_ARE_EQUAL(2 * row, owner.manager->IndependentCharges().rowBytes);
        close(first);
        close(launch(false, false));
        const auto usage = owner.manager->IndependentCharges();
        VERIFY_ARE_EQUAL(3 * row + 96 * sizeof(wchar_t), usage.peakRowBytes);
        VERIFY_ARE_EQUAL(0ull, usage.rowBytes);
        VERIFY_ARE_EQUAL(0ull, usage.cells);
        VERIFY_ARE_EQUAL(0u, usage.records);
    }

    namespace
    {
        using Claim = Manager::IndependentClaim;
        using Binding = Manager::IndependentBinding;
        using Target = Manager::IndependentTarget;
        using Window = Manager::IndependentWindow;

        Target newTab(const std::shared_ptr<Window>& window)
        {
            return { window, window->Revision(), ::Microsoft::Console::Utils::CreateGuid(), ::Microsoft::Console::Utils::CreateGuid() };
        }

        // Advance on the owner dispatcher only. The core still records its real
        // monotonic seal time, which is the origin for the retention checks.
        thread_local uint64_t testTime{};
        uint64_t ownerTime() noexcept
        {
            return testTime;
        }
    }

    void HeadlessContentTests::OwnerClaimCompetition()
    {
        _claimCompetition(false);
    }

    void HeadlessContentTests::OwnerBoundExit()
    {
        _claimCompetition(true);
    }

    void HeadlessContentTests::_claimCompetition(const bool bindBeforeExit)
    {
        Owner owner;
        const auto nonce = ::Microsoft::Console::Utils::GuidToPlainString(::Microsoft::Console::Utils::CreateGuid());
        const auto prefix = L"Local\\WT.Grid." + nonce;
        wil::unique_event ack;
        wil::unique_event resume;
        ack.create(wil::EventOptions::None, (prefix + L".ack").c_str());
        resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
        const auto release = wil::scope_exit([&]() noexcept { resume.SetEvent(); });
        Manager::IndependentStart receipt;
        wil::unique_handle root;
        wil::shared_event ready;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(20);
            const auto launch = recipe(L"owner fixture");
            const winrt::hstring environment[]{ L"GRID_PROBE=120x40", L"GRID_LITERAL=%SystemRoot%", L"GRID_EMPTY=", L"tmp", winrt::hstring{ L"GRID_OWNER_BARRIER=" + nonce } };
            launch.Insert(L"nativeEnvironment", winrt::Windows::Foundation::PropertyValue::CreateStringArray(environment));
            receipt = owner.manager->StartIndependent(*settings, launch, 120, 40);
            VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
            const auto content = owner.manager->TryLookupIndependent(receipt.launch.sessionId);
            ready = finalized(content);
            VERIFY_SUCCEEDED(content.Core().Connection().as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
        });
        VERIFY_IS_TRUE(ack.wait(8000)); // The real client has already read the first CPR.
        const auto id = receipt.launch.sessionId;
        Claim pending;
        Target selected;
        std::shared_ptr<Window> first;
        std::shared_ptr<Window> second;
        owner.run([&] {
            first = owner.manager->CreateIndependentWindow(1);
            second = owner.manager->CreateIndependentWindow(2);
            selected = newTab(first);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, selected, pending));
        });
        Binding ending;
        VERIFY_ARE_EQUAL(RPC_E_WRONG_THREAD, owner.manager->CommitIndependent(pending, selected, ending));
        VERIFY_ARE_EQUAL(RPC_E_WRONG_THREAD, owner.manager->AbortIndependent(pending));
        owner.run([&] {
            const auto original = owner.manager->TryLookupIndependent(id);
            const auto core = original.Core();
            const auto connection = core.Connection();
            VERIFY_IS_TRUE(std::wstring_view{ core.ReadEntireBuffer() }.find(L"ABxyE") != std::wstring_view::npos);
            const auto generation = owner.manager->IndependentViewGeneration(id);
            const auto verifySnapshot = [&](Manager::Presentation phase, uint64_t expectedGeneration) {
                const auto status = owner.manager->TryGetSessionSnapshot(id);
                VERIFY_IS_TRUE(status && status->independent && status->contentId == receipt.contentId);
                VERIFY_IS_TRUE(status->independent->presentation == phase);
                VERIFY_ARE_EQUAL(expectedGeneration, status->independent->generation);
                VERIFY_IS_TRUE(status->process.state == TerminalConnection::ConnectionState::Connected);
                VERIFY_ARE_EQUAL(receipt.launch.rootPid, status->process.root.pid);
                VERIFY_IS_FALSE(status->process.root.hasExitCode);
                VERIFY_ARE_EQUAL(0ull, status->independent->finalizedAtMs);
            };
            verifySnapshot(Manager::Presentation::Claimed, generation);
            Claim loser;
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BUSY), owner.manager->ClaimIndependent(id, newTab(second), loser));
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->AbortIndependent(loser));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->AbortIndependent(pending)); // Failed preparation.
            VERIFY_ARE_EQUAL(generation, owner.manager->IndependentViewGeneration(id));
            const auto old = pending;
            selected = newTab(second);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, selected, pending));
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->AbortIndependent(old));
            Binding stale;
            VERIFY_FAILED(owner.manager->CommitIndependent(old, selected, stale));
            Binding binding;
            VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(pending, selected, binding));
            VERIFY_ARE_EQUAL(generation + 1, binding.generation);
            verifySnapshot(Manager::Presentation::Bound, binding.generation);
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->AbortIndependent(pending));
            VERIFY_FAILED(owner.manager->CommitIndependent(pending, selected, stale));
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED), owner.manager->ClaimIndependent(id, newTab(first), loser));
            bool readOnly{};
            VERIFY_IS_TRUE(owner.manager->ResolveIndependentView(binding, readOnly) == original);
            VERIFY_IS_FALSE(readOnly);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->DetachIndependent(binding));
            VERIFY_ARE_EQUAL(generation + 2, owner.manager->IndependentViewGeneration(id));
            verifySnapshot(Manager::Presentation::Unbound, generation + 2);
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->ResolveIndependentView(binding, readOnly)));
            selected = newTab(first);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, selected, pending));
            Binding replacement;
            VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(pending, selected, replacement));
            VERIFY_ARE_EQUAL(generation + 3, replacement.generation);
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->DetachIndependent(binding));
            VERIFY_IS_TRUE(owner.manager->ResolveIndependentView(replacement, readOnly).Core() == core);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->DetachIndependent(replacement));
            VERIFY_IS_TRUE(core.Connection() == connection && connection.SessionId() == id);
            VERIFY_IS_TRUE(connection.State() == TerminalConnection::ConnectionState::Connected);
            VERIFY_ARE_EQUAL(receipt.launch.rootPid, GetProcessId(root.get()));
            VERIFY_ARE_EQUAL(static_cast<DWORD>(WAIT_TIMEOUT), WaitForSingleObject(root.get(), 0));
            VERIFY_ARE_EQUAL(0ull, core.SwapChainHandle());
            VERIFY_IS_TRUE(std::wstring_view{ core.ReadEntireBuffer() }.find(L"ABxyE") != std::wstring_view::npos);
            VERIFY_ARE_EQUAL(12000ull, owner.manager->IndependentCharges().peakCells);
            selected = newTab(second);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, selected, pending));
            if (bindBeforeExit)
            {
                VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(pending, selected, ending));
                VERIFY_IS_TRUE(owner.manager->ResolveIndependentView(ending, readOnly) == original);
                VERIFY_IS_FALSE(readOnly);
            }
        });
        resume.SetEvent(); // The second CPR must progress while claimed or bound.
        VERIFY_IS_TRUE(ready.wait(8000));
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 5000));
        DWORD code{};
        VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
        VERIFY_ARE_EQUAL(0u, code);
        owner.run([&] {
            if (!bindBeforeExit)
            {
                VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_RETRY), owner.manager->CommitIndependent(pending, selected, ending));
                VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, selected, pending));
                VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(pending, selected, ending));
            }
            VERIFY_ARE_EQUAL(0u, owner.manager->SweepIndependent(16));
            bool readOnly{};
            const auto content = owner.manager->ResolveIndependentView(ending, readOnly);
            VERIFY_IS_TRUE(static_cast<bool>(content));
            const auto core = content.Core();
            VERIFY_IS_TRUE(readOnly);
            VERIFY_IS_TRUE(std::wstring_view{ core.ReadEntireBuffer() }.find(L"END-42") != std::wstring_view::npos);
            VERIFY_THROWS(core.SendInput(L"late"), winrt::hresult_error);
            const auto final = owner.manager->TryGetSessionSnapshot(id);
            VERIFY_IS_TRUE(final && final->independent && final->independent->finalizedAtMs != 0);
            VERIFY_IS_TRUE(final->independent->transport == TerminalConnection::DrainStatus::TransportEof);
            VERIFY_IS_TRUE(final->independent->drain == TerminalConnection::DrainStatus::Complete);
            VERIFY_IS_TRUE(final->process.root.hasExitCode && final->process.root.exitCode == code);
            VERIFY_ARE_EQUAL(receipt.launch.rootPid, final->process.root.pid);
            VERIFY_IS_TRUE(owner.manager->CloseIndependent(id));
            VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(id).has_value());
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->DetachIndependent(ending));
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->ResolveIndependentView(ending, readOnly)));
        });
        VERIFY_IS_TRUE(receipt.released.wait(8000));
        VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
    }

    void HeadlessContentTests::OwnerClaimRetention()
    {
        Owner owner;
        Manager::IndependentStart records[2];
        owner.run([&] {
            testTime = GetTickCount64();
            owner.manager = winrt::make_self<Manager>(60000u, &ownerTime);
        });
        for (auto& record : records)
        {
            wil::shared_event ready;
            owner.run([&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                record = owner.manager->StartIndependent(*settings, recipe(L"final screen"), 120, 40);
                VERIFY_ARE_EQUAL(S_OK, record.launch.result);
                ready = finalized(owner.manager->TryLookupIndependent(record.launch.sessionId));
            });
            VERIFY_IS_TRUE(ready.wait(8000));
        }
        owner.run([&] {
            const auto id = records[0].launch.sessionId;
            const auto window = owner.manager->CreateIndependentWindow(1);
            const auto target = newTab(window);
            const auto at = owner.manager->TryLookupIndependent(id).Core().as<Control::IHeadlessControl>()->FinalizedAtMs();
            testTime = at;
            Claim abandoned;
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, target, abandoned));
            VERIFY_ARE_EQUAL(1u, owner.manager->SweepIndependent(1));
            VERIFY_IS_TRUE(static_cast<bool>(owner.manager->TryLookupIndependent(id)));
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(records[1].launch.sessionId)));
            Claim next;
            testTime = at + 29999;
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BUSY), owner.manager->ClaimIndependent(id, target, next));
            testTime = at + 30000; // No dispatcher tick between expiry and the new claim.
            const auto expired = owner.manager->TryGetSessionSnapshot(id);
            VERIFY_IS_TRUE(expired && expired->independent && expired->independent->presentation == Manager::Presentation::Unbound);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, target, next));
            Binding binding;
            VERIFY_FAILED(owner.manager->CommitIndependent(abandoned, target, binding));
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->AbortIndependent(abandoned));
            testTime = at + 59999;
            VERIFY_ARE_EQUAL(S_OK, owner.manager->AbortIndependent(next));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, target, next));
            testTime = at + 60000;
            VERIFY_ARE_EQUAL(0u, owner.manager->SweepIndependent(16));
            VERIFY_IS_TRUE(owner.manager->IndependentSessions() == std::vector{ id });
            VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(next, target, binding));
            testTime += 60000;
            VERIFY_ARE_EQUAL(0u, owner.manager->SweepIndependent(16));
            bool readOnly{};
            VERIFY_IS_TRUE(static_cast<bool>(owner.manager->ResolveIndependentView(binding, readOnly)));
            VERIFY_IS_TRUE(readOnly);
            winrt::com_ptr<Control::IFinalScreen> screen;
            VERIFY_SUCCEEDED(owner.manager->GetIndependentFinalScreen(id, screen.put()));
            VERIFY_IS_TRUE(owner.manager->TryGetSessionSnapshot(id).has_value());
            VERIFY_ARE_EQUAL(S_OK, owner.manager->DetachIndependent(binding));
            VERIFY_IS_FALSE(owner.manager->TryGetSessionSnapshot(id).has_value());
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(id)));
            VERIFY_IS_TRUE(owner.manager->IndependentSessions().empty());
            VERIFY_ARE_EQUAL(1u, owner.manager->SweepIndependent());
        });
        for (const auto& record : records)
        {
            VERIFY_IS_TRUE(record.released.wait(8000));
        }
        VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
    }

    void HeadlessContentTests::OwnerClaimInvalidation()
    {
        Owner owner;
        Manager::IndependentStart record;
        wil::shared_event ready;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            record = owner.manager->StartIndependent(*settings, recipe(L"final screen"), 120, 40);
            VERIFY_ARE_EQUAL(S_OK, record.launch.result);
            ready = finalized(owner.manager->TryLookupIndependent(record.launch.sessionId));
        });
        VERIFY_IS_TRUE(ready.wait(8000));
        owner.run([&] {
            const auto id = record.launch.sessionId;
            const auto first = owner.manager->CreateIndependentWindow(2);
            const auto selected = newTab(first);
            Claim claim;
            Binding binding;
            for (const bool changeTab : { false, true })
            {
                VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, selected, claim));
                auto other = selected;
                (changeTab ? other.tabId : other.leafId) = ::Microsoft::Console::Utils::CreateGuid();
                VERIFY_FAILED(owner.manager->CommitIndependent(claim, other, binding));
                VERIFY_ARE_EQUAL(S_FALSE, owner.manager->AbortIndependent(claim));
            }
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, selected, claim));
            owner.manager->InvalidateIndependentLayout(first, false);
            VERIFY_FAILED(owner.manager->CommitIndependent(claim, selected, binding));
            VERIFY_FAILED(owner.manager->ClaimIndependent(id, selected, claim));
            const auto second = owner.manager->CreateIndependentWindow(2);
            const auto current = newTab(first);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, current, claim));
            owner.manager->InvalidateIndependentLayout(first, true);
            auto reused = current;
            reused.window = second;
            owner.manager->InvalidateIndependentLayout(second, false);
            VERIFY_ARE_EQUAL(current.revision, second->Revision());
            VERIFY_FAILED(owner.manager->CommitIndependent(claim, reused, binding));
            VERIFY_FAILED(owner.manager->ClaimIndependent(id, current, claim));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, reused, claim));
            const auto host = owner.manager.as<::Microsoft::Terminal::IIndependentHost>();
            VERIFY_ARE_EQUAL(S_OK, host->BeginQuit());
            Claim loser;
            VERIFY_FAILED(owner.manager->ClaimIndependent(id, reused, loser));
            VERIFY_FAILED(owner.manager->CommitIndependent(claim, reused, binding));
            VERIFY_ARE_EQUAL(S_OK, host->FinishQuit(FALSE));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, reused, claim));
            VERIFY_IS_TRUE(owner.manager->CloseIndependent(id));
            VERIFY_FAILED(owner.manager->CommitIndependent(claim, reused, binding));
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->AbortIndependent(claim));
        });
        VERIFY_IS_TRUE(record.released.wait(8000));
    }

    void HeadlessContentTests::OwnerSplitAnchorAndStaleClose()
    {
        Owner owner;
        Manager::IndependentStart receipt;
        wil::shared_event ready;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            receipt = owner.manager->StartIndependent(*settings, recipe(L"final screen"), 120, 40);
            VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
            ready = finalized(owner.manager->TryLookupIndependent(receipt.launch.sessionId));
        });
        VERIFY_IS_TRUE(ready.wait(8000));
        owner.run([&] {
            const auto id = receipt.launch.sessionId;
            const auto window = owner.manager->CreateIndependentWindow(42);
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            const winrt::Windows::Foundation::Collections::ValueSet args;
            const TerminalConnection::ConptyConnection original;
            original.Initialize(args);
            const auto anchor = owner.manager->CreateCore(*settings, *settings, original);
            auto target = newTab(window);
            Claim claim;
            Binding binding;
            const auto retry = HRESULT_FROM_WIN32(ERROR_RETRY);
            target.anchor = Manager::SplitAnchor{ 7, receipt.contentId, id };
            VERIFY_ARE_EQUAL(retry, owner.manager->ClaimIndependent(id, target, claim));
            target.anchor = Manager::SplitAnchor{ 0, anchor.Id(), original.SessionId() };
            VERIFY_ARE_EQUAL(retry, owner.manager->ClaimIndependent(id, target, claim));
            target.anchor->paneContentId = 7;
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, target, claim));
            auto different = target;
            ++different.anchor->paneContentId;
            VERIFY_ARE_EQUAL(retry, owner.manager->CommitIndependent(claim, different, binding));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, target, claim));
            args.Insert(L"sessionId", winrt::box_value(original.SessionId()));
            const TerminalConnection::ConptyConnection replacement;
            replacement.Initialize(args);
            owner.manager->RestartNativeAgentConnectionTracking(anchor.Id(), replacement);
            anchor.Core().Connection(replacement);
            VERIFY_ARE_EQUAL(retry, owner.manager->CommitIndependent(claim, target, binding));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, target, claim));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(claim, target, binding));
            owner.manager->MarkAgentHelper(anchor.Id());
            VERIFY_ARE_EQUAL(binding.generation, owner.manager->IndependentViewGeneration(id));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->DetachIndependent(binding));
            target.revision = window->Revision();
            VERIFY_ARE_EQUAL(retry, owner.manager->ClaimIndependent(id, target, claim)); // No helper anchors.
            anchor.Close();
            VERIFY_ARE_EQUAL(retry, owner.manager->ClaimIndependent(id, target, claim)); // No gone anchors.
            const auto old = binding;
            VERIFY_IS_FALSE(owner.manager->CloseIndependentView(old));
            target = newTab(window);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, target, claim));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(claim, target, binding));
            VERIFY_IS_FALSE(owner.manager->CloseIndependentView(old));
            VERIFY_ARE_EQUAL(binding.generation, owner.manager->IndependentViewGeneration(id));
            VERIFY_IS_TRUE(owner.manager->CloseIndependentView(binding));
            VERIFY_IS_FALSE(owner.manager->CloseIndependentView(binding));
        });
        VERIFY_IS_TRUE(receipt.released.wait(8000));
    }

    void HeadlessContentTests::OwnerClaimLayout()
    {
        Owner owner;
        Manager::IndependentStart records[2];
        owner.run([&] {
            testTime = GetTickCount64();
            owner.manager = winrt::make_self<Manager>(120000u, &ownerTime);
        });
        for (auto& record : records)
        {
            wil::shared_event ready;
            owner.run([&] {
                const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
                record = owner.manager->StartIndependent(*settings, recipe(L"final screen"), 120, 40);
                VERIFY_ARE_EQUAL(S_OK, record.launch.result);
                ready = finalized(owner.manager->TryLookupIndependent(record.launch.sessionId));
            });
            VERIFY_IS_TRUE(ready.wait(8000));
        }
        owner.run([&] {
            const auto a = records[0].launch.sessionId;
            const auto b = records[1].launch.sessionId;
            const auto window = owner.manager->CreateIndependentWindow(7);
            const auto selected = newTab(window);
            Claim first;
            Claim second;
            Binding binding;
            Binding rejected;
            const auto foreign = winrt::make_self<Manager>()->CreateIndependentWindow(7);
            VERIFY_ARE_EQUAL(E_INVALIDARG, owner.manager->ClaimIndependent(a, newTab(foreign), first));
            VERIFY_ARE_EQUAL(E_INVALIDARG, owner.manager->ClaimIndependent(a, {}, first));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(a, selected, first));
            testTime += 30000;
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_TIMEOUT), owner.manager->CommitIndependent(first, selected, rejected));
            VERIFY_ARE_EQUAL(0ull, rejected.generation);
            auto temporary = owner.manager->CreateIndependentWindow(8);
            const auto vanished = newTab(temporary);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(a, vanished, first));
            temporary.reset();
            VERIFY_IS_TRUE(vanished.window.expired());
            VERIFY_FAILED(owner.manager->CommitIndependent(first, vanished, rejected));
            const auto other = newTab(window);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(a, selected, first));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(b, other, second));
            auto forged = first;
            forged.contentId = records[1].contentId;
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->AbortIndependent(forged));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(first, selected, binding));
            VERIFY_FAILED(owner.manager->CommitIndependent(second, other, rejected)); // Layout changed.
            for (const bool duplicateTab : { true, false })
            {
                auto duplicate = newTab(window);
                if (duplicateTab)
                {
                    duplicate.tabId = selected.tabId;
                }
                else
                {
                    duplicate.leafId = selected.leafId;
                }
                VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(b, duplicate, second));
                VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED), owner.manager->CommitIndependent(second, duplicate, rejected));
            }
            const auto waiting = newTab(window);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(b, waiting, second));
            owner.manager->InvalidateIndependentLayout(window, true);
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(a))); // Committed leaf closed.
            VERIFY_IS_TRUE(static_cast<bool>(owner.manager->TryLookupIndependent(b))); // Candidate survived.
            VERIFY_FAILED(owner.manager->CommitIndependent(second, waiting, rejected));
            const auto replacement = owner.manager->CreateIndependentWindow(7);
            const auto fresh = newTab(replacement);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(b, fresh, second));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(second, fresh, binding));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->BeginQuit());
            VERIFY_ARE_EQUAL(S_OK, owner.manager->FinishQuit(TRUE));
            VERIFY_ARE_EQUAL(S_FALSE, owner.manager->DetachIndependent(binding));
            VERIFY_IS_TRUE(owner.manager->IndependentSessions().empty());
        });
        for (const auto& record : records)
        {
            VERIFY_IS_TRUE(record.released.wait(8000));
        }
        owner.run([&] { VERIFY_ARE_EQUAL(S_OK, owner.manager->TryCommitQuit()); });
    }

    void HeadlessContentTests::WorkspaceSplitAdmission()
    {
        using Split = winrt::TerminalApp::implementation::WorkspaceSplit;
        using Direction = Split::Direction;
        for (const auto edge : { Direction::Left, Direction::Right, Direction::Up, Direction::Down })
        {
            const Split part{ edge, 0.25f };
            const auto leading = edge == Direction::Left || edge == Direction::Up;
            const auto rows = edge == Direction::Up || edge == Direction::Down;
            VERIFY_IS_TRUE(part.valid());
            VERIFY_IS_TRUE(part.rows() == rows && part.leading() == leading);
            VERIFY_ARE_EQUAL(leading ? 0.75f : 0.25f, part.splitSize());
            const auto fits = [&](const Split& request, double extent, double cross) {
                return rows ? request.fits(cross, extent, 80, 100) : request.fits(extent, cross, 100, 80);
            };
            VERIFY_IS_TRUE(fits(part, 400, 80));
            VERIFY_IS_FALSE(fits(part, 399, 80));
            VERIFY_IS_FALSE(fits(part, 400, 79));
            VERIFY_IS_FALSE(fits({ edge, 0.75f }, 399, 80)); // Survivor would be too small.
            for (const auto bad : { 0.f, -1.f, 1.f, 1.5f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
            {
                const Split invalid{ edge, bad };
                VERIFY_IS_FALSE(invalid.valid());
                VERIFY_IS_FALSE(fits(invalid, 1000, 1000));
            }
        }
        const Split automatic{ Direction::Automatic };
        VERIFY_IS_TRUE(automatic.valid());
        VERIFY_IS_FALSE(automatic.fits(500, 500, 10, 10)); // Needs the native layout decision first.
        const Split unknown{ static_cast<Direction>(99) };
        VERIFY_IS_FALSE(unknown.valid());
    }

    void HeadlessContentTests::WorkspaceLayoutValues()
    {
        namespace Layout = ::Microsoft::Terminal::WorkspaceLayout;
        using Kind = Layout::Kind;
        using State = Layout::Readiness;
        const winrt::guid a{ ::Microsoft::Console::Utils::CreateGuid() };
        const winrt::guid b{ ::Microsoft::Console::Utils::CreateGuid() };
        const winrt::guid c{ ::Microsoft::Console::Utils::CreateGuid() };
        Layout::Plan plan;
        plan.members = { { a, 1, 3 }, { b, 2, 5, Layout::Hidden::Manual }, { c, 3, 3 } };
        plan.tabs = { { a, { {}, {}, { Kind::Columns, 0.62f } } }, { c, { {} } } };
        plan.selected = 1;
        VERIFY_IS_TRUE(plan.valid(3));
        VERIFY_IS_FALSE(plan.valid(2));
        const auto invalid = [&](const auto& mutate) {
            auto copy = plan;
            mutate(copy);
            VERIFY_IS_FALSE(copy.valid(3));
        };
        invalid([](auto& p) { p.selected = 2; });
        invalid([&](auto& p) { p.tabs.front().active = b; }); // Hidden focus.
        invalid([&](auto& p) { p.tabs.front().active = c; }); // Different tab.
        invalid([&](auto& p) { p.members[1].session = a; });
        invalid([](auto& p) { p.members[1].content = 3; });
        invalid([](auto& p) { p.members[2].generation = 0; });
        invalid([](auto& p) { p.members[1].hidden = static_cast<Layout::Hidden>(255); });
        invalid([](auto& p) { p.tabs[0].nodes.pop_back(); });
        invalid([](auto& p) { p.tabs[0].nodes.erase(p.tabs[0].nodes.begin()); });
        invalid([](auto& p) { p.tabs[0].nodes.back().fraction = 1.0f; });
        invalid([](auto& p) { p.tabs[0].nodes.back().fraction = std::numeric_limits<float>::quiet_NaN(); });
        invalid([](auto& p) { p.tabs[0].nodes.back().kind = static_cast<Kind>(255); });
        invalid([](auto& p) { p.tabs.pop_back(); p.selected = 0; });
        const auto ready = [](const auto&) { return State::Ready; };
        VERIFY_IS_TRUE(plan.readiness(3, ready) == State::Ready);
        VERIFY_IS_TRUE(plan.readiness(2, ready) == State::Unavailable);
        VERIFY_IS_TRUE(plan.readiness(3, [&](const auto& m) { return m.session == b ? State::Resizing : State::Ready; }) == State::Resizing);
        VERIFY_IS_TRUE(plan.readiness(3, [&](const auto& m) { return m.session == c ? State::Unavailable : State::Resizing; }) == State::Unavailable);
    }

    void HeadlessContentTests::OwnerWorkspaceCommit()
    {
        Owner owner;
        owner.run([&] {
            testTime = GetTickCount64();
            owner.manager = winrt::make_self<Manager>(120000u, &ownerTime);
        });
        std::array<Manager::IndependentStart, 2> records;
        auto cleanup = wil::scope_exit([&]() noexcept {
            try
            {
                owner.run([&] {
                    for (const auto& record : records)
                    {
                        if (record.contentId)
                        {
                            owner.manager->CloseIndependent(record.launch.sessionId);
                        }
                    }
                });
            }
            CATCH_LOG()
        });
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            const auto manager = owner.manager;
            for (auto& record : records)
            {
                record = manager->StartIndependent(*settings, recipe(L"silent close"), 80, 24);
                VERIFY_ARE_EQUAL(S_OK, record.launch.result);
            }
            const auto window = manager->CreateIndependentWindow(23);
            const auto a = records[0].launch.sessionId;
            const auto b = records[1].launch.sessionId;
            const auto reserve = [&](bool duplicateLeaf = false) {
                std::array<Manager::LayoutClaim, 2> group{};
                for (size_t i = 0; i < group.size(); ++i)
                {
                    auto& member = group[i];
                    member.staged = newTab(window);
                    member.staged.tabId = group[0].staged.tabId;
                    if (duplicateLeaf)
                    {
                        member.staged.leafId = group[0].staged.leafId;
                    }
                    const auto id = records[i].launch.sessionId;
                    member.expectedGeneration = manager->IndependentViewGeneration(id);
                    VERIFY_ARE_EQUAL(S_OK, manager->ClaimIndependent(id, member.staged, member.claim));
                }
                return group;
            };
            const auto rejected = [&](auto group) {
                const auto revision = window->Revision();
                VERIFY_FAILED(manager->CommitIndependentLayout(group));
                VERIFY_ARE_EQUAL(revision, window->Revision());
                for (const auto& member : group)
                {
                    VERIFY_ARE_EQUAL(0ull, member.binding.generation);
                    const auto snap = manager->TryGetSessionSnapshot(member.claim.sessionId);
                    VERIFY_IS_TRUE(snap && snap->independent && snap->independent->presentation == Manager::Presentation::Unbound);
                    VERIFY_ARE_EQUAL(1ull, snap->independent->generation);
                }
            };
            VERIFY_ARE_EQUAL(E_INVALIDARG, manager->CommitIndependentLayout({}));
            rejected(reserve(true));
            auto changed = reserve();
            testTime += 30000;
            rejected(changed);
            changed = reserve();
            ++changed.back().expectedGeneration;
            rejected(changed);
            changed = reserve();
            changed.back().staged.tabId = ::Microsoft::Console::Utils::CreateGuid();
            rejected(changed);
            changed = reserve();
            const auto impostor = manager->CreateIndependentWindow(23);
            changed.back().staged.window = impostor;
            rejected(changed);
            changed = reserve();
            manager->InvalidateIndependentLayout(window, false);
            rejected(changed);
            auto group = reserve();
            const auto revision = window->Revision();
            VERIFY_FAILED(manager->CommitIndependentLayout(changed)); // Must not consume the fresh claims.
            VERIFY_ARE_EQUAL(S_OK, manager->CommitIndependentLayout(group));
            VERIFY_ARE_EQUAL(revision + 1, window->Revision());
            for (const auto& member : group)
            {
                bool readOnly{};
                VERIFY_ARE_EQUAL(2ull, member.binding.generation);
                VERIFY_ARE_EQUAL(member.claim.contentId, manager->ResolveIndependentView(member.binding, readOnly).Id());
                VERIFY_IS_FALSE(readOnly);
            }
            const auto old = group.front().binding;
            VERIFY_ARE_EQUAL(S_OK, manager->DetachIndependent(old));
            auto conflict = newTab(window);
            conflict.tabId = group.back().staged.tabId;
            Manager::LayoutClaim single{ {}, conflict, 3 };
            VERIFY_ARE_EQUAL(S_OK, manager->ClaimIndependent(a, conflict, single.claim));
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED), manager->CommitIndependentLayout(std::span{ &single, 1 }));
            VERIFY_ARE_EQUAL(S_OK, manager->DetachIndependent(group.back().binding));
            group = reserve();
            VERIFY_ARE_EQUAL(S_OK, manager->CommitIndependentLayout(group));
            VERIFY_IS_FALSE(manager->CloseIndependentView(old));
            VERIFY_ARE_EQUAL(4ull, manager->IndependentViewGeneration(a));
            VERIFY_ARE_EQUAL(4ull, manager->IndependentViewGeneration(b));
            VERIFY_IS_TRUE(manager->CloseIndependentView(group.front().binding));
            VERIFY_IS_TRUE(manager->CloseIndependentView(group.back().binding));
        });
        for (const auto& record : records)
        {
            VERIFY_IS_TRUE(record.released.wait(8000));
        }
        cleanup.release();
    }

    void HeadlessContentTests::OwnerBoundPeerSplit()
    {
        Owner owner;
        Manager::IndependentStart records[2];
        auto cleanup = wil::scope_exit([&]() noexcept {
            try
            {
                owner.run([&] {
                    for (const auto& record : records)
                    {
                        if (record.contentId)
                        {
                            owner.manager->CloseIndependent(record.launch.sessionId);
                        }
                    }
                });
                for (const auto& record : records)
                {
                    if (record.contentId)
                    {
                        record.released.wait(8000);
                    }
                }
            }
            CATCH_LOG()
        });
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            const auto manager = owner.manager;
            for (auto& record : records)
            {
                record = manager->StartIndependent(*settings, recipe(L"silent close"), 80, 24);
                VERIFY_ARE_EQUAL(S_OK, record.launch.result);
            }
            const auto a = records[0].launch.sessionId;
            const auto b = records[1].launch.sessionId;
            const auto window = manager->CreateIndependentWindow(3);
            auto root = newTab(window);
            Binding first, second;
            Claim claim;
            VERIFY_ARE_EQUAL(S_OK, manager->ClaimIndependent(a, root, claim));
            VERIFY_ARE_EQUAL(S_OK, manager->CommitIndependent(claim, root, first));
            auto split = newTab(window);
            split.tabId = root.tabId;
            split.anchor = Manager::SplitAnchor{ 9, first.contentId, a, first.generation, root.leafId };
            constexpr auto retry = HRESULT_FROM_WIN32(ERROR_RETRY);
            auto wrong = split;
            wrong.tabId = ::Microsoft::Console::Utils::CreateGuid();
            VERIFY_ARE_EQUAL(retry, manager->ClaimIndependent(b, wrong, claim));
            wrong = split;
            const auto foreign = manager->CreateIndependentWindow(3);
            wrong.window = foreign;
            wrong.revision = foreign->Revision();
            VERIFY_ARE_EQUAL(retry, manager->ClaimIndependent(b, wrong, claim));
            wrong = split;
            wrong.anchor->leafId = split.leafId;
            VERIFY_ARE_EQUAL(retry, manager->ClaimIndependent(b, wrong, claim));
            VERIFY_ARE_EQUAL(S_OK, manager->ClaimIndependent(b, split, claim));
            VERIFY_ARE_EQUAL(S_OK, manager->DetachIndependent(first));
            VERIFY_ARE_EQUAL(retry, manager->CommitIndependent(claim, split, second));
            root.revision = window->Revision();
            VERIFY_ARE_EQUAL(S_OK, manager->ClaimIndependent(a, root, claim));
            VERIFY_ARE_EQUAL(S_OK, manager->CommitIndependent(claim, root, first));
            split.revision = window->Revision();
            VERIFY_ARE_EQUAL(retry, manager->ClaimIndependent(b, split, claim)); // Same leaf, stale binding.
            split.anchor->generation = first.generation;
            VERIFY_ARE_EQUAL(S_OK, manager->ClaimIndependent(b, split, claim));
            VERIFY_ARE_EQUAL(S_OK, manager->CommitIndependent(claim, split, second));
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED), manager->ClaimIndependent(b, newTab(window), claim));
            VERIFY_IS_TRUE(manager->CloseIndependentView(first));
            bool readOnly{};
            VERIFY_ARE_EQUAL(records[1].contentId, manager->ResolveIndependentView(second, readOnly).Id());
            VERIFY_IS_FALSE(readOnly);
            VERIFY_IS_TRUE(manager->CloseIndependentView(second));
        });
        for (const auto& record : records)
        {
            VERIFY_IS_TRUE(record.released.wait(8000));
        }
        cleanup.release();
        VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
    }

    void HeadlessContentTests::OwnerBoundResize()
    {
        Owner owner;
        const auto nonce = ::Microsoft::Console::Utils::GuidToPlainString(::Microsoft::Console::Utils::CreateGuid());
        const auto prefix = L"Local\\WT.Grid." + nonce;
        wil::unique_event ack, resume;
        ack.create(wil::EventOptions::None, (prefix + L".ack").c_str());
        resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
        const auto release = wil::scope_exit([&]() noexcept { resume.SetEvent(); });
        Manager::IndependentStart receipt;
        wil::shared_event ready;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(20);
            const auto launch = recipe(L"owner fixture");
            const winrt::hstring environment[]{ L"GRID_PROBE=120x40", L"GRID_LITERAL=%SystemRoot%", L"GRID_EMPTY=", L"tmp", winrt::hstring{ L"GRID_OWNER_BARRIER=" + nonce } };
            launch.Insert(L"nativeEnvironment", winrt::Windows::Foundation::PropertyValue::CreateStringArray(environment));
            receipt = owner.manager->StartIndependent(*settings, launch, 120, 40);
            VERIFY_ARE_EQUAL(S_OK, receipt.launch.result);
            ready = finalized(owner.manager->TryLookupIndependent(receipt.launch.sessionId));
        });
        VERIFY_IS_TRUE(ack.wait(8000));
        const auto id = receipt.launch.sessionId;
        std::shared_ptr<Window> window;
        const auto bind = [&] {
            Claim claim;
            Binding binding;
            const auto target = newTab(window);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->ClaimIndependent(id, target, claim));
            VERIFY_ARE_EQUAL(S_OK, owner.manager->CommitIndependent(claim, target, binding));
            return binding;
        };
        Binding first, second;
        winrt::Windows::Foundation::IAsyncOperation<int32_t> refused{ nullptr }, resized{ nullptr };
        owner.run([&] {
            window = owner.manager->CreateIndependentWindow(1);
            first = bind();
            refused = owner.manager->ResizeIndependent(first, 0, 25);
        });
        // Only the MTA test thread waits. Keep both result objects alive
        // across detach and Close: completed work must not retain the lease.
        VERIFY_ARE_EQUAL(E_INVALIDARG, static_cast<HRESULT>(refused.get()));
        owner.run([&] {
            // The binding alone is not a measurement. A stale or unrelated
            // ticket must not reflow this grid or fall back to raw ResizeGrid.
            const Control::GridFit wrong{ 80, 25, ::Microsoft::Console::Utils::CreateGuid() };
            refused = owner.manager->ResizeIndependent(first, wrong);
        });
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_RETRY), static_cast<HRESULT>(refused.get()));
        VERIFY_THROWS_SPECIFIC((void)owner.manager->ResizeIndependent(first, 80, 25), wil::ResultException, [](const auto& e) { return e.GetErrorCode() == RPC_E_WRONG_THREAD; });
        const auto closed = [](const wil::ResultException& e) { return e.GetErrorCode() == RO_E_CLOSED; };
        owner.run([&] {
            VERIFY_ARE_EQUAL(12000ull, owner.manager->IndependentCharges().cells);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->DetachIndependent(first));
            second = bind();
            VERIFY_THROWS_SPECIFIC((void)owner.manager->ResizeIndependent(first, 80, 25), wil::ResultException, closed);
            resized = owner.manager->ResizeIndependent(second, 80, 25);
        });
        VERIFY_ARE_EQUAL(S_OK, static_cast<HRESULT>(resized.get()));
        owner.run([&] {
            bool readOnly{};
            const auto content = owner.manager->ResolveIndependentView(second, readOnly);
            VERIFY_IS_FALSE(readOnly);
            VERIFY_ARE_EQUAL(receipt.contentId, content.Id());
            VERIFY_ARE_EQUAL(80, content.Core().ViewWidth());
            VERIFY_ARE_EQUAL(25, content.Core().ViewHeight());
            VERIFY_ARE_EQUAL(5600ull, owner.manager->IndependentCharges().cells);
        });
        resume.SetEvent();
        VERIFY_IS_TRUE(ready.wait(8000));
        owner.run([&] {
            VERIFY_THROWS_SPECIFIC((void)owner.manager->ResizeIndependent(second, 120, 40), wil::ResultException, closed);
            VERIFY_ARE_EQUAL(S_OK, owner.manager->DetachIndependent(second));
            VERIFY_IS_TRUE(owner.manager->CloseIndependent(id));
        });
        VERIFY_IS_TRUE(receipt.released.wait(8000));
        VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
    }

    void HeadlessContentTests::OwnerRejectsBeforeLaunch()
    {
        Owner owner;
        Manager::IndependentStart failed;
        owner.run([&] {
            const auto settings = winrt::make_self<ControlUnitTests::MockControlSettings>();
            settings->HistorySize(20);
            const auto launch = recipe(L"fast exit");
            VERIFY_THROWS(owner.manager->StartIndependent(*settings, launch, 0, 40), wil::ResultException);
            VERIFY_THROWS(owner.manager->StartIndependent(*settings, launch, 32767, 32767), wil::ResultException);
            VERIFY_THROWS(owner.manager->StartIndependent(*settings, launch, 4096, 4096), wil::ResultException);
            VERIFY_ARE_EQUAL(0u, owner.manager->IndependentCharges().records);
            launch.Insert(L"sessionId", winrt::box_value(winrt::guid{}));
            VERIFY_THROWS(owner.manager->StartIndependent(*settings, launch, 80, 25), winrt::hresult_error);
            VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
            const winrt::Windows::Foundation::Collections::ValueSet error;
            error.Insert(L"applicationOutputOnly", winrt::box_value(true));
            error.Insert(L"startupError", winrt::box_value(static_cast<int32_t>(E_ACCESSDENIED)));
            failed = owner.manager->StartIndependent(*settings, error, 80, 25);
            VERIFY_ARE_EQUAL(E_ACCESSDENIED, failed.launch.result);
            VERIFY_IS_TRUE(failed.launch.stage == TerminalConnection::LaunchStage::BeforeCreation);
            VERIFY_ARE_EQUAL(0u, failed.launch.rootPid);
            VERIFY_IS_FALSE(static_cast<bool>(owner.manager->TryLookupIndependent(failed.launch.sessionId)));
        });
        VERIFY_IS_TRUE(failed.released.wait(5000));
        VERIFY_ARE_EQUAL(0ull, owner.manager->IndependentCharges().cells);
    }
}
