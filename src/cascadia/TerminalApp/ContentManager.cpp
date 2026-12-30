// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "ContentManager.h"
#include "ContentManager.g.cpp"
#include "TerminalPage.h"
#ifdef _DEBUG
#include "IndependentPreview.h"
#endif
#include "../inc/AgentRegistry.h"
#include "../inc/HeadlessLifetime.h"
#include "../TerminalControl/HeadlessResize.h"

#include <wil/token_helpers.h>
#include <json/json.h>
#include <sstream>

#include "../../types/inc/utils.hpp"

using namespace winrt::Windows::ApplicationModel::DataTransfer;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::System;
using namespace winrt::Microsoft::Terminal;
using namespace winrt::Microsoft::Terminal::Control;
using namespace winrt::Microsoft::Terminal::Settings::Model;
using namespace winrt::Microsoft::Terminal::TerminalConnection;

namespace winrt::TerminalApp::implementation
{
    // One charge follows the actual control, output observers and connection
    // across DLL boundaries. In particular Closed precedes ControlCore::Close,
    // and ConptyConnection::final_release can run on a different thread.
#ifdef WT_TEST_COLD_BIND
    struct ContentManager::IndependentReservation : winrt::implements<IndependentReservation, ::Microsoft::Terminal::IHeadlessBudget, ::IColdBindObservation>
#else
    struct ContentManager::IndependentReservation : winrt::implements<IndependentReservation, ::Microsoft::Terminal::IHeadlessBudget>
#endif
    {
#ifdef WT_TEST_COLD_BIND
        std::shared_ptr<ColdBindTrace> observations;
        ColdBindTrace* STDMETHODCALLTYPE Observation() noexcept override { return observations ? observations.get() : &coldTrace(); }
#endif
        winrt::weak_ref<ContentManager> owner;
        std::shared_ptr<IndependentLedger> ledger;
        wil::shared_event released;
        winrt::guid sessionId{};
        uint64_t contentId{};
        uint64_t cells{};
        uint64_t imageBytes{};
        uint64_t rowBytes{};

        HRESULT STDMETHODCALLTYPE SetCellCharge(const uint64_t next) noexcept override
        {
            RETURN_HR_IF(E_INVALIDARG, !next);
            const auto guard = ledger->lock.lock_exclusive();
            auto& usage = ledger->usage;
            const auto others = usage.cells - cells;
            if ((!cells && usage.records >= _recordLimit) || next > _cellLimit - others)
            {
                return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            }
            if (!cells)
            {
                ++usage.records;
            }
            usage.cells = others + next;
            usage.peakCells = std::max(usage.peakCells, usage.cells);
            cells = next;
            return S_OK;
        }

        HRESULT AdjustBytes(const int64_t delta, uint64_t& current, uint64_t& total, uint64_t& peak, const uint64_t limit, const uint64_t ownerLimit) noexcept
        {
            const auto guard = ledger->lock.lock_exclusive();
            if (delta > 0)
            {
                const auto bytes = static_cast<uint64_t>(delta);
                if (bytes > limit - current || bytes > ownerLimit - total)
                {
                    return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
                }
                current += bytes;
                total += bytes;
                peak = std::max(peak, total);
            }
            else
            {
                RETURN_HR_IF(E_INVALIDARG, delta < -static_cast<int64_t>(current));
                const auto bytes = static_cast<uint64_t>(-delta);
                current -= bytes;
                total -= bytes;
            }
            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE AdjustImageBytes(const int64_t delta) noexcept override
        {
            return AdjustBytes(delta, imageBytes, ledger->usage.imageBytes, ledger->usage.peakImageBytes, _imageLimit, _ownerImageLimit);
        }

        HRESULT STDMETHODCALLTYPE AdjustRowBytes(const int64_t delta) noexcept override
        {
            return AdjustBytes(delta, rowBytes, ledger->usage.rowBytes, ledger->usage.peakRowBytes, ledger->rowLimit, ledger->ownerRowLimit);
        }

        ~IndependentReservation()
        {
            assert(imageBytes == 0 && rowBytes == 0);
            if (cells)
            {
                if (const auto manager = owner.get())
                {
                    std::lock_guard lock{ manager->_mutex };
                    if (contentId)
                    {
                        const auto it = manager->_independent.find(sessionId);
                        if (it != manager->_independent.end() && it->second.contentId == contentId)
                        {
                            manager->_independent.erase(it);
                        }
                    }
                }
                {
                    const auto guard = ledger->lock.lock_exclusive();
                    --ledger->usage.records;
                    ledger->usage.cells -= cells;
                }
                released.SetEvent();
            }
        }
    };

    ContentManager::IndependentUsage ContentManager::IndependentCharges() const
    {
        const auto guard = _independentLedger->lock.lock_shared();
        return _independentLedger->usage;
    }

    HRESULT STDMETHODCALLTYPE ContentManager::EnablePreview(::Microsoft::Terminal::IIndependentRoute* route) noexcept
    try
    {
        _CheckThread();
        RETURN_HR_IF_NULL(E_POINTER, route);
#ifdef _DEBUG
        // Install even an unavailable route: the management list must remain
        // usable, but admission will fail closed until the host can recover.
        RETURN_HR_IF(E_ILLEGAL_METHOD_CALL, _admission != Admission::Open || _previewRoute);
        _previewRoute.copy_from(route);
        return S_OK;
#else
        return E_NOTIMPL;
#endif
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE ContentManager::NeedsRecoveryWindow() noexcept
    try
    {
        _CheckThread();
        if (!_previewRoute || _admission != Admission::Open || PreviewReachable())
        {
            return S_FALSE;
        }
        // Cleanup and pending admission hold a lifetime, but neither provides
        // an actionable row. Never show an empty emergency window for them.
        const auto now = _now();
        std::lock_guard lock{ _mutex };
        for (const auto& [id, slot] : _independent)
        {
            if (_available(slot, now))
            {
                return S_OK;
            }
        }
        return S_FALSE;
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE ContentManager::CreateRecoveryPanel(::IUnknown** panel) noexcept
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, panel);
        *panel = nullptr;
        _CheckThread();
#ifdef _DEBUG
        const auto needed = NeedsRecoveryWindow();
        if (needed != S_OK)
        {
            return needed;
        }
        IndependentPreview::RecoveryPanel(*this).as<::IUnknown>().copy_to(panel);
        return S_OK;
#else
        return E_NOTIMPL;
#endif
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE ContentManager::HasIndependentLifetime() noexcept
    try
    {
        _CheckThread();
        return _startingIndependent || _admission == Admission::Confirming || IndependentCharges().records ? S_OK : S_FALSE;
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE ContentManager::BeginQuit() noexcept
    try
    {
        _CheckThread();
        // A reentrant Quit cannot consent to work that has not been shown.
        if (_startingIndependent || _admission != Admission::Open)
        {
            return S_FALSE;
        }
        _admission = Admission::Confirming;
        // Cancelling Quit may admit new work, but must not revive a delayed
        // placement from before the confirmation dialog.
        std::lock_guard lock{ _mutex };
        for (auto& [id, slot] : _independent)
        {
            if (slot.view.phase == Presentation::Claimed)
            {
                slot.view.Unbind();
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE ContentManager::FinishQuit(const BOOL confirmed) noexcept
    try
    {
        _CheckThread();
        RETURN_HR_IF(E_ILLEGAL_METHOD_CALL, _admission != Admission::Confirming);
        _admission = confirmed ? Admission::Stopping : Admission::Open;
        if (confirmed)
        {
            // Include expired but not yet swept records. Do not allocate or
            // close a connection with the registry lock held.
            std::array<winrt::guid, _recordLimit> ids{};
            size_t count = 0;
            {
                std::lock_guard lock{ _mutex };
                for (const auto& [id, slot] : _independent)
                {
                    if (slot.phase == IndependentPhase::Available)
                    {
                        ids.at(count++) = id;
                    }
                }
            }
            for (const auto& id : std::span{ ids }.first(count))
            {
                CloseIndependent(id);
            }
        }
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE ContentManager::TryCommitQuit() noexcept
    {
        const auto held = HasIndependentLifetime();
        if (held != S_FALSE)
        {
            return FAILED(held) ? held : S_FALSE;
        }
        // No yield or callout between checking the ledger and fencing launch.
        // Only this dispatcher can add a charge. A worker can only remove one.
        _admission = Admission::Committed;
        return S_OK;
    }

    std::optional<ContentManager::SessionSnapshot> ContentManager::TryGetSessionSnapshot(const winrt::guid sessionId) const
    {
        _CheckThread();
        if (sessionId == winrt::guid{})
        {
            return std::nullopt;
        }

        // Under _mutex only. A provisional, expired or retiring address never
        // falls through to ordinary content. Ordinary session GUIDs can be
        // supplied by settings, so don't pick a winner by hash iteration order.
        const auto findRecord = [&](const uint64_t now) {
            if (const auto slot = _independent.find(sessionId); slot != _independent.end())
            {
                return _available(slot->second, now) ? _content.find(slot->second.contentId) : _content.end();
            }
            auto found = _content.end();
            for (auto it = _content.begin(); it != _content.end(); ++it)
            {
                if (it->second.sessionId == sessionId)
                {
                    if (found != _content.end() || it->second.independent || it->second.agentHelper)
                    {
                        return _content.end();
                    }
                    found = it;
                }
            }
            return found;
        };

        SessionSnapshot result{ sessionId };
        ControlInteractivity content{ nullptr };
        weak_ref<ITerminalConnection> registered;
        uint64_t sequence{};
        {
            const auto now = _now();
            std::lock_guard lock{ _mutex };
            const auto it = findRecord(now);
            if (it == _content.end())
            {
                return std::nullopt;
            }
            result.contentId = it->first;
            content = it->second.core;
            sequence = it->second.paneCreationSequence;
            registered = it->second.restoreConnection;
            if (it->second.independent)
            {
                result.independent.emplace();
            }
        }

        // Projected calls can reenter. Replacement registers the next identity
        // before swapping the core connection; neither address resolves mid-swap.
        const auto core = content.Core();
        const auto connection = core.Connection();
        if (!connection || connection.SessionId() != sessionId || (!result.independent && registered.get() != connection))
        {
            return std::nullopt;
        }
        if (auto& managed = result.independent)
        {
            const auto grid = core.as<IHeadlessControl>();
            managed->finalizedAtMs = grid->FinalizedAtMs();
            managed->drain = grid->HeadlessDrainStatus();
            managed->transport = connection.as<IConptyDrain>()->TransportEnd();
        }
        result.process = SessionProcess::Read(connection);
        if (core.Connection() != connection)
        {
            return std::nullopt;
        }

        const auto now = _now();
        std::lock_guard lock{ _mutex };
        const auto current = findRecord(now);
        if (current == _content.end() || current->first != result.contentId || current->second.paneCreationSequence != sequence)
        {
            return std::nullopt;
        }
        if (auto& managed = result.independent)
        {
            const auto& slot = _independent.at(sessionId);
            const auto& view = slot.view;
            managed->presentation = view.Pinned(now) ? view.phase : Presentation::Unbound;
            managed->generation = view.generation;
            managed->resizing = !slot.resize.expired();
        }
        return result;
    }

    std::vector<winrt::guid> ContentManager::IndependentSessions() const
    {
        _CheckThread();
        std::vector<winrt::guid> ids;
        ids.reserve(_recordLimit);
        const auto now = _now();
        std::lock_guard lock{ _mutex };
        for (const auto& [id, slot] : _independent)
        {
            if (_available(slot, now))
            {
                ids.push_back(id);
            }
        }
        std::sort(ids.begin(), ids.end(), [&](const auto& a, const auto& b) {
            return _independent.at(a).contentId < _independent.at(b).contentId;
        });
        return ids;
    }

    ContentManager::IndependentStart ContentManager::StartIndependent(const IControlSettings& settings,
                                                                      const Windows::Foundation::Collections::ValueSet& recipe,
                                                                      const uint32_t columns,
                                                                      const uint32_t rows)
    {
        _CheckThread();
        THROW_HR_IF(E_ILLEGAL_METHOD_CALL, _startingIndependent || _admission != Admission::Open);
        _startingIndependent = true;
        const auto finish = wil::scope_exit([this]() noexcept { _startingIndependent = false; });
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_READY), _previewRoute && !PreviewReachable());
        THROW_HR_IF(E_INVALIDARG, !settings || !recipe || !winrt::unbox_value_or<bool>(recipe.TryLookup(L"applicationOutputOnly"), false));
        const auto history = settings.as<Microsoft::Terminal::Core::ICoreSettings>().HistorySize();
        THROW_HR_IF(E_INVALIDARG, !columns || columns > SHRT_MAX || !rows || rows > SHRT_MAX || history < 0 || history > SHRT_MAX);
        THROW_HR_IF(E_INVALIDARG, rows + gsl::narrow_cast<uint32_t>(history) > SHRT_MAX);
        const auto cells = columns * (2ull * rows + gsl::narrow_cast<uint32_t>(history));
        const auto reservation = winrt::make_self<IndependentReservation>();
        reservation->owner = get_weak();
        reservation->ledger = _independentLedger;
        reservation->released.create(wil::EventOptions::ManualReset);
        THROW_IF_FAILED(reservation->SetCellCharge(cells));
#ifdef WT_TEST_COLD_BIND
        if (const auto& root = coldTrace(); root.measurePanel)
        {
            reservation->observations = std::make_shared<ColdBindTrace>();
            auto& trace = *reservation->observations;
            trace.ownerThread = root.ownerThread;
            trace.manual = root.manual;
            trace.measurePanel = true;
            trace.validate = root.validate;
        }
#endif

        const auto token = reservation.as<::IUnknown>();
        const ConptyConnection connection;
        connection.Initialize(recipe);
        const auto sessionId = connection.SessionId();
        const auto launch = connection.as<IConptyLaunch>();
        const auto drain = connection.as<IConptyDrain>();
        THROW_HR_IF(E_INVALIDARG, sessionId == winrt::guid{} || drain->TransportEnd() != DrainStatus::Pending);
        winrt::check_hresult(connection.as<::Microsoft::Terminal::IHeadlessLifetime>()->RetainReservation(token.get()));

        const ControlInteractivity content{ settings, settings.as<IControlAppearance>(), connection };
        const auto id = content.Id();
        const auto core = content.Core();
        const auto grid = core.as<IHeadlessControl>();
        // Older controls accept the lifetime token but do not account for
        // deferred or replacement buffers. Reject them before process creation.
        THROW_HR_IF(E_NOINTERFACE, !core.try_as<IHeadlessResize>());
        winrt::check_hresult(core.as<::Microsoft::Terminal::IHeadlessLifetime>()->RetainReservation(token.get()));
        winrt::check_hresult(grid->InitializeGrid(columns, rows, gsl::narrow_cast<uint32_t>(history)));

        // Subscribe before Start: a fast exit can finalize a provisional slot.
        // Only retain the first timestamp, never the time of a later lookup.
        core.ConnectionStateChanged([weak = get_weak(), sessionId, id](const Windows::Foundation::IInspectable& sender, auto&&) {
            const auto at = sender.as<IHeadlessControl>()->FinalizedAtMs();
            if (const auto owner = weak.get(); owner && at)
            {
                std::lock_guard lock{ owner->_mutex };
                const auto it = owner->_independent.find(sessionId);
                if (it != owner->_independent.end() && it->second.contentId == id && it->second.phase != IndependentPhase::Retiring && !it->second.finalizedAtMs)
                {
                    it->second.finalizedAtMs = at;
                }
            }
        });
        _ensureRetentionTimer();

        // Reserve the cleanup handoff before starting the process. Closing a
        // record must not require a fresh allocation on the dispatcher.
        auto cleanup = std::make_unique<IndependentCleanup>();
        cleanup->work.reset(CreateThreadpoolWork(IndependentCleanup::Run, cleanup.get(), nullptr));
        THROW_LAST_ERROR_IF_NULL(cleanup->work);
        TerminalContent entry{ content, {}, 0, 0, {} };
        entry.sessionId = sessionId;
        entry.independent = true;
        {
            std::lock_guard lock{ _mutex };
            constexpr auto conflict = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            THROW_HR_IF(conflict, _content.contains(id) || std::ranges::any_of(_content, [&](const auto& item) { return item.second.sessionId == sessionId; }));
            THROW_HR_IF(conflict, !_independent.emplace(sessionId, IndependentSlot{ id, std::move(cleanup) }).second);
            reservation->sessionId = sessionId;
            reservation->contentId = id;
            _content.emplace(id, std::move(entry));
        }

        IndependentStart result{ 0, {}, reservation->released };
#ifdef WT_TEST_COLD_BIND
        result.observations = reservation->observations;
#endif
        HRESULT startResult = S_OK;
        try
        {
            // Grid allocation and registration can take time. Recheck at the
            // last reversible point, outside both registry and grid locks.
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_READY), _previewRoute && !PreviewReachable());
            connection.Start();
        }
        catch (...)
        {
            startResult = wil::ResultFromCaughtException();
        }
        const auto evidence = launch->GetLaunchEvidence(&result.launch);
        if (FAILED(evidence) || FAILED(startResult) || result.launch.result != S_OK || result.launch.stage != LaunchStage::Ready ||
            !result.launch.rootPid || result.launch.sessionId != sessionId || result.launch.columns != columns || result.launch.rows != rows)
        {
            // Creation may already have happened. Preserve the PID even when
            // the reader failed to initialize. Never retry from a launch recipe.
            const auto failure = FAILED(startResult) ? startResult : evidence;
            if (FAILED(failure) || SUCCEEDED(result.launch.result))
            {
                result.launch.result = FAILED(failure) ? failure : E_UNEXPECTED;
            }
            THROW_HR_IF(E_UNEXPECTED, !_retireIndependent(sessionId, Retirement::StartupFailure, id));
            return result;
        }
        {
            std::lock_guard lock{ _mutex };
            auto& slot = _independent.at(sessionId);
            THROW_HR_IF(E_UNEXPECTED, slot.contentId != id || slot.phase != IndependentPhase::Starting);
            slot.phase = IndependentPhase::Available;
            result.contentId = id;
        }
        return result;
    }

    ControlInteractivity ContentManager::TryLookupIndependent(const winrt::guid& sessionId) const
    {
        _CheckThread();
        const auto now = _now();
        std::lock_guard lock{ _mutex };
        const auto it = _independent.find(sessionId);
        if (it != _independent.end() && _available(it->second, now))
        {
            return _content.at(it->second.contentId).core;
        }
        return nullptr;
    }

    HRESULT ContentManager::GetIndependentFinalScreen(const winrt::guid& sessionId, IFinalScreen** screen) const noexcept
    try
    {
        RETURN_HR_IF_NULL(E_POINTER, screen);
        *screen = nullptr;
        const auto content = TryLookupIndependent(sessionId);
        if (!content)
        {
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }
        return content.Core().as<IHeadlessControl>()->GetFinalScreen(screen);
    }
    CATCH_RETURN()

    bool ContentManager::_expired(const uint64_t finalizedAtMs, const uint64_t now) const noexcept
    {
        return finalizedAtMs && now >= finalizedAtMs && now - finalizedAtMs >= _retentionMs;
    }

    void ContentManager::_ensureRetentionTimer()
    {
        if (!_retentionTimer)
        {
            auto timer = _dispatcher.CreateTimer();
            timer.Interval(std::chrono::milliseconds{ std::clamp(_retentionMs, 1u, 1000u) });
            timer.IsRepeating(true);
            timer.Tick([weak = get_weak()](const auto& sender, auto&&) {
                if (const auto owner = weak.get())
                {
                    owner->SweepIndependent();
                }
                else
                {
                    sender.Stop();
                }
            });
            _retentionTimer = std::move(timer);
        }
        if (!_retentionTimer.IsRunning())
        {
            _retentionTimer.Start();
        }
    }

    uint32_t ContentManager::SweepIndependent(const uint32_t pressureCount)
    {
        _CheckThread();
        struct Candidate
        {
            uint64_t finalizedAtMs;
            uint64_t contentId;
            winrt::guid sessionId;
        };
        std::array<Candidate, _recordLimit> candidates{};
        size_t count = 0;
        bool active = false;
        const auto now = _now();
        {
            std::lock_guard lock{ _mutex };
            for (auto& [sessionId, slot] : _independent)
            {
                active |= slot.phase != IndependentPhase::Retiring;
                if (slot.phase != IndependentPhase::Available || slot.view.Pinned(now))
                {
                    continue;
                }
                if (slot.view.phase != Presentation::Unbound)
                {
                    // An expired claim or a lost host must not pin forever.
                    // Preserve the original finalization time, even on detach.
                    slot.view.Unbind();
                }
                if (slot.finalizedAtMs)
                {
                    candidates.at(count++) = { slot.finalizedAtMs, slot.contentId, sessionId };
                }
            }
        }
        if (!active && _retentionTimer)
        {
            _retentionTimer.Stop();
        }
        auto eligible = std::span{ candidates }.first(count);
        std::ranges::sort(eligible, [](const auto& a, const auto& b) {
            return std::tie(a.finalizedAtMs, a.contentId) < std::tie(b.finalizedAtMs, b.contentId);
        });
        uint32_t retired = 0;
        for (const auto& candidate : eligible)
        {
            if (retired >= pressureCount && !_expired(candidate.finalizedAtMs, now))
            {
                break;
            }
            if (_retireIndependent(candidate.sessionId, Retirement::Sweep, candidate.contentId))
            {
                ++retired;
            }
        }
        return retired;
    }

    // The worker owns the resize, not the page. Close removes the route
    // immediately, but the connection must not be cancelled or closed while
    // ResizeGrid is using its signal pipe. The last reference submits cleanup
    // even when the destination and the async result have both gone away.
    struct ContentManager::IndependentResize
    {
        winrt::com_ptr<IHeadlessResize> grid;
        winrt::com_ptr<IMeasuredResize> measured;
        std::weak_ptr<IndependentWindow> destination;
        std::atomic<bool> withdrawn{};
        std::unique_ptr<IndependentCleanup> deferred;

        ~IndependentResize()
        {
            if (deferred)
            {
                SubmitThreadpoolWork(deferred.release()->work.get());
            }
        }

        static Windows::Foundation::IAsyncOperation<int32_t> Run(std::shared_ptr<IndependentResize> request, GridFit fit)
        {
            // A stored async result must not keep the slot busy after completion.
            const auto active = std::move(request);
            co_await winrt::resume_background();
            const auto lost = [&] { return active->withdrawn.load() || active->destination.expired(); };
            if (lost())
            {
                co_return RO_E_CLOSED;
            }
            const auto hr = active->measured ? active->measured->ResizeMeasuredGrid(fit) : active->grid->ResizeGrid(fit.columns, fit.rows);
            co_return lost() ? RO_E_CLOSED : hr;
        }
    };

    bool ContentManager::CloseIndependent(const winrt::guid& sessionId)
    {
        _CheckThread();
        return _retireIndependent(sessionId, Retirement::Close);
    }

    bool ContentManager::CloseIndependentView(const IndependentBinding& binding)
    {
        _CheckThread();
        return _retireIndependent(binding.sessionId, Retirement::Close, binding.contentId, &binding);
    }

    bool ContentManager::_retireIndependent(const winrt::guid& sessionId, const Retirement reason, const uint64_t contentId, const IndependentBinding* binding)
    {
        const auto expected = reason == Retirement::StartupFailure ? IndependentPhase::Starting : IndependentPhase::Available;
        const auto now = _now();
        decltype(_content)::node_type node;
        std::unique_ptr<IndependentCleanup> cleanup;
        std::shared_ptr<IndependentResize> resize;
        {
            std::lock_guard lock{ _mutex };
            const auto it = _independent.find(sessionId);
            if (it == _independent.end())
            {
                return false;
            }
            auto& slot = it->second;
            if (slot.phase != expected || (contentId && slot.contentId != contentId) ||
                (binding && (!slot.Matches(*binding) || !slot.view.Pinned(now))))
            {
                return false;
            }
            // Selection for a sweep is not a retirement right. Only explicit
            // close (including confirmed Quit) can withdraw a current pin.
            if (reason == Retirement::Sweep && (!slot.finalizedAtMs || slot.view.Pinned(now)))
            {
                return false;
            }
            resize = slot.resize.lock();
            if (resize)
            {
                resize->withdrawn.store(true);
            }
            slot.view.Unbind();
            slot.phase = IndependentPhase::Retiring;
            node = _content.extract(slot.contentId);
            cleanup = std::move(slot.cleanup);
        }
        cleanup->content = std::move(node.mapped().core);
        if (resize)
        {
            resize->deferred = std::move(cleanup);
        }
        else
        {
            SubmitThreadpoolWork(cleanup.release()->work.get());
        }
        return true;
    }

    void CALLBACK ContentManager::IndependentCleanup::Run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) noexcept
    {
        // Access was withdrawn before publication. Even on timeout this worker
        // retains the content until Close joins, never the owner dispatcher.
        const auto hr = RoInitialize(RO_INIT_MULTITHREADED);
        const auto uninitialize = wil::scope_exit([hr]() noexcept {
            if (SUCCEEDED(hr))
            {
                RoUninitialize();
            }
        });
        const std::unique_ptr<IndependentCleanup> cleanup{ static_cast<IndependentCleanup*>(context) };
        try
        {
            const auto connection = cleanup->content.Core().Connection();
            if (connection && connection.State() == ConnectionState::Connected)
            {
                const auto drain = connection.as<IConptyDrain>();
                LOG_IF_FAILED(drain->CancelAndWait(5000));
            }
        }
        CATCH_LOG();
        try
        {
            cleanup->content.Close();
        }
        CATCH_LOG();
    }

    ControlInteractivity ContentManager::CreateCore(const Microsoft::Terminal::Control::IControlSettings& settings,
                                                    const IControlAppearance& unfocusedAppearance,
                                                    const TerminalConnection::ITerminalConnection& connection)
    {
        return CreateAgentCliCore(settings, unfocusedAppearance, connection, {});
    }

    ControlInteractivity ContentManager::CreateAgentCliCore(const Microsoft::Terminal::Control::IControlSettings& settings,
                                                            const IControlAppearance& unfocusedAppearance,
                                                            const TerminalConnection::ITerminalConnection& connection,
                                                            const winrt::hstring& providerId,
                                                            const std::string& nativeAgentLaunchLocation)
    {
        const auto sessionId = connection ? connection.SessionId() : winrt::guid{};
        if (connection)
        {
            // Reject before constructing a second ControlCore: even destroying
            // that temporary control would close the original live connection.
            std::lock_guard lock{ _mutex };
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), _independent.contains(sessionId));
        }
        const auto createdAtMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                          std::chrono::system_clock::now().time_since_epoch())
                                                          .count());
        ControlInteractivity content{ settings, unfocusedAppearance, connection };
        content.Closed({ get_weak(), &ContentManager::_closedHandler });
        const auto id = content.Id();

        {
            std::lock_guard lock{ _mutex };
            // Registration is the commit point. Content creation can reenter.
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), _independent.contains(sessionId));
            auto& entry = _content.emplace(id, TerminalContent{ content, providerId, createdAtMs, ++_nativeAgentPaneCreationSequence, nativeAgentLaunchLocation }).first->second;
            entry.sessionId = sessionId;
            if (connection)
            {
                entry.restoreConnection = winrt::make_weak(connection);
                if (const auto pending = _pendingCopilotResumeReceivers.find(sessionId);
                    pending != _pendingCopilotResumeReceivers.end() && pending->second.connection.get() == connection)
                {
                    entry.copilotResumeReceiver = std::move(pending->second);
                    _pendingCopilotResumeReceivers.erase(pending);
                }
            }
        }
        // ControlCore delivers parsed output outside its terminal write lock.
        // This content-owned subscriber runs before any UI-thread dispatch and
        // remains attached when the same content moves between tabs/windows.
        content.Core().VtSequenceReceived([weakThis = get_weak(), id = content.Id()](const winrt::Windows::Foundation::IInspectable& sender, const winrt::hstring& sequence) {
            constexpr std::wstring_view prefix = L"osc:7577;";
            if (std::wstring_view{ sequence }.starts_with(prefix))
            {
                if (const auto manager = weakThis.get())
                {
                    if (const auto source = sender.try_as<ITerminalConnection>())
                    {
                        manager->ReceiveCopilotResumeReport(id, source, winrt::to_string(std::wstring_view{ sequence }.substr(prefix.size())));
                    }
                }
            }
        });

        return content;
    }

    ControlInteractivity ContentManager::TryLookupCore(uint64_t id)
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(id);
        return it != _content.end() && !it->second.independent ? it->second.core : ControlInteractivity{ nullptr };
    }

    void ContentManager::RegisterCopilotResumeReports(const ITerminalConnection& connection, const winrt::hstring& providerId, std::string token)
    {
        const auto provider = ::Microsoft::Terminal::Settings::Model::AgentRegistry::CanonicalNativeAgentProviderId(providerId);
        if (provider != L"copilot")
        {
            return; // No other provider admission rule is enabled.
        }
        std::lock_guard lock{ _mutex };
        CopilotResumeRegistration registration{ winrt::make_weak(connection), ::Microsoft::Terminal::CopilotResume::Receiver{ std::move(token) }, winrt::hstring{ provider } };
        std::erase_if(_pendingCopilotResumeReceivers, [](const auto& entry) { return !entry.second.connection.get(); });
        _pendingCopilotResumeReceivers.insert_or_assign(connection.SessionId(), std::move(registration));
    }

    void ContentManager::ReceiveCopilotResumeReport(const uint64_t contentId, const ITerminalConnection& connection, const std::string_view report)
    {
        std::lock_guard lock{ _mutex };
        const auto found = _content.find(contentId);
        if (found == _content.end() || found->second.restoreConnection.get() != connection)
        {
            return;
        }
        // The ConPTY reader can deliver the first report before Start marks
        // the connection Connected. The registered lifetime is already fenced.
        const auto state = connection.State();
        if (state != ConnectionState::Connecting && state != ConnectionState::Connected)
        {
            return;
        }
        auto& content = found->second;
        if (!content.copilotResumeReceiver)
        {
            if (const auto pending = _pendingCopilotResumeReceivers.find(connection.SessionId());
                pending != _pendingCopilotResumeReceivers.end() && pending->second.connection.get() == connection)
            {
                content.copilotResumeReceiver = std::move(pending->second);
                _pendingCopilotResumeReceivers.erase(pending);
            }
        }
        if (!content.copilotResumeReceiver || content.copilotResumeReceiver->connection.get() != connection)
        {
            return;
        }
        const auto identity = content.copilotResumeReceiver->receiver.Receive(report);
        if (identity)
        {
            content.agentRestoreState = {
                identity->sessionId.empty() ? NativeAgentRestoreState::Kind::Withdrawn : NativeAgentRestoreState::Kind::Exact,
                identity->sessionId,
                identity->cwd,
                content.copilotResumeReceiver->providerId
            };
        }
    }

    ContentManager::NativeAgentRestoreState ContentManager::AgentRestoreStateForContent(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        if (const auto found = _content.find(contentId); found != _content.end())
        {
            const auto& content = found->second;
            if (content.copilotResumeReceiver &&
                content.copilotResumeReceiver->connection.get() == content.core.Core().Connection())
            {
                return content.agentRestoreState;
            }
        }
        return {};
    }

    winrt::hstring ContentManager::NativeAgentProviderId(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(contentId);
        return it == _content.end() ? winrt::hstring{} :
               !it->second.explicitNativeAgentProviderId.empty() ?
                   it->second.explicitNativeAgentProviderId : it->second.nativeAgentProviderId;
    }

    winrt::hstring ContentManager::NativeAgentProviderIdForPane(const winrt::guid& paneId) const
    {
        std::lock_guard lock{ _mutex };
        for (const auto& [id, content] : _content)
        {
            if (content.independent)
            {
                continue;
            }
            const auto connection = content.core.Core().Connection();
            if (connection && connection.SessionId() == paneId)
            {
                return !content.explicitNativeAgentProviderId.empty() ?
                           content.explicitNativeAgentProviderId : content.nativeAgentProviderId;
            }
        }
        return {};
    }

    bool ContentManager::_UsesNativeAgentFallback(const TerminalContent& content) const noexcept
    {
        const auto& provider = content.explicitNativeAgentProviderId.empty() ?
                                   content.nativeAgentProviderId :
                                   content.explicitNativeAgentProviderId;
        return !content.agentHelper && !provider.empty() &&
               (!_nativeAgentSessionEventsEnabled || !::Microsoft::Terminal::Settings::Model::AgentRegistry::SupportsSessionHooks(provider));
    }

    bool ContentManager::UsesNativeAgentFallback(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(contentId);
        return it != _content.end() && _UsesNativeAgentFallback(it->second);
    }

    std::optional<ContentManager::NativeAgentObservationIdentity> ContentManager::NativeAgentObservationForContent(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(contentId);
        if (it == _content.end() || it->second.agentHelper || it->second.observation.modeEpoch == 0)
        {
            return std::nullopt;
        }
        return it->second.observation;
    }

    uint64_t ContentManager::NativeAgentOwnerGenerationForContent(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(contentId);
        return it == _content.end() ? 0 : it->second.ownerGeneration;
    }

    void ContentManager::RecordNativeAgentProgramPublication(const uint64_t contentId, const uint64_t modeEpoch, const std::optional<uint64_t> revision)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end() && it->second.observation.modeEpoch == modeEpoch)
        {
            auto& identity = it->second.observation;
            if (revision)
            {
                identity.publishedProgramRevision = std::max(identity.publishedProgramRevision, *revision);
            }
            else
            {
                // Fence even an in-flight sessions/list response for the retired foreground.
                identity.retiredProgramRevision = identity.publishedProgramRevision;
            }
        }
    }

    bool ContentManager::MatchesNativeAgentProgramAuthority(const uint64_t contentId, const uint64_t modeEpoch, const uint64_t receiverGeneration, const uint64_t sinceRevision) const
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(contentId);
        if (it == _content.end())
        {
            return false;
        }
        const auto& content = it->second;
        const auto& identity = content.observation;
        return modeEpoch != 0 && identity.modeEpoch == modeEpoch &&
               identity.receiverGeneration == receiverGeneration &&
               content.observationOwnerGeneration == content.ownerGeneration &&
               sinceRevision > identity.retiredProgramRevision;
    }

    bool ContentManager::BeginProgramBadgeCandidate(const uint64_t contentId, const uint64_t modeEpoch, const uint64_t revision)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end())
        {
            auto& identity = it->second.observation;
            if (identity.modeEpoch == modeEpoch && revision > identity.retiredProgramRevision &&
                (!identity.programBadgeCandidate || revision > *identity.programBadgeCandidate))
            {
                identity.programBadgeCandidate = revision;
                identity.programBadgeApproved.reset();
                return true;
            }
        }
        return false;
    }

    void ContentManager::ResolveProgramBadgeCandidate(const uint64_t contentId, const NativeAgentObservationIdentity& expected, const uint64_t revision, const bool approved, const bool active)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end())
        {
            auto& content = it->second;
            auto& identity = content.observation;
            if (it->second.observationOwnerGeneration == it->second.ownerGeneration &&
                identity.modeEpoch == expected.modeEpoch && identity.receiverGeneration == expected.receiverGeneration)
            {
                if (identity.programBadgeCandidate == revision && revision > identity.retiredProgramRevision)
                {
                    identity.programBadgeApproved = active;
                }
                if (identity.retiredPendingBadgeCandidate == revision)
                {
                    identity.retiredPendingBadgeCandidate.reset();
                    if (approved)
                    {
                        content.retiredProgressReceipt = content.LegacyProgressFence();
                    }
                    content.pendingRetiredProgressReceipt.reset();
                }
            }
        }
    }

    uint64_t ContentManager::NativeAgentProgressReceipt(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(contentId);
        return it == _content.end() ? 0 : it->second.progressReceipt;
    }

    bool ContentManager::ClaimNativeAgentProgressReceipt(const uint64_t contentId, const uint64_t receipt)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId);
            it != _content.end() && receipt > it->second.publishedProgressReceipt &&
            receipt > it->second.LegacyProgressFence().value_or(0))
        {
            it->second.publishedProgressReceipt = receipt;
            return true;
        }
        return false;
    }

    void ContentManager::RetireNativeAgentBadge(const uint64_t contentId, const uint64_t modeEpoch, const uint64_t promptProgressReceipt)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end() && it->second.observation.modeEpoch == modeEpoch)
        {
            auto& content = it->second;
            auto& identity = content.observation;
            if (identity.programBadgeCandidate && identity.programBadgeApproved != false)
            {
                if (identity.programBadgeApproved.has_value())
                {
                    content.retiredProgressReceipt = promptProgressReceipt;
                    content.pendingRetiredProgressReceipt.reset();
                }
                else
                {
                    content.pendingRetiredProgressReceipt = promptProgressReceipt;
                }
                if (content.progressReceipt == promptProgressReceipt)
                {
                    content.parsedProgress.reset();
                }
                identity.retiredPendingBadgeCandidate = identity.programBadgeApproved.has_value() ? std::nullopt : identity.programBadgeCandidate;
            }
            identity.programBadgeCandidate.reset();
            identity.programBadgeApproved.reset();
        }
    }

    bool ContentManager::SuppressesNativeAgentLegacyBadge(const uint64_t contentId, const uint64_t receiverGeneration, const bool includeRetiredProgress) const
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end())
        {
            const auto& content = it->second;
            const auto& identity = content.observation;
            return (includeRetiredProgress && content.LegacyProgressFence() == content.progressReceipt) ||
                   (identity.receiverGeneration == receiverGeneration &&
                    content.observationOwnerGeneration == content.ownerGeneration &&
                    identity.programBadgeCandidate && identity.programBadgeApproved != false);
        }
        return false;
    }

    bool ContentManager::SuppressesNativeAgentLegacyPercent(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(contentId);
        if (it != _content.end())
        {
            const auto fence = it->second.LegacyProgressFence();
            return fence && it->second.progressValueReceipt <= *fence;
        }
        return false;
    }

    bool ContentManager::HasPendingProgramBadgeCandidate(const uint64_t contentId, const uint64_t receiverGeneration, const uint64_t modeEpoch, const uint64_t revision) const
    {
        std::lock_guard lock{ _mutex };
        const auto it = _content.find(contentId);
        if (it == _content.end())
        {
            return false;
        }
        const auto& content = it->second;
        const auto& identity = content.observation;
        return identity.receiverGeneration == receiverGeneration && identity.modeEpoch == modeEpoch &&
               content.observationOwnerGeneration == content.ownerGeneration &&
               ((identity.programBadgeCandidate == revision && !identity.programBadgeApproved.has_value()) ||
                identity.retiredPendingBadgeCandidate == revision);
    }

    std::optional<ContentManager::NativeAgentObservationIdentity> ContentManager::RecordNativeAgentProgress(
        const uint64_t contentId,
        const winrt::guid& paneId,
        const uint64_t progressState,
        const uint64_t ownerGeneration,
        uint64_t* const receipt,
        const bool replacesPercent)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId);
            it != _content.end() && !it->second.independent && !it->second.agentHelper && progressState <= 4 &&
            it->second.ownerGeneration == ownerGeneration)
        {
            if (const auto connection = it->second.core.Core().Connection();
                connection && connection.SessionId() == paneId)
            {
                ++it->second.progressReceipt;
                if (replacesPercent)
                {
                    it->second.progressValueReceipt = it->second.progressReceipt;
                }
                if (receipt)
                {
                    *receipt = it->second.progressReceipt;
                }
                it->second.parsedProgress = std::pair{ paneId, progressState };
                if (it->second.observation.modeEpoch != 0 &&
                    it->second.observationOwnerGeneration == it->second.ownerGeneration)
                {
                    return it->second.observation;
                }
            }
        }
        return std::nullopt;
    }

    std::optional<uint64_t> ContentManager::NativeAgentProgressForContent(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end() && it->second.parsedProgress)
        {
            if (const auto connection = it->second.core.Core().Connection();
                connection && connection.SessionId() == it->second.parsedProgress->first)
            {
                return it->second.parsedProgress->second;
            }
        }
        return std::nullopt;
    }

    void ContentManager::SetExplicitNativeAgentProvider(const uint64_t contentId, const winrt::hstring& providerId)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end())
        {
            it->second.explicitNativeAgentProviderId = providerId;
        }
    }

    bool ContentManager::RefineNativeAgentLaunchLocation(
        const uint64_t contentId, const winrt::hstring& providerId, const std::string& location)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId);
            it != _content.end() && !location.empty() && !it->second.agentHelper &&
            !it->second.nativeAgentProviderId.empty() &&
            ::Microsoft::Terminal::Settings::Model::AgentRegistry::AgentIdEquals(it->second.nativeAgentProviderId, providerId) &&
            it->second.nativeAgentLaunchLocation.empty() && it->second.observation.agentSessionId.empty() &&
            it->second.observation.qualifiedSessionId.empty() &&
            (it->second.observation.location.empty() || it->second.observation.location == location))
        {
            it->second.nativeAgentLaunchLocation = location;
            if (it->second.observation.modeEpoch != 0)
            {
                it->second.observation.location = location;
            }
            return true;
        }
        return false;
    }

    void ContentManager::ConfirmNativeAgentOwner(
        const uint64_t contentId,
        const winrt::hstring& providerId,
        const std::string& sessionId,
        const std::string& location)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId);
            it != _content.end() && !it->second.agentHelper && !providerId.empty() && !sessionId.empty())
        {
            _ConfirmNativeAgentOwner(it->second, providerId, sessionId, location);
            const auto& identity = it->second.observation;
            const auto& observedSession = identity.agentSessionId.empty() ? identity.qualifiedSessionId : identity.agentSessionId;
            const auto& observedLocation = identity.location.empty() ? identity.qualifiedLocation : identity.location;
            if (!::Microsoft::Terminal::Settings::Model::AgentRegistry::AgentIdEquals(identity.providerId, providerId) ||
                observedSession != sessionId ||
                (!observedLocation.empty() && !location.empty() && observedLocation != location))
            {
                it->second.observationOwnerGeneration.reset();
            }
        }
    }

    void ContentManager::_FenceReplacedNativeAgentProgress(TerminalContent& content)
    {
        const auto& identity = content.observation;
        if (content.LegacyProgressFence() ||
            (identity.programBadgeCandidate && identity.programBadgeApproved != false))
        {
            // An old masked receipt and its value cannot become the replacement's progress.
            content.retiredProgressReceipt = content.progressReceipt;
            content.pendingRetiredProgressReceipt.reset();
            content.parsedProgress.reset();
        }
    }

    void ContentManager::_ConfirmNativeAgentOwner(
        TerminalContent& content,
        const winrt::hstring& providerId,
        const std::string& sessionId,
        const std::string& location)
    {
        if (providerId.empty() || sessionId.empty())
        {
            return;
        }
        content.observation.advisoryHistoryKey = {};
        auto& owner = content.lastConfirmedOwner;
        const auto changed = !owner.sessionId.empty() &&
                             (!::Microsoft::Terminal::Settings::Model::AgentRegistry::AgentIdEquals(owner.providerId, providerId) ||
                              owner.sessionId != sessionId ||
                              (!owner.location.empty() && !location.empty() && owner.location != location));
        if (changed)
        {
            _FenceReplacedNativeAgentProgress(content);
            content.parsedProgress.reset();
            ++content.ownerGeneration;
        }
        // Observation resets are routing changes, not evidence that the OSC owner changed.
        if (changed || owner.sessionId.empty())
        {
            owner = { providerId, sessionId, location };
        }
        else if (!location.empty())
        {
            owner.location = location;
        }
    }

    ContentManager::NativeAgentObservationIdentity ContentManager::AdmitNativeAgentObservation(
        const uint64_t contentId,
        const uint64_t windowId,
        const std::string& tabId,
        const std::string& agentSessionId,
        const std::string& location,
        const bool reset,
        const uint64_t receiverGeneration,
        const winrt::hstring& hookProviderId)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end() && !it->second.agentHelper)
        {
            const auto provider = _nativeAgentSessionEventsEnabled && !hookProviderId.empty() && !agentSessionId.empty() ?
                                      hookProviderId :
                                  it->second.explicitNativeAgentProviderId.empty() || agentSessionId.empty() ?
                                      it->second.nativeAgentProviderId :
                                      it->second.explicitNativeAgentProviderId;
            if (provider.empty())
            {
                return {};
            }
            auto& identity = it->second.observation;
            const auto& observationLocation = location.empty() ? it->second.nativeAgentLaunchLocation : location;
            // A launch-location fallback is not a newly confirmed execution source.
            _ConfirmNativeAgentOwner(it->second, provider, agentSessionId, location);
            if (reset || identity.modeEpoch == 0 || identity.providerId != provider ||
                identity.windowId != windowId || identity.tabId != tabId ||
                identity.agentSessionId != agentSessionId || identity.location != observationLocation ||
                identity.receiverGeneration != receiverGeneration)
            {
                if (identity.modeEpoch != 0 && it->second.observationOwnerGeneration == it->second.ownerGeneration)
                {
                    _FenceReplacedNativeAgentProgress(it->second);
                }
                const auto retainQualified = identity.providerId == provider &&
                    (agentSessionId.empty() ? identity.agentSessionId.empty() : identity.qualifiedSessionId == agentSessionId) &&
                    (observationLocation.empty() || identity.qualifiedLocation == observationLocation);
                auto qualifiedSessionId = retainQualified ? identity.qualifiedSessionId : std::string{};
                auto qualifiedLocation = retainQualified ? identity.qualifiedLocation : std::string{};
                identity = { provider, ++_nativeAgentObservationGeneration, windowId, tabId, agentSessionId, observationLocation, !it->second.observationAdmitted, receiverGeneration, std::move(qualifiedSessionId), std::move(qualifiedLocation), it->second.paneCreatedAtMs, it->second.paneCreationSequence };
                it->second.observationAdmitted = true;
            }
            identity.locationConfirmed = !location.empty();
            it->second.observationOwnerGeneration = it->second.ownerGeneration;
            return identity;
        }
        return {};
    }

    void ContentManager::RetainQualifiedNativeAgentIdentity(
        const uint64_t contentId, const uint64_t modeEpoch, const std::string& sessionId, const std::string& location)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId);
            it != _content.end() && !it->second.agentHelper && modeEpoch != 0 &&
            it->second.observation.modeEpoch == modeEpoch &&
            it->second.observationOwnerGeneration == it->second.ownerGeneration)
        {
            _ConfirmNativeAgentOwner(it->second, it->second.observation.providerId, sessionId, location);
            it->second.observation.qualifiedSessionId = sessionId;
            it->second.observation.qualifiedLocation = location;
            it->second.observationOwnerGeneration = it->second.ownerGeneration;
        }
    }

    void ContentManager::ProjectNativeAgentAdvisoryHistory(
        const uint64_t contentId,
        const uint64_t modeEpoch,
        const uint64_t receiverGeneration,
        Json::Value key)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId);
            it != _content.end() && !it->second.agentHelper && modeEpoch != 0 &&
            it->second.observation.modeEpoch == modeEpoch &&
            it->second.observation.receiverGeneration == receiverGeneration &&
            it->second.observationOwnerGeneration == it->second.ownerGeneration)
        {
            it->second.observation.advisoryHistoryKey = std::move(key);
        }
    }

    void ContentManager::RemoveNativeAgentObservation(const uint64_t contentId)
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end())
        {
            _FenceReplacedNativeAgentProgress(it->second);
            it->second.observation = {};
        }
    }

    void ContentManager::RestartNativeAgentConnectionTracking(const uint64_t contentId, const ITerminalConnection& replacement)
    {
        _CheckThread();
        const auto sessionId = replacement ? replacement.SessionId() : winrt::guid{};
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId); it != _content.end() && !it->second.agentHelper)
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, it->second.independent || _independent.contains(sessionId));
            it->second.sessionId = sessionId;
            it->second.paneCreatedAtMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                                   std::chrono::system_clock::now().time_since_epoch())
                                                                   .count());
            it->second.paneCreationSequence = ++_nativeAgentPaneCreationSequence;
            _FenceReplacedNativeAgentProgress(it->second);
            it->second.observation = {};
            it->second.observationAdmitted = false;
            it->second.completion = {};
            it->second.reportedAgentStatusPaneId.reset();
            it->second.parsedProgress.reset();
            it->second.lastConfirmedOwner = {};
            it->second.copilotResumeReceiver.reset();
            it->second.restoreConnection = replacement ? winrt::make_weak(replacement) : winrt::weak_ref<ITerminalConnection>{};
            it->second.agentRestoreState = {};
            if (_UsesNativeAgentFallback(it->second))
            {
                it->second.explicitNativeAgentProviderId = winrt::hstring{};
                _agentBindings.erase(contentId);
            }
        }
    }

    void ContentManager::SetNativeAgentSessionEventsEnabled(const bool enabled)
    {
        _CheckThread();
        std::lock_guard lock{ _mutex };
        if (_nativeAgentSessionEventsEnabled != enabled)
        {
            for (auto& [id, content] : _content)
            {
                _FenceReplacedNativeAgentProgress(content);
                content.observation = {};
                content.completion = {};
            }
        }
        _nativeAgentSessionEventsEnabled = enabled;
        if (!enabled)
        {
            std::erase_if(_agentBindings, [&](const auto& entry) {
                const auto content = _content.find(entry.first);
                return content == _content.end() || !content->second.agentHelper;
            });
        }
    }

    void ContentManager::MarkAgentHelper(const uint64_t contentId)
    {
        std::lock_guard lock{ _mutex };
        if (const auto content = _content.find(contentId); content != _content.end())
        {
            content->second.agentHelper = true;
        }
    }

    bool ContentManager::AcceptsAgentSessionEvents(const winrt::guid& paneId) const
    {
        std::lock_guard lock{ _mutex };
        if (_independent.contains(paneId))
        {
            return false;
        }
        for (const auto& [id, content] : _content)
        {
            if (content.independent)
            {
                continue;
            }
            const auto connection = content.core.Core().Connection();
            if (connection && connection.SessionId() == paneId)
            {
                return content.agentHelper ||
                       (_nativeAgentSessionEventsEnabled && !_UsesNativeAgentFallback(content));
            }
        }
        return _nativeAgentSessionEventsEnabled;
    }

    void ContentManager::UpdateAgentCompletion(
        const uint64_t contentId,
        const winrt::guid& paneId,
        const std::string_view sessionId,
        const std::string_view providerId,
        const std::string_view status,
        const bool focused)
    {
        _CheckThread();
        bool changed = false;
        {
            std::lock_guard lock{ _mutex };
            const auto it = _content.find(contentId);
            if (it == _content.end() || it->second.independent)
            {
                return;
            }
            const auto connection = it->second.core.Core().Connection();
            if (!connection || connection.SessionId() != paneId)
            {
                return;
            }
            // An unbound native Idle report is still provisional launch metadata.
            if (!sessionId.empty() || status != "Idle")
            {
                it->second.reportedAgentStatusPaneId = paneId;
            }
            changed = it->second.completion.Update(paneId, sessionId, providerId, status, focused);
        }
        if (changed)
        {
            AgentCompletionChanged.raise(paneId);
        }
    }

    bool ContentManager::HasReportedAgentStatus(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId);
            it != _content.end() && it->second.reportedAgentStatusPaneId)
        {
            const auto connection = it->second.core.Core().Connection();
            return connection && connection.SessionId() == *it->second.reportedAgentStatusPaneId;
        }
        return false;
    }

    ContentManager::UnreadAgentCompletionKind ContentManager::UnreadAgentCompletion(const uint64_t contentId) const
    {
        std::lock_guard lock{ _mutex };
        if (const auto it = _content.find(contentId);
            it != _content.end() && it->second.completion.HasUnread())
        {
            const auto& completion = it->second.completion;
            const auto connection = it->second.core.Core().Connection();
            if (connection && connection.SessionId() == completion.paneId)
            {
                return completion.UnreadKind();
            }
        }
        return UnreadAgentCompletionKind::None;
    }

    bool ContentManager::HasUnreadAgentCompletion(
        const winrt::guid& paneId, const std::string_view sessionId, const std::string_view providerId) const
    {
        std::lock_guard lock{ _mutex };
        for (const auto& [id, content] : _content)
        {
            const auto& completion = content.completion;
            if (completion.HasUnread() && completion.paneId == paneId &&
                completion.sessionId == sessionId && completion.providerId == providerId)
            {
                const auto connection = content.core.Core().Connection();
                return connection && connection.SessionId() == paneId;
            }
        }
        return false;
    }

    void ContentManager::MarkAgentCompletionRead(const uint64_t contentId)
    {
        _CheckThread();
        std::optional<winrt::guid> changed;
        {
            std::lock_guard lock{ _mutex };
            if (const auto it = _content.find(contentId); it != _content.end() && it->second.completion.HasUnread())
            {
                it->second.completion.MarkRead();
                changed = it->second.completion.paneId;
            }
        }
        if (changed)
        {
            AgentCompletionChanged.raise(*changed);
        }
    }

    void ContentManager::ResetAgentCompletion(const uint64_t contentId)
    {
        _CheckThread();
        std::optional<winrt::guid> changed;
        {
            std::lock_guard lock{ _mutex };
            if (const auto it = _content.find(contentId); it != _content.end())
            {
                if (it->second.completion.unread)
                {
                    changed = it->second.completion.paneId;
                }
                it->second.completion = {};
            }
        }
        if (changed)
        {
            AgentCompletionChanged.raise(*changed);
        }
    }

    void ContentManager::UpdateKeepRunningTab(const winrt::TerminalApp::Tab& tab)
    {
        _CheckThread();
        std::erase_if(_keepRunningTabs, [](const auto& entry) {
            return !entry.second.get();
        });
        const auto impl = winrt::get_self<implementation::Tab>(tab);
        if (impl->KeepRunning() && impl->CanKeepRunning())
        {
            _keepRunningTabs.insert_or_assign(impl->StableId(), winrt::make_weak(tab));
        }
        else
        {
            const auto it = _keepRunningTabs.find(impl->StableId());
            if (it != _keepRunningTabs.end() && it->second.get() == tab)
            {
                _keepRunningTabs.erase(it);
            }
        }
        try
        {
            KeepRunningTabsChanged.raise(*this, nullptr);
        }
        CATCH_LOG()
    }

    bool ContentManager::IsPaneKeepRunning(const winrt::guid& paneId) const
    {
        _CheckThread();
        if (paneId == winrt::guid{})
        {
            return false;
        }
        for (const auto& [_, weakTab] : _keepRunningTabs)
        {
            if (const auto tab = weakTab.get())
            {
                const auto impl = winrt::get_self<implementation::Tab>(tab);
                if (const auto root = impl->GetRootPane();
                    impl->KeepRunning() && root && root->FindPaneBySessionId(paneId))
                {
                    return true;
                }
            }
        }
        return false;
    }

    void ContentManager::Detach(const Microsoft::Terminal::Control::TermControl& control)
    {
        const auto contentId{ control.ContentId() };
        if (const auto& content{ TryLookupCore(contentId) })
        {
            control.Detach();
        }
    }

    void ContentManager::_closedHandler(const winrt::Windows::Foundation::IInspectable& sender,
                                        const winrt::Windows::Foundation::IInspectable&)
    {
        if (const auto& content{ sender.try_as<winrt::Microsoft::Terminal::Control::ControlInteractivity>() })
        {
            const auto& contentId{ content.Id() };
            std::optional<NativeAgentObservationIdentity> retired;
            std::optional<winrt::guid> unreadPane;
            {
                std::lock_guard lock{ _mutex };
                if (const auto found = _content.find(contentId); found != _content.end())
                {
                    if (_UsesNativeAgentFallback(found->second) && found->second.observation.modeEpoch != 0)
                    {
                        retired = found->second.observation;
                    }
                    if (found->second.completion.unread)
                    {
                        unreadPane = found->second.completion.paneId;
                    }
                }
                _content.erase(contentId);
            }
            if (retired)
            {
                Json::Value event;
                event["type"] = "event";
                event["method"] = "native_agent_observation";
                auto& params = event["params"];
                params["kind"] = "removed";
                params["pane_id"] = winrt::to_string(::Microsoft::Console::Utils::GuidToPlainString(content.Core().Connection().SessionId()));
                params["provider_id"] = winrt::to_string(retired->providerId);
                params["window_id"] = Json::UInt64{ retired->windowId };
                params["tab_id"] = retired->tabId;
                params["mode_epoch"] = Json::UInt64{ retired->modeEpoch };
                if (retired->receiverGeneration != 0)
                {
                    params["receiver_generation"] = Json::UInt64{ retired->receiverGeneration };
                }
                if (!retired->agentSessionId.empty())
                {
                    params["agent_session_id"] = retired->agentSessionId;
                    const auto& source = retired->location;
                    if (source == "Host")
                    {
                        params["location"] = "Host";
                    }
                    else if (source.starts_with("wsl:") && source.size() > 4)
                    {
                        params["location"]["Wsl"]["distro"] = source.substr(4);
                    }
                }
                Json::StreamWriterBuilder writer;
                writer["indentation"] = "";
                DetachedSessionEvent.raise(*this, winrt::to_hstring(Json::writeString(writer, event)));
            }
            LOG_HR_IF(E_ABORT, !_dispatcher.TryEnqueue([weak = get_weak(), contentId, unreadPane]() {
                if (const auto self = weak.get())
                {
                    self->_agentBindings.erase(contentId);
                    if (unreadPane)
                    {
                        self->AgentCompletionChanged.raise(*unreadPane);
                    }
                }
            }));
        }
    }

    void ContentManager::_CheckThread() const
    {
        THROW_HR_IF(RPC_E_WRONG_THREAD, !_dispatcher || !_dispatcher.HasThreadAccess());
    }

    winrt::hstring ContentManager::AgentSessionEvent(const uint64_t contentId)
    {
        _CheckThread();
        const auto it = _agentBindings.find(contentId);
        return it == _agentBindings.end() ? winrt::hstring{} : it->second.eventJson;
    }

    void ContentManager::OnPaneAgentSessionChanged(const winrt::hstring& eventJson)
    {
        _CheckThread();
        Json::Value event;
        Json::CharReaderBuilder reader;
        std::string errors;
        std::istringstream stream{ winrt::to_string(eventJson) };
        if (!Json::parseFromStream(reader, stream, &event, &errors) || !event["params"].isObject())
        {
            THROW_HR(E_INVALIDARG);
        }
        const auto& params = event["params"];
        const auto name = params.get("event", "").asString();
        const auto ended = name == "agent.session.end" || name == "agent.session.stopped";
        const auto started = name == "agent.session.start" || name == "agent.session.started";
        const auto prompt = name == "agent.prompt.submit";
        const auto unbound = name == "agent.session.unbind";
        if (!ended && !started && !prompt && !unbound)
        {
            return;
        }
        const auto& payload = params["payload"];
        const auto paneOwner = payload.isObject() ? payload.get("pane_owner", Json::Value{}) : Json::Value{};
        if (params.get("agent", params.get("cli_source", "")).asString() == "opencode" &&
            paneOwner.isBool() && !paneOwner.asBool())
        {
            return;
        }
        const auto paneId = params.get("pane_id", "").asString();
        if (paneId.empty())
        {
            return; // Unattributed hooks must never bind the focused pane.
        }
        const auto text = winrt::to_hstring(paneId);
        const winrt::guid sessionId = paneId.starts_with('{') ?
                                          ::Microsoft::Console::Utils::GuidFromString(text.c_str()) :
                                          ::Microsoft::Console::Utils::GuidFromPlainString(text.c_str());
        if (!AcceptsAgentSessionEvents(sessionId))
        {
            return;
        }
        const auto agentSessionId = winrt::to_hstring(params.get("agent_session_id", "").asString());
        const auto agent = winrt::to_hstring(params.get("agent", params.get("cli_source", "")).asString());
        if ((!ended || unbound) && (agentSessionId.empty() || std::wstring_view{ agentSessionId }.starts_with(L"sidekick-") || agent.empty()))
        {
            return;
        }

        uint64_t contentId{};
        {
            std::lock_guard lock{ _mutex };
            for (const auto& [id, content] : _content)
            {
                if (content.independent)
                {
                    continue;
                }
                const auto connection = content.core.Core().Connection();
                if (connection && connection.SessionId() == sessionId)
                {
                    contentId = id;
                    break;
                }
            }
        }
        if (!contentId)
        {
            return;
        }
        auto& policy = _agentBindings[contentId];
        if (unbound)
        {
            if (agent == L"opencode" && policy.agent == agent && policy.agentSessionId == agentSessionId)
            {
                policy = {};
                ResetAgentCompletion(contentId);
            }
        }
        else if (ended)
        {
            if (agentSessionId.empty() || agentSessionId == policy.agentSessionId)
            {
                policy = {};
                ResetAgentCompletion(contentId);
            }
        }
        else if (!(prompt && agent == L"copilot" && !policy.agentSessionId.empty()))
        {
            policy.agentSessionId = agentSessionId;
            policy.eventJson = eventJson;
            policy.agent = agent;
            std::lock_guard lock{ _mutex };
            if (const auto content = _content.find(contentId);
                content != _content.end() && !content->second.nativeAgentProviderId.empty() &&
                !std::wstring_view{ content->second.nativeAgentProviderId }.starts_with(L"custom:"))
            {
                content->second.nativeAgentProviderId = agent;
            }
        }
    }

    KeptWindowGeometry ContentManager::CaptureKeptWindowGeometry(const winrt::TerminalApp::TerminalPage& owner)
    {
        _CheckThread();
        THROW_HR_IF(E_INVALIDARG, !owner);
        KeptWindowGeometry geometry;
        geometry.bounds = { 0, 0, static_cast<float>(owner.ActualWidth()), static_cast<float>(owner.ActualHeight()) };
        geometry.captureOrdinal = ++_keptGeometryCaptureOrdinal;
        const auto request = winrt::make<LaunchPositionRequest>();
        winrt::get_self<TerminalPage>(owner)->RequestLaunchPosition.raise(owner, request);
        const auto position = request.Position();
        if (position.X && position.Y)
        {
            geometry.position = position;
        }
        return geometry;
    }

    void ContentManager::KeepTab(const winrt::TerminalApp::TerminalPage& owner, const winrt::TerminalApp::Tab& tab, const KeptWindowGeometry* geometry)
    {
        _CheckThread();
        THROW_HR_IF(E_INVALIDARG, !owner || !tab);
        const auto impl = winrt::get_self<Tab>(tab);
        const winrt::guid id{ impl->StableId() };
        THROW_HR_IF(E_ILLEGAL_METHOD_CALL, !impl->KeepRunning() || _keptGroups.contains(id));
        const auto snapshot = geometry ? *geometry : CaptureKeptWindowGeometry(owner);
        _keptGroups.emplace(id, KeptGroup{ owner, tab, snapshot, false, SharedWta::Instance().AcquireKeepRunningLease() });
        _NotifyKeptSessionsChanged();
    }

    bool ContentManager::IsKeptContent(const uint64_t contentId)
    {
        _CheckThread();
        for (const auto& [id, group] : _keptGroups)
        {
            const auto root = winrt::get_self<Tab>(group.tab)->GetRootPane();
            if (root && root->WalkTree([&](const auto& pane) -> std::shared_ptr<Pane> {
                    const auto control = pane->GetTerminalControl();
                    return control && control.ContentId() == contentId ? pane : nullptr;
                }))
            {
                return true;
            }
        }
        return false;
    }

    bool ContentManager::HasKeptSessions()
    {
        _CheckThread();
        return !_keptGroups.empty();
    }

    winrt::guid ContentManager::KeptGroupForPane(const winrt::guid& sessionId)
    {
        _CheckThread();
        if (sessionId != winrt::guid{})
        {
            for (const auto& [id, group] : _keptGroups)
            {
                const auto root = winrt::get_self<Tab>(group.tab)->GetRootPane();
                if (root && root->FindPaneBySessionId(sessionId))
                {
                    return id;
                }
            }
        }
        return {};
    }

    winrt::Windows::Foundation::Collections::IMapView<winrt::guid, winrt::hstring> ContentManager::KeptGroups()
    {
        _CheckThread();
        auto result = winrt::single_threaded_map<winrt::guid, winrt::hstring>();
        for (const auto& [id, group] : _keptGroups)
        {
            if (!group.restoring)
            {
                result.Insert(id, group.tab.Title());
            }
        }
        return result.GetView();
    }

    winrt::Windows::Foundation::Collections::IVectorView<winrt::TerminalApp::TerminalPage> ContentManager::KeptPages()
    {
        _CheckThread();
        std::vector<winrt::TerminalApp::TerminalPage> pages;
        for (const auto& [id, group] : _keptGroups)
        {
            if (std::ranges::find(pages, group.owner) == pages.end())
            {
                pages.emplace_back(group.owner);
            }
        }
        return winrt::single_threaded_vector(std::move(pages)).GetView();
    }

    winrt::Windows::Foundation::Collections::IVectorView<winrt::TerminalApp::Tab> ContentManager::KeptTabs(const winrt::TerminalApp::TerminalPage& owner)
    {
        _CheckThread();
        std::vector<winrt::TerminalApp::Tab> tabs;
        for (const auto& [id, group] : _keptGroups)
        {
            if (group.owner == owner)
            {
                tabs.emplace_back(group.tab);
            }
        }
        return winrt::single_threaded_vector(std::move(tabs)).GetView();
    }

    winrt::TerminalApp::TerminalPage ContentManager::KeptGroupOwner(const winrt::guid& groupId)
    {
        _CheckThread();
        const auto it = _keptGroups.find(groupId);
        return it == _keptGroups.end() ? nullptr : it->second.owner;
    }

    void ContentManager::MarkKeptGroupSelectedOnWindowClose(const winrt::TerminalApp::TerminalPage& owner, const winrt::guid& groupId)
    {
        _CheckThread();
        const auto it = _keptGroups.find(groupId);
        if (it != _keptGroups.end() && it->second.owner == owner && !it->second.restoring)
        {
            it->second.selectedOnWindowClose = true;
        }
    }

    bool ContentManager::WasKeptGroupSelectedOnWindowClose(const winrt::guid& groupId)
    {
        _CheckThread();
        const auto it = _keptGroups.find(groupId);
        return it != _keptGroups.end() && !it->second.restoring && it->second.selectedOnWindowClose;
    }

    winrt::Windows::Foundation::Collections::IVectorView<winrt::TerminalApp::IPaneContent> ContentManager::KeptPanes()
    {
        _CheckThread();
        std::vector<winrt::TerminalApp::IPaneContent> panes;
        for (const auto& [id, group] : _keptGroups)
        {
            if (!group.restoring)
            {
                winrt::get_self<Tab>(group.tab)->GetRootPane()->WalkTree([&](const auto& pane) {
                    if (auto content = pane->GetContent())
                    {
                        panes.emplace_back(std::move(content));
                    }
                });
            }
        }
        return winrt::single_threaded_vector(std::move(panes)).GetView();
    }

    winrt::TerminalApp::Tab ContentManager::BeginReattachKeptGroup(const winrt::guid& groupId)
    {
        _CheckThread();
        const auto it = _keptGroups.find(groupId);
        THROW_HR_IF(E_INVALIDARG, it == _keptGroups.end());
        THROW_HR_IF(E_ILLEGAL_METHOD_CALL, it->second.restoring);
        it->second.restoring = true;
        return it->second.tab;
    }

    winrt::Windows::Foundation::Rect ContentManager::KeptGroupBounds(const winrt::guid& groupId)
    {
        _CheckThread();
        const auto it = _keptGroups.find(groupId);
        THROW_HR_IF(E_INVALIDARG, it == _keptGroups.end());
        return it->second.geometry.bounds;
    }

    winrt::TerminalApp::WindowRequestedArgs ContentManager::KeptWindowRequest(const winrt::Windows::Foundation::Collections::IVectorView<winrt::guid>& groups)
    {
        _CheckThread();
        THROW_HR_IF(E_INVALIDARG, !groups || groups.Size() == 0);
        winrt::Windows::Foundation::Rect bounds{};
        const KeptWindowGeometry* newestPosition{};
        winrt::guid newestGroup{};
        for (const auto& groupId : groups)
        {
            const auto it = _keptGroups.find(groupId);
            THROW_HR_IF(E_INVALIDARG, it == _keptGroups.end());
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, it->second.restoring);
            const auto& saved = it->second.geometry;
            bounds.Width = std::max(bounds.Width, saved.bounds.Width);
            bounds.Height = std::max(bounds.Height, saved.bounds.Height);
            if (saved.position &&
                (!newestPosition || saved.captureOrdinal > newestPosition->captureOrdinal ||
                 (saved.captureOrdinal == newestPosition->captureOrdinal && groupId < newestGroup)))
            {
                newestPosition = &saved;
                newestGroup = groupId;
            }
        }
        winrt::TerminalApp::WindowRequestedArgs request{ winrt::hstring{}, winrt::hstring{}, bounds };
        request.KeptGroupIds(winrt::single_threaded_vector<winrt::guid>(wil::to_vector(groups)));
        if (newestPosition)
        {
            request.KeptLaunchPosition(newestPosition->position);
        }
        return request;
    }

    void ContentManager::CompleteKeptGroupReattach(const winrt::guid& groupId, const bool committed)
    {
        _CheckThread();
        const auto it = _keptGroups.find(groupId);
        THROW_HR_IF(E_INVALIDARG, it == _keptGroups.end() || !it->second.restoring);
        if (committed)
        {
            auto lease = std::move(it->second.lease);
            _keptGroups.erase(it);
            // Allow queued hook events to drain and the restored tab's helper
            // to acquire its lease before the last master reference disappears.
            lease.Retire();
        }
        else
        {
            it->second.restoring = false;
        }
        _NotifyKeptSessionsChanged();
    }

    void ContentManager::NotifyPaneWindowChanged(const winrt::guid& paneId, const uint64_t windowId)
    {
        _CheckThread();
        PaneWindowChanged.raise(paneId, windowId);
    }

    void ContentManager::DiscardKeptGroup(const winrt::guid& groupId)
    {
        _CheckThread();
        const auto it = _keptGroups.find(groupId);
        THROW_HR_IF(E_INVALIDARG, it == _keptGroups.end());
        THROW_HR_IF(E_ILLEGAL_METHOD_CALL, it->second.restoring);
        it->second.restoring = true;
        const auto owner = it->second.owner;
        const auto tab = it->second.tab;
        try
        {
            const auto page = winrt::get_self<TerminalPage>(owner);
            const auto impl = winrt::get_self<Tab>(tab);
            page->_NotifyPanesClosing(impl->GetRootPane());
            page->_NotifyAgentTabClosed(impl->StableId());
        }
        CATCH_LOG()
        auto group = std::move(_keptGroups.at(groupId));
        _keptGroups.erase(groupId);
        _keepRunningTabs.erase(winrt::get_self<Tab>(group.tab)->StableId());
        const auto notify = wil::scope_exit([&]() noexcept {
            group.lease.Retire();
            _NotifyKeptSessionsChanged();
        });
        group.tab.Shutdown();
    }

    void ContentManager::DiscardAllKeptGroups()
    {
        // Closing a tab can synchronously change other groups. Snapshot the IDs
        // and recheck ownership so restored or claimed tabs are never closed.
        for (const auto& group : KeptGroups())
        {
            try
            {
                const auto id = group.Key();
                const auto it = _keptGroups.find(id);
                if (it != _keptGroups.end() && !it->second.restoring)
                {
                    DiscardKeptGroup(id);
                }
            }
            CATCH_LOG()
        }
    }

    std::shared_ptr<ContentManager::IndependentWindow> ContentManager::CreateIndependentWindow(const uint64_t number)
    {
        _CheckThread();
        THROW_HR_IF(E_INVALIDARG, !number);
        THROW_HR_IF(RO_E_CLOSED, _admission != Admission::Open);
        if (_viewOwner == winrt::guid{})
        {
            _viewOwner = ::Microsoft::Console::Utils::CreateGuid();
        }
        auto window = std::make_shared<IndependentWindow>();
        window->_owner = _viewOwner;
        window->_number = number;
        window->_revision = 1;
        return window;
    }

    void ContentManager::InvalidateIndependentLayout(const std::shared_ptr<IndependentWindow>& window, const bool closing)
    {
        _CheckThread();
        THROW_HR_IF(E_INVALIDARG, !window || !window->_revision || window->_owner != _viewOwner);
        THROW_HR_IF(E_BOUNDS, !closing && window->_revision == UINT64_MAX);
        window->_revision = closing ? 0 : window->_revision + 1;
        // Closing a window explicitly closes its bound leaves. A candidate
        // owns nothing, so withdrawal can only cancel its own preparation.
        std::array<winrt::guid, _recordLimit> retire{};
        size_t count = 0;
        {
            std::lock_guard lock{ _mutex };
            for (auto& [id, slot] : _independent)
            {
                auto& view = slot.view;
                if (slot.phase != IndependentPhase::Available || view.target.window.lock() != window)
                {
                    continue;
                }
                if (view.phase == Presentation::Claimed)
                {
                    view.Unbind();
                }
                else if (closing && view.phase == Presentation::Bound)
                {
                    retire.at(count++) = id;
                }
            }
        }
        for (const auto& id : std::span{ retire }.first(count))
        {
            CloseIndependent(id);
        }
    }

    bool ContentManager::IndependentView::Pinned(const uint64_t now) const noexcept
    {
        if (phase == Presentation::Unbound)
        {
            return false;
        }
        const auto window = target.window.lock();
        return window && window->Revision() &&
               (phase == Presentation::Bound || (window->Revision() == target.revision && now - claimedAtMs < _claimLifetimeMs));
    }

    void ContentManager::IndependentView::Unbind() noexcept
    {
        // An abort never creates a new unbound interval. Commit reserves
        // enough generation space for its eventual detach as well.
        auto next = generation;
        if (phase == Presentation::Bound)
        {
            ++next;
            if (const auto window = target.window.lock(); window && window->_revision && window->_revision != UINT64_MAX)
            {
                ++window->_revision;
            }
        }
        *this = {};
        generation = next;
    }

    HRESULT ContentManager::_viewAccess(const ControlInteractivity& content, const winrt::guid& sessionId, bool& readOnly)
    {
        // Projected calls and the final-screen read lock stay outside _mutex.
        // The managed core cannot replace its connection. A claim made live
        // must be retried after natural exit, never silently changed to View.
        readOnly = true;
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), !content);
        const auto core = content.Core();
        const auto connection = core.Connection();
        RETURN_HR_IF(RO_E_CLOSED, !connection || connection.SessionId() != sessionId);
        const auto grid = core.as<IHeadlessControl>();
        if (grid->FinalizedAtMs())
        {
            winrt::com_ptr<IFinalScreen> screen;
            RETURN_IF_FAILED(grid->GetFinalScreen(screen.put()));
            RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NO_DATA), !screen);
            FinalScreenInfo info;
            RETURN_IF_FAILED(screen->GetInfo(&info));
            return info.sessionId == sessionId ? S_OK : RO_E_CLOSED;
        }
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_BUSY), connection.State() != ConnectionState::Connected || connection.as<IConptyDrain>()->TransportEnd() != DrainStatus::Pending);
        RETURN_HR_IF(RO_E_CLOSED, grid->HeadlessDrainStatus() != DrainStatus::Pending);
        readOnly = false;
        return S_OK;
    }

    uint64_t ContentManager::_anchorSequence(const IndependentTarget& target) const noexcept
    {
        // Called with _mutex held. Restart can reuse both the content ID and
        // a profile-supplied session GUID but always changes this registration.
        const auto& anchor = *target.anchor;
        const auto it = _content.find(anchor.contentId);
        if (!anchor.paneContentId || it == _content.end() || it->second.agentHelper ||
            anchor.sessionId == winrt::guid{} || it->second.sessionId != anchor.sessionId)
        {
            return 0;
        }
        if (it->second.independent)
        {
            // A managed leaf can leave and reappear without replacing its
            // connection. Require its actual placement interval as well.
            const auto peer = _independent.find(anchor.sessionId);
            if (peer == _independent.end() || peer->second.finalizedAtMs || !peer->second.Matches(IndependentBinding{ anchor.sessionId, anchor.contentId, anchor.generation }))
            {
                return 0;
            }
            const auto& installed = peer->second.view.target;
            if (installed.window.lock() != target.window.lock() || installed.tabId != target.tabId || installed.leafId != anchor.leafId || installed.leafId == target.leafId)
            {
                return 0;
            }
            // Managed content has no ordinary pane registration sequence.
            // Its lifetime is indexed by content ID and the binding interval.
            return peer->second.view.generation;
        }
        if (anchor.generation || anchor.leafId != winrt::guid{})
        {
            return 0;
        }
        return it->second.paneCreationSequence;
    }

    HRESULT ContentManager::ClaimIndependent(const winrt::guid& sessionId, const IndependentTarget& target, IndependentClaim& claim) noexcept
    try
    {
        claim = {};
        _CheckThread();
        RETURN_HR_IF(RO_E_CLOSED, _admission != Admission::Open);
        const auto window = target.window.lock();
        RETURN_HR_IF(E_INVALIDARG, !window || !window->_number || window->_owner != _viewOwner || !target.revision);
        RETURN_HR_IF(E_INVALIDARG, target.tabId == winrt::guid{} || target.leafId == winrt::guid{});
        const auto content = TryLookupIndependent(sessionId);
        bool readOnly{};
        RETURN_IF_FAILED(_viewAccess(content, sessionId, readOnly));
        const auto contentId = content.Id();
        const auto now = _now();
        std::lock_guard lock{ _mutex };
        const auto it = _independent.find(sessionId);
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), it == _independent.end() || it->second.contentId != contentId || !_available(it->second, now));
        auto& slot = it->second;
        auto& view = slot.view;
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_BUSY), !slot.resize.expired());
        if (view.Pinned(now))
        {
            return HRESULT_FROM_WIN32(view.phase == Presentation::Bound ? ERROR_ALREADY_ASSIGNED : ERROR_BUSY);
        }
        if (view.phase != Presentation::Unbound)
        {
            view.Unbind();
        }
        RETURN_HR_IF(RO_E_CLOSED, _admission != Admission::Open);
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_RETRY), window->_revision != target.revision || (!readOnly && slot.finalizedAtMs));
        RETURN_HR_IF(E_BOUNDS, _lastClaim == UINT64_MAX || view.generation >= UINT64_MAX - 1 || window->_revision == UINT64_MAX);
        const auto anchorSequence = target.anchor ? _anchorSequence(target) : 0;
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_RETRY), target.anchor && !anchorSequence);
        view.phase = Presentation::Claimed;
        view.anchorSequence = anchorSequence;
        view.ticket = ++_lastClaim;
        view.claimedAtMs = now;
        view.finalAtClaim = readOnly;
        view.target = target;
        claim = { sessionId, contentId, view.ticket };
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT ContentManager::AbortIndependent(const IndependentClaim& claim) noexcept
    try
    {
        _CheckThread();
        const auto now = _now();
        std::lock_guard lock{ _mutex };
        const auto it = _independent.find(claim.sessionId);
        if (it == _independent.end() || !it->second.Matches(claim))
        {
            return S_FALSE;
        }
        const auto active = it->second.view.Pinned(now);
        it->second.view.Unbind();
        return active ? S_OK : S_FALSE;
    }
    CATCH_RETURN()

    HRESULT ContentManager::CommitIndependent(const IndependentClaim& claim, const IndependentTarget& staged, IndependentBinding& binding) noexcept
    try
    {
        binding = {};
        _CheckThread();
        // The scope guard runs after unlocking. A stale completion cannot
        // withdraw a later claim, even for the same record and destination.
        auto abort = wil::scope_exit([&]() noexcept { LOG_IF_FAILED(AbortIndependent(claim)); });
        RETURN_HR_IF(RO_E_CLOSED, _admission != Admission::Open);
        {
            std::lock_guard lock{ _mutex };
            const auto it = _independent.find(claim.sessionId);
            RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_STATE), it == _independent.end() || !it->second.Matches(claim));
        }
        const auto content = TryLookupIndependent(claim.sessionId);
        bool readOnly{};
        RETURN_IF_FAILED(_viewAccess(content, claim.sessionId, readOnly));
        const auto window = staged.window.lock();
        const auto now = _now();
        std::lock_guard lock{ _mutex };
        const auto it = _independent.find(claim.sessionId);
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_INVALID_STATE), it == _independent.end() || !it->second.Matches(claim));
        auto& slot = it->second;
        auto& view = slot.view;
        RETURN_HR_IF(RO_E_CLOSED, _admission != Admission::Open);
        RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), now - view.claimedAtMs >= _claimLifetimeMs);
        const auto& expected = view.target;
        constexpr auto retry = HRESULT_FROM_WIN32(ERROR_RETRY);
        RETURN_HR_IF(retry, !window || window != expected.window.lock() || window->_revision != expected.revision);
        RETURN_HR_IF(retry, staged.revision != expected.revision || staged.tabId != expected.tabId || staged.leafId != expected.leafId);
        RETURN_HR_IF(retry, staged.anchor != expected.anchor || (staged.anchor && _anchorSequence(staged) != view.anchorSequence));
        RETURN_HR_IF(retry, readOnly != view.finalAtClaim || (!readOnly && slot.finalizedAtMs));
        // Exclusivity is per terminal and per leaf. Reusing a tab requires
        // an explicitly staged split on the same window incarnation.
        for (const auto& [id, other] : _independent)
        {
            const auto& bound = other.view;
            if (bound.phase == Presentation::Bound && bound.Pinned(now) &&
                (bound.target.leafId == staged.leafId ||
                 (bound.target.tabId == staged.tabId && (!staged.anchor || bound.target.window.lock() != window))))
            {
                return HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED);
            }
        }
        // The anchor is a placement precondition, not a lifetime parent. The
        // adapter verifies the staged tree and rolls back only its own leaf.
        view.phase = Presentation::Bound;
        view.ticket = 0;
        ++window->_revision;
        binding = { claim.sessionId, claim.contentId, ++view.generation };
        abort.release();
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT ContentManager::CommitIndependentLayout(std::span<LayoutClaim> group) noexcept
    try
    {
        for (auto& member : group)
        {
            member.binding = {};
        }
        _CheckThread();
        // Scope the rollback to these exact tickets. In particular, an old
        // batch must never cancel a replacement claim for the same session.
        auto abort = wil::scope_exit([&]() noexcept {
            for (const auto& member : group)
            {
                LOG_IF_FAILED(AbortIndependent(member.claim));
            }
        });
        RETURN_HR_IF(E_INVALIDARG, group.empty() || group.size() > _recordLimit);
        RETURN_HR_IF(RO_E_CLOSED, _admission != Admission::Open);
        const auto window = group.front().staged.window.lock();
        constexpr auto retry = HRESULT_FROM_WIN32(ERROR_RETRY);
        RETURN_HR_IF(retry, !window || !window->_revision || window->_owner != _viewOwner);
        // All projected calls precede the single registry transaction. A
        // sealed grid is inspectable, never an interactive workspace member.
        for (const auto& member : group)
        {
            const auto& target = member.staged;
            RETURN_HR_IF(E_INVALIDARG, target.anchor || !member.expectedGeneration || target.tabId == winrt::guid{} || target.leafId == winrt::guid{});
            RETURN_HR_IF(retry, target.window.lock() != window || target.revision != window->_revision);
            const auto content = TryLookupIndependent(member.claim.sessionId);
            bool readOnly{};
            RETURN_IF_FAILED(_viewAccess(content, member.claim.sessionId, readOnly));
            RETURN_HR_IF(retry, readOnly || content.Id() != member.claim.contentId);
        }

        const auto now = _now();
        std::lock_guard lock{ _mutex };
        RETURN_HR_IF(RO_E_CLOSED, _admission != Admission::Open || !window->_revision);
        RETURN_HR_IF(E_BOUNDS, window->_revision == UINT64_MAX);
        std::array<IndependentSlot*, _recordLimit> slots{};
        for (size_t i = 0; i < group.size(); ++i)
        {
            const auto& member = group[i];
            const auto& staged = member.staged;
            const auto it = _independent.find(member.claim.sessionId);
            RETURN_HR_IF(retry, it == _independent.end() || !it->second.Matches(member.claim));
            auto& slot = it->second;
            const auto& view = slot.view;
            const auto& expected = view.target;
            RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), now - view.claimedAtMs >= _claimLifetimeMs);
            RETURN_HR_IF(retry, view.generation != member.expectedGeneration || view.finalAtClaim || slot.finalizedAtMs || !slot.resize.expired() || !_available(slot, now));
            RETURN_HR_IF(retry, expected.anchor || staged.anchor || expected.window.lock() != window || staged.window.lock() != window);
            RETURN_HR_IF(retry, staged.revision != window->_revision || expected.revision != staged.revision || expected.tabId != staged.tabId || expected.leafId != staged.leafId);
            for (size_t j = 0; j < i; ++j)
            {
                RETURN_HR_IF(E_INVALIDARG, slots[j] == &slot || group[j].staged.leafId == staged.leafId);
            }
            for (const auto& [_, other] : _independent)
            {
                const auto& bound = other.view;
                RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED), bound.phase == Presentation::Bound && bound.Pinned(now) && (bound.target.tabId == staged.tabId || bound.target.leafId == staged.leafId));
            }
            slots[i] = &slot;
        }
        // ClaimIndependent already reserved generation space. No allocations,
        // callbacks, external locks or fallible work during publication.
        for (size_t i = 0; i < group.size(); ++i)
        {
            auto& member = group[i];
            auto& view = slots[i]->view;
            view.phase = Presentation::Bound;
            view.ticket = 0;
            member.binding = { member.claim.sessionId, member.claim.contentId, ++view.generation };
        }
        ++window->_revision;
        abort.release();
        return S_OK;
    }
    CATCH_RETURN()

    Windows::Foundation::IAsyncOperation<int32_t> ContentManager::ResizeIndependent(const IndependentBinding& binding, const uint32_t columns, const uint32_t rows)
    {
        return ResizeIndependent(binding, GridFit{ columns, rows });
    }

    Windows::Foundation::IAsyncOperation<int32_t> ContentManager::ResizeIndependent(const IndependentBinding& binding, const GridFit& fit)
    {
        _CheckThread();
        auto request = std::make_shared<IndependentResize>();
        ControlInteractivity content{ nullptr };
        {
            // Reserve before projected calls can reenter. A rejected request
            // drops the only strong reference and automatically clears busy.
            std::lock_guard lock{ _mutex };
            const auto it = _independent.find(binding.sessionId);
            THROW_HR_IF(RO_E_CLOSED, _admission != Admission::Open || it == _independent.end() || !it->second.Matches(binding));
            auto& slot = it->second;
            const auto window = slot.view.target.window.lock();
            THROW_HR_IF(RO_E_CLOSED, !window || !window->Revision() || slot.finalizedAtMs);
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_BUSY), !slot.resize.expired());
            request->destination = window;
            content = _content.at(binding.contentId).core;
            slot.resize = request;
        }
        bool readOnly{};
        THROW_HR_IF(RO_E_CLOSED, FAILED(_viewAccess(content, binding.sessionId, readOnly)) || readOnly);
        if (fit.ticket == winrt::guid{})
        {
            request->grid = content.Core().as<IHeadlessResize>();
        }
        else
        {
            request->measured = content.Core().as<IMeasuredResize>();
        }
        THROW_HR_IF(RO_E_CLOSED, _admission != Admission::Open || request->withdrawn.load());
        return IndependentResize::Run(std::move(request), fit);
    }

    HRESULT ContentManager::DetachIndependent(const IndependentBinding& binding) noexcept
    try
    {
        _CheckThread();
        std::lock_guard lock{ _mutex };
        const auto it = _independent.find(binding.sessionId);
        if (it == _independent.end() || !it->second.Matches(binding))
        {
            return S_FALSE;
        }
        if (const auto resize = it->second.resize.lock())
        {
            // The fixed B4 probe has no revocable measurement. A measured
            // panel may leave immediately: Detach invalidates its ticket, and
            // Claim still fences the next view until the worker releases it.
            RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_BUSY), !resize->measured);
            resize->withdrawn.store(true);
        }
        it->second.view.Unbind();
        return S_OK;
    }
    CATCH_RETURN()

    ControlInteractivity ContentManager::ResolveIndependentView(const IndependentBinding& binding, bool& readOnly) const
    {
        _CheckThread();
        readOnly = true;
        const auto current = [&] {
            const auto it = _independent.find(binding.sessionId);
            if (it == _independent.end() || !it->second.Matches(binding) || !it->second.resize.expired())
            {
                return false;
            }
            const auto window = it->second.view.target.window.lock();
            return window && window->Revision() != 0;
        };
        ControlInteractivity content{ nullptr };
        {
            std::lock_guard lock{ _mutex };
            if (!current())
            {
                return nullptr;
            }
            content = _content.at(binding.contentId).core;
        }
        bool sealed{};
        if (FAILED(_viewAccess(content, binding.sessionId, sealed)))
        {
            return nullptr;
        }
        {
            std::lock_guard lock{ _mutex };
            if (!current() || (!sealed && _independent.at(binding.sessionId).finalizedAtMs))
            {
                return nullptr; // Re-resolve after the final-screen barrier.
            }
            readOnly = sealed;
        }
        return content;
    }

    uint64_t ContentManager::IndependentViewGeneration(const winrt::guid& sessionId) const
    {
        _CheckThread();
        const auto now = _now();
        std::lock_guard lock{ _mutex };
        const auto it = _independent.find(sessionId);
        return it != _independent.end() && _available(it->second, now) ? it->second.view.generation : 0;
    }

    bool ContentManager::_available(const IndependentSlot& slot, const uint64_t now) const noexcept
    {
        return slot.phase == IndependentPhase::Available && (slot.view.Pinned(now) || !_expired(slot.finalizedAtMs, now));
    }

    void ContentManager::_NotifyKeptSessionsChanged() noexcept
    {
        try
        {
            KeptSessionsChanged.raise(*this, nullptr);
        }
        CATCH_LOG()
        try
        {
            KeepRunningTabsChanged.raise(*this, nullptr);
        }
        CATCH_LOG()
    }
}
