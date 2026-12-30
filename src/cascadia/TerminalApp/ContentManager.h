/*++
Copyright (c) Microsoft Corporation
Licensed under the MIT license.

Class Name:
- ContentManager.h

Abstract:
- This is a helper class for tracking all of the terminal "content" instances of
  the Terminal. These are all the ControlInteractivity & ControlCore's of each
  of our TermControls. These are each assigned a GUID on creation, and stored in
  a map for later lookup.
- This is used to enable moving panes between windows. TermControl's are not
  thread-agile, so they cannot be reused on other threads. However, the content
  is. This helper, which exists as a singleton across all the threads in the
  Terminal app, allows each thread to create content, assign it to a
  TermControl, detach it from that control, and reattach to new controls on
  other threads.
- When you want to create a new TermControl, call CreateCore to instantiate a
  new content with a GUID for later reparenting.
- Detach can be used to temporarily remove a content from its hosted
  TermControl. After detaching, you can still use LookupCore &
  TermControl::AttachContent to re-attach to the content.
--*/
#pragma once

#include <mutex>
#include <span>
#include <string_view>
#include <json/json.h>
#include "ContentManager.g.h"
#include "SharedWta.h"
#include "../inc/CopilotResumeReport.h"
#include "../inc/IndependentHost.h"
#include "../TerminalConnection/ConptyLaunch.h"
#include "../TerminalConnection/SessionProcess.h"
#include "../TerminalControl/HeadlessControl.h"
#include "../TerminalControl/HeadlessResize.h"
#ifdef WT_TEST_COLD_BIND
#include "../ut_app/HeadlessContent/ColdBindTrace.h"
#endif

#include <inc/cppwinrt_utils.h>
namespace winrt::TerminalApp::implementation
{
    struct KeptWindowGeometry
    {
        winrt::Windows::Foundation::Rect bounds{};
        winrt::Windows::Foundation::IReference<winrt::Microsoft::Terminal::Settings::Model::LaunchPosition> position{ nullptr };
        uint64_t captureOrdinal{};
    };

    struct ContentManager : ContentManagerT<ContentManager, ::Microsoft::Terminal::IIndependentHost>
    {
    public:
        ContentManager() = default;
        explicit ContentManager(uint32_t retentionMs, uint64_t rowLimit = _rowLimit, uint64_t ownerRowLimit = _ownerRowLimit) :
            _retentionMs{ retentionMs }
        {
            // Internal qualification can exercise exact boundaries with small
            // fixtures. It can never raise the managed limits.
            _independentLedger->rowLimit = std::min(rowLimit, _rowLimit);
            _independentLedger->ownerRowLimit = std::min(ownerRowLimit, _ownerRowLimit);
        }

        using IndependentClock = uint64_t (*)() noexcept;
        ContentManager(uint32_t retentionMs, IndependentClock clock) :
            _retentionMs{ retentionMs }, _now{ clock }
        {
            THROW_HR_IF_NULL(E_INVALIDARG, clock);
        }

        // Internal, by-value observation of an exact connection. Pane visibility
        // and kept group membership are GUI facts, not connection states.
        enum class Presentation
        {
            Unbound,
            Claimed,
            Bound
        };
        struct IndependentStatus
        {
            Presentation presentation{};
            uint64_t generation{};
            Microsoft::Terminal::TerminalConnection::DrainStatus transport{};
            Microsoft::Terminal::TerminalConnection::DrainStatus drain{};
            uint64_t finalizedAtMs{};
            bool resizing{};
        };
        struct SessionSnapshot
        {
            winrt::guid sessionId{};
            uint64_t contentId{};
            Microsoft::Terminal::TerminalConnection::SessionProcess process;
            std::optional<IndependentStatus> independent;
        };
        [[nodiscard]] std::optional<SessionSnapshot> TryGetSessionSnapshot(winrt::guid sessionId) const;

        // Internal owner experiment. No IDL or user admission path.
        struct IndependentStart
        {
            uint64_t contentId{};
            Microsoft::Terminal::TerminalConnection::LaunchEvidence launch;
            wil::shared_event released;
#ifdef WT_TEST_COLD_BIND
            std::shared_ptr<ColdBindTrace> observations;
#endif
        };
        struct IndependentUsage
        {
            uint32_t records{};
            uint64_t cells{};
            uint64_t peakCells{};
            uint64_t imageBytes{};
            uint64_t peakImageBytes{};
            uint64_t rowBytes{};
            uint64_t peakRowBytes{};
        };
        // Owner-only cold-bind experiment. The layout host retains the witness,
        // never the claimant. A numeric window ID alone cannot revive it.
        struct IndependentWindow
        {
            IndependentWindow() = default;
            IndependentWindow(const IndependentWindow&) = delete;
            IndependentWindow& operator=(const IndependentWindow&) = delete;
            uint64_t Revision() const noexcept { return _revision; }

        private:
            friend struct ContentManager;
            winrt::guid _owner{};
            uint64_t _number{};
            uint64_t _revision{}; // Zero after withdrawal.
        };
        // A split is anchored to an exact ordinary connection or a live
        // managed binding in this window and tab. Never infer it from focus.
        struct SplitAnchor
        {
            uint32_t paneContentId{};
            uint64_t contentId{};
            winrt::guid sessionId{};
            uint64_t generation{}; // Zero for an ordinary connection.
            winrt::guid leafId{};
            bool operator==(const SplitAnchor&) const = default;
        };
        struct IndependentTarget
        {
            std::weak_ptr<IndependentWindow> window;
            uint64_t revision{};
            winrt::guid tabId{};
            winrt::guid leafId{};
            std::optional<SplitAnchor> anchor{}; // Empty for a new tab.
        };
        struct IndependentClaim
        {
            winrt::guid sessionId{};
            uint64_t contentId{};
            uint64_t ticket{};
        };
        struct IndependentBinding
        {
            winrt::guid sessionId{};
            uint64_t contentId{};
            uint64_t generation{};
        };
        std::shared_ptr<IndependentWindow> CreateIndependentWindow(uint64_t number);
        void InvalidateIndependentLayout(const std::shared_ptr<IndependentWindow>& window, bool closing);
        HRESULT ClaimIndependent(const winrt::guid& sessionId, const IndependentTarget& target, IndependentClaim& claim) noexcept;
        HRESULT AbortIndependent(const IndependentClaim& claim) noexcept;
        HRESULT CommitIndependent(const IndependentClaim& claim, const IndependentTarget& staged, IndependentBinding& binding) noexcept;
        // Restore a set of whole, new tabs in one window revision. Peers may
        // share a new tab, never a leaf or a previously installed tab. All
        // matching claims are consumed on either success or failure.
        struct LayoutClaim
        {
            IndependentClaim claim;
            IndependentTarget staged;
            uint64_t expectedGeneration{};
            IndependentBinding binding{};
        };
        HRESULT CommitIndependentLayout(std::span<LayoutClaim> group) noexcept;
        HRESULT DetachIndependent(const IndependentBinding& binding) noexcept;
        bool CloseIndependentView(const IndependentBinding& binding);
        // Internal only. The result describes the signal, not a permission to paint.
        [[nodiscard]] Windows::Foundation::IAsyncOperation<int32_t> ResizeIndependent(const IndependentBinding& binding, uint32_t columns, uint32_t rows);
        [[nodiscard]] Windows::Foundation::IAsyncOperation<int32_t> ResizeIndependent(const IndependentBinding& binding, const Microsoft::Terminal::Control::GridFit& fit);
        Microsoft::Terminal::Control::ControlInteractivity ResolveIndependentView(const IndependentBinding& binding, bool& readOnly) const;
        uint64_t IndependentViewGeneration(const winrt::guid& sessionId) const;

        IndependentStart StartIndependent(const Microsoft::Terminal::Control::IControlSettings& settings,
                                          const Windows::Foundation::Collections::ValueSet& recipe,
                                          uint32_t columns,
                                          uint32_t rows);
        Microsoft::Terminal::Control::ControlInteractivity TryLookupIndependent(const winrt::guid& sessionId) const;
        HRESULT GetIndependentFinalScreen(const winrt::guid& sessionId, Microsoft::Terminal::Control::IFinalScreen** screen) const noexcept;
        uint32_t SweepIndependent(uint32_t pressureCount = 0);
        bool CloseIndependent(const winrt::guid& sessionId);
        IndependentUsage IndependentCharges() const;
        std::vector<winrt::guid> IndependentSessions() const;
        bool PreviewEnabled() const noexcept { return static_cast<bool>(_previewRoute); }
        bool PreviewReachable() const noexcept { return _previewRoute && _previewRoute->CheckRoute() == S_OK; }
        HRESULT STDMETHODCALLTYPE EnablePreview(::Microsoft::Terminal::IIndependentRoute* route) noexcept override;
        HRESULT STDMETHODCALLTYPE NeedsRecoveryWindow() noexcept override;
        HRESULT STDMETHODCALLTYPE CreateRecoveryPanel(::IUnknown** panel) noexcept override;
        HRESULT STDMETHODCALLTYPE HasIndependentLifetime() noexcept override;
        HRESULT STDMETHODCALLTYPE BeginQuit() noexcept override;
        HRESULT STDMETHODCALLTYPE FinishQuit(BOOL confirmed) noexcept override;
        HRESULT STDMETHODCALLTYPE TryCommitQuit() noexcept override;

        Microsoft::Terminal::Control::ControlInteractivity CreateCore(const Microsoft::Terminal::Control::IControlSettings& settings,
                                                                      const Microsoft::Terminal::Control::IControlAppearance& unfocusedAppearance,
                                                                      const Microsoft::Terminal::TerminalConnection::ITerminalConnection& connection);
        Microsoft::Terminal::Control::ControlInteractivity TryLookupCore(uint64_t id);
        Microsoft::Terminal::Control::ControlInteractivity CreateAgentCliCore(const Microsoft::Terminal::Control::IControlSettings& settings,
                                                                              const Microsoft::Terminal::Control::IControlAppearance& unfocusedAppearance,
                                                                              const Microsoft::Terminal::TerminalConnection::ITerminalConnection& connection,
                                                                              const winrt::hstring& providerId,
                                                                              const std::string& nativeAgentLaunchLocation = {});
        winrt::hstring NativeAgentProviderId(uint64_t contentId) const;
        winrt::hstring NativeAgentProviderIdForPane(const winrt::guid& paneId) const;
        bool UsesNativeAgentFallback(uint64_t contentId) const;
        void RegisterCopilotResumeReports(const Microsoft::Terminal::TerminalConnection::ITerminalConnection& connection, const winrt::hstring& providerId, std::string token);
        void ReceiveCopilotResumeReport(uint64_t contentId, const Microsoft::Terminal::TerminalConnection::ITerminalConnection& connection, std::string_view report);
        struct NativeAgentRestoreState
        {
            enum class Kind
            {
                Unknown,
                Exact,
                Withdrawn
            } kind{ Kind::Unknown };
            std::wstring sessionId;
            std::wstring cwd;
            winrt::hstring providerId;
        };
        NativeAgentRestoreState AgentRestoreStateForContent(uint64_t contentId) const;
        struct NativeAgentObservationIdentity
        {
            winrt::hstring providerId;
            uint64_t modeEpoch{ 0 };
            uint64_t windowId{ 0 };
            std::string tabId;
            std::string agentSessionId;
            std::string location;
            bool initialAdmission{ false };
            uint64_t receiverGeneration{ 0 };
            std::string qualifiedSessionId;
            std::string qualifiedLocation;
            uint64_t paneCreatedAtMs{ 0 };
            uint64_t paneCreationSequence{ 0 };
            bool locationConfirmed{ false };
            uint64_t publishedProgramRevision{ 0 };
            uint64_t retiredProgramRevision{ 0 };
            std::optional<uint64_t> programBadgeCandidate;
            std::optional<bool> programBadgeApproved;
            std::optional<uint64_t> retiredPendingBadgeCandidate;
            // Full WTA history key. Advisory UI projection only: never an owner,
            // replay receipt, or provider-issued exact restore identity.
            Json::Value advisoryHistoryKey;
        };
        void SetExplicitNativeAgentProvider(uint64_t contentId, const winrt::hstring& providerId);
        bool RefineNativeAgentLaunchLocation(uint64_t contentId, const winrt::hstring& providerId, const std::string& location);
        std::optional<NativeAgentObservationIdentity> NativeAgentObservationForContent(uint64_t contentId) const;
        void RecordNativeAgentProgramPublication(uint64_t contentId, uint64_t modeEpoch, std::optional<uint64_t> revision);
        bool MatchesNativeAgentProgramAuthority(uint64_t contentId, uint64_t modeEpoch, uint64_t receiverGeneration, uint64_t sinceRevision) const;
        bool BeginProgramBadgeCandidate(uint64_t contentId, uint64_t modeEpoch, uint64_t revision);
        void ResolveProgramBadgeCandidate(uint64_t contentId, const NativeAgentObservationIdentity& expected, uint64_t revision, bool approved, bool active);
        uint64_t NativeAgentProgressReceipt(uint64_t contentId) const;
        bool ClaimNativeAgentProgressReceipt(uint64_t contentId, uint64_t receipt);
        void RetireNativeAgentBadge(uint64_t contentId, uint64_t modeEpoch, uint64_t promptProgressReceipt);
        bool SuppressesNativeAgentLegacyBadge(uint64_t contentId, uint64_t receiverGeneration, bool includeRetiredProgress = true) const;
        bool SuppressesNativeAgentLegacyPercent(uint64_t contentId) const;
        bool HasPendingProgramBadgeCandidate(uint64_t contentId, uint64_t receiverGeneration, uint64_t modeEpoch, uint64_t revision) const;
        uint64_t NativeAgentOwnerGenerationForContent(uint64_t contentId) const;
        void ConfirmNativeAgentOwner(uint64_t contentId, const winrt::hstring& providerId, const std::string& sessionId, const std::string& location);
        std::optional<NativeAgentObservationIdentity> RecordNativeAgentProgress(uint64_t contentId, const winrt::guid& paneId, uint64_t progressState, uint64_t ownerGeneration, uint64_t* receipt = nullptr, bool replacesPercent = false);
        std::optional<uint64_t> NativeAgentProgressForContent(uint64_t contentId) const;
        NativeAgentObservationIdentity AdmitNativeAgentObservation(uint64_t contentId, uint64_t windowId, const std::string& tabId, const std::string& agentSessionId, const std::string& location, bool reset, uint64_t receiverGeneration = 0, const winrt::hstring& hookProviderId = {});
        void RetainQualifiedNativeAgentIdentity(uint64_t contentId, uint64_t modeEpoch, const std::string& sessionId, const std::string& location);
        void ProjectNativeAgentAdvisoryHistory(uint64_t contentId, uint64_t modeEpoch, uint64_t receiverGeneration, Json::Value key);
        void RemoveNativeAgentObservation(uint64_t contentId);
        void RestartNativeAgentConnectionTracking(uint64_t contentId, const Microsoft::Terminal::TerminalConnection::ITerminalConnection& replacement = nullptr);
        void SetNativeAgentSessionEventsEnabled(bool enabled);
        void MarkAgentHelper(uint64_t contentId);
        bool AcceptsAgentSessionEvents(const winrt::guid& paneId) const;
        enum class UnreadAgentCompletionKind
        {
            None,
            Complete,
            Attention,
        };
        struct AgentCompletionState
        {
            winrt::guid paneId{};
            std::string sessionId;
            std::string providerId;
            bool wasActive{ false };
            bool unread{ false };
            bool wasAttention{ false };
            bool Update(const winrt::guid& pane, const std::string_view session, const std::string_view provider, const std::string_view status, const bool focused)
            {
                const auto previousKind = UnreadKind();
                const auto identityChanged = paneId != pane || sessionId != session || providerId != provider;
                if (identityChanged)
                {
                    *this = { pane, std::string{ session }, std::string{ provider } };
                }
                const auto attention = status == "Attention";
                const auto newAttention = attention && !wasAttention;
                unread = !focused && ((attention && (unread || newAttention)) ||
                                      (status == "Idle" && (unread || wasActive)));
                wasActive = status == "Working" || status == "Attention";
                wasAttention = attention;
                return previousKind != UnreadKind();
            }
            bool HasUnread() const noexcept
            {
                return unread;
            }
            void MarkRead() noexcept
            {
                unread = false;
            }
            UnreadAgentCompletionKind UnreadKind() const noexcept
            {
                return !HasUnread() ? UnreadAgentCompletionKind::None :
                       wasAttention  ? UnreadAgentCompletionKind::Attention :
                                       UnreadAgentCompletionKind::Complete;
            }
        };
        void UpdateAgentCompletion(uint64_t contentId, const winrt::guid& paneId, std::string_view sessionId, std::string_view providerId, std::string_view status, bool focused);
        bool HasReportedAgentStatus(uint64_t contentId) const;
        UnreadAgentCompletionKind UnreadAgentCompletion(uint64_t contentId) const;
        bool HasUnreadAgentCompletion(const winrt::guid& paneId, std::string_view sessionId, std::string_view providerId) const;
        void MarkAgentCompletionRead(uint64_t contentId);
        void ResetAgentCompletion(uint64_t contentId);

        void Detach(const Microsoft::Terminal::Control::TermControl& control);

        void OnPaneAgentSessionChanged(const winrt::hstring& eventJson);
        winrt::hstring AgentSessionEvent(uint64_t contentId);
        void UpdateKeepRunningTab(const winrt::TerminalApp::Tab& tab);
        bool IsPaneKeepRunning(const winrt::guid& paneId) const;
        KeptWindowGeometry CaptureKeptWindowGeometry(const winrt::TerminalApp::TerminalPage& owner);
        void KeepTab(const winrt::TerminalApp::TerminalPage& owner, const winrt::TerminalApp::Tab& tab, const KeptWindowGeometry* geometry = nullptr);
        bool HasKeptSessions();
        bool IsKeptContent(uint64_t contentId);
        winrt::guid KeptGroupForPane(const winrt::guid& sessionId);
        winrt::Windows::Foundation::Collections::IMapView<winrt::guid, winrt::hstring> KeptGroups();
        winrt::Windows::Foundation::Collections::IVectorView<winrt::TerminalApp::TerminalPage> KeptPages();
        winrt::Windows::Foundation::Collections::IVectorView<winrt::TerminalApp::Tab> KeptTabs(const winrt::TerminalApp::TerminalPage& owner);
        winrt::TerminalApp::TerminalPage KeptGroupOwner(const winrt::guid& groupId);
        void MarkKeptGroupSelectedOnWindowClose(const winrt::TerminalApp::TerminalPage& owner, const winrt::guid& groupId);
        bool WasKeptGroupSelectedOnWindowClose(const winrt::guid& groupId);
        winrt::Windows::Foundation::Rect KeptGroupBounds(const winrt::guid& groupId);
        winrt::TerminalApp::WindowRequestedArgs KeptWindowRequest(const winrt::Windows::Foundation::Collections::IVectorView<winrt::guid>& groups);
        winrt::TerminalApp::Tab BeginReattachKeptGroup(const winrt::guid& groupId);
        void CompleteKeptGroupReattach(const winrt::guid& groupId, bool committed);
        void NotifyPaneWindowChanged(const winrt::guid& paneId, uint64_t windowId);
        void DiscardKeptGroup(const winrt::guid& groupId);
        void DiscardAllKeptGroups();
        winrt::Windows::Foundation::Collections::IVectorView<winrt::TerminalApp::IPaneContent> KeptPanes();

        til::typed_event<winrt::TerminalApp::ContentManager, winrt::Windows::Foundation::IInspectable> KeptSessionsChanged;
        til::typed_event<winrt::TerminalApp::ContentManager, winrt::Windows::Foundation::IInspectable> KeepRunningTabsChanged;
        til::typed_event<winrt::TerminalApp::ContentManager, winrt::hstring> DetachedSessionEvent;
        til::event<winrt::delegate<winrt::guid, uint64_t>> PaneWindowChanged;
        til::event<winrt::delegate<winrt::guid>> AgentCompletionChanged;

    private:
        mutable std::mutex _mutex;
        struct CopilotResumeRegistration
        {
            winrt::weak_ref<Microsoft::Terminal::TerminalConnection::ITerminalConnection> connection;
            ::Microsoft::Terminal::CopilotResume::Receiver receiver;
            winrt::hstring providerId;
        };
        // Launch initialization precedes content creation. These pending entries
        // contain validators only and are consumed by the matching connection.
        std::unordered_map<winrt::guid, CopilotResumeRegistration> _pendingCopilotResumeReceivers;
        struct TerminalContent
        {
            Microsoft::Terminal::Control::ControlInteractivity core;
            winrt::hstring nativeAgentProviderId;
            uint64_t paneCreatedAtMs;
            uint64_t paneCreationSequence;
            std::string nativeAgentLaunchLocation;
            winrt::hstring explicitNativeAgentProviderId;
            NativeAgentObservationIdentity observation;
            bool observationAdmitted{ false };
            bool agentHelper{ false };
            AgentCompletionState completion;
            std::optional<winrt::guid> reportedAgentStatusPaneId;
            std::optional<std::pair<winrt::guid, uint64_t>> parsedProgress;
            uint64_t progressReceipt{ 0 };
            uint64_t publishedProgressReceipt{ 0 };
            uint64_t progressValueReceipt{ 0 };
            std::optional<uint64_t> retiredProgressReceipt;
            std::optional<uint64_t> pendingRetiredProgressReceipt;
            std::optional<uint64_t> LegacyProgressFence() const noexcept
            {
                return std::max(retiredProgressReceipt, pendingRetiredProgressReceipt);
            }
            struct ConfirmedOwner
            {
                winrt::hstring providerId;
                std::string sessionId;
                std::string location;
            } lastConfirmedOwner;
            uint64_t ownerGeneration{ 0 };
            std::optional<uint64_t> observationOwnerGeneration;
            std::optional<CopilotResumeRegistration> copilotResumeReceiver;
            winrt::weak_ref<Microsoft::Terminal::TerminalConnection::ITerminalConnection> restoreConnection;
            NativeAgentRestoreState agentRestoreState;
            winrt::guid sessionId{};
            bool independent{ false };
        };
        // Only the owner dispatcher changes admission. The ledger itself can
        // be refunded from arbitrary final-release threads under _mutex.
        enum class Admission
        {
            Open,
            Confirming,
            Stopping,
            Committed
        };
        Admission _admission{ Admission::Open };
        bool _startingIndependent{};
        winrt::com_ptr<::Microsoft::Terminal::IIndependentRoute> _previewRoute;
        struct IndependentReservation;
        enum class IndependentPhase
        {
            Starting,
            Available,
            Retiring
        };
        struct IndependentCleanup
        {
            Microsoft::Terminal::Control::ControlInteractivity content{ nullptr };
            wil::unique_threadpool_work_nowait work;
            static void CALLBACK Run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) noexcept;
        };
        struct IndependentView
        {
            Presentation phase{ Presentation::Unbound };
            uint64_t generation{ 1 };
            uint64_t ticket{};
            uint64_t claimedAtMs{};
            bool finalAtClaim{};
            uint64_t anchorSequence{};
            IndependentTarget target;
            bool Pinned(uint64_t now) const noexcept;
            void Unbind() noexcept;
        };
        struct IndependentResize;
        struct IndependentSlot
        {
            uint64_t contentId;
            std::unique_ptr<IndependentCleanup> cleanup;
            IndependentPhase phase{ IndependentPhase::Starting };
            uint64_t finalizedAtMs{};
            IndependentView view{};
            std::weak_ptr<IndependentResize> resize{};
            bool Matches(const IndependentClaim& claim) const noexcept
            {
                return phase == IndependentPhase::Available && contentId == claim.contentId &&
                       view.phase == Presentation::Claimed && view.ticket == claim.ticket;
            }
            bool Matches(const IndependentBinding& binding) const noexcept
            {
                return phase == IndependentPhase::Available && contentId == binding.contentId &&
                       view.phase == Presentation::Bound && view.generation == binding.generation;
            }
        };
        winrt::guid _viewOwner{};
        uint64_t _lastClaim{};
        static constexpr uint64_t _claimLifetimeMs = 30000;
        bool _available(const IndependentSlot& slot, uint64_t now) const noexcept;
        static HRESULT _viewAccess(const Microsoft::Terminal::Control::ControlInteractivity& content, const winrt::guid& sessionId, bool& readOnly);
        // Only _content owns the control. The address stays reserved during
        // teardown, even after removal from all lookups.
        std::unordered_map<winrt::guid, IndependentSlot> _independent;
        // Buffer switches happen on the parser thread. Never take the content
        // registry lock from inside Terminal::UserResize or a VT dispatch.
        struct IndependentLedger
        {
            wil::srwlock lock;
            IndependentUsage usage;
            uint64_t rowLimit{ _rowLimit };
            uint64_t ownerRowLimit{ _ownerRowLimit };
        };
        std::shared_ptr<IndependentLedger> _independentLedger{ std::make_shared<IndependentLedger>() };
        static constexpr uint64_t _cellLimit = 16ull * 1024 * 1024;
        static constexpr uint64_t _imageLimit = 16ull * 1024 * 1024;
        static constexpr uint64_t _ownerImageLimit = 64ull * 1024 * 1024;
        static constexpr uint64_t _rowLimit = 64ull * 1024 * 1024;
        static constexpr uint64_t _ownerRowLimit = 128ull * 1024 * 1024;
        static constexpr uint32_t _recordLimit = 16;
        uint32_t _retentionMs{ 10 * 60 * 1000 };
        IndependentClock _now{ []() noexcept -> uint64_t { return GetTickCount64(); } };
        Windows::System::DispatcherQueueTimer _retentionTimer{ nullptr };
        void _ensureRetentionTimer();
        bool _expired(uint64_t finalizedAtMs, uint64_t now) const noexcept;
        enum class Retirement
        {
            StartupFailure,
            Close,
            Sweep
        };
        bool _retireIndependent(const winrt::guid& sessionId, Retirement reason, uint64_t contentId = 0, const IndependentBinding* binding = nullptr);
        uint64_t _anchorSequence(const IndependentTarget& target) const noexcept;
        static void _FenceReplacedNativeAgentProgress(TerminalContent& content);
        static void _ConfirmNativeAgentOwner(TerminalContent& content, const winrt::hstring& providerId, const std::string& sessionId, const std::string& location);
        bool _UsesNativeAgentFallback(const TerminalContent& content) const noexcept;
        std::unordered_map<uint64_t, TerminalContent> _content;
        bool _nativeAgentSessionEventsEnabled{ true };
        uint64_t _nativeAgentObservationGeneration{ 0 };
        uint64_t _nativeAgentPaneCreationSequence{ 0 };

        struct AgentBinding
        {
            winrt::hstring agentSessionId;
            winrt::hstring eventJson;
            winrt::hstring agent;
        };
        struct KeptGroup
        {
            winrt::TerminalApp::TerminalPage owner{ nullptr };
            winrt::TerminalApp::Tab tab{ nullptr };
            KeptWindowGeometry geometry;
            bool restoring{ false };
            SharedWtaLease lease;
            bool selectedOnWindowClose{ false };
        };
        // All windows share this dispatcher. Retaining the tab and its event owner
        // preserves the live pane tree, helper lifetime and background protocol routing.
        winrt::Windows::System::DispatcherQueue _dispatcher{ winrt::Windows::System::DispatcherQueue::GetForCurrentThread() };
        std::unordered_map<uint64_t, AgentBinding> _agentBindings;
        std::unordered_map<winrt::guid, KeptGroup> _keptGroups;
        uint64_t _keptGeometryCaptureOrdinal{};
        // Only kept groups own retention; the sidebar index must not keep tabs alive.
        std::unordered_map<winrt::hstring, winrt::weak_ref<winrt::TerminalApp::Tab>> _keepRunningTabs;
        void _CheckThread() const;
        void _NotifyKeptSessionsChanged() noexcept;

        void _closedHandler(const winrt::Windows::Foundation::IInspectable& sender,
                            const winrt::Windows::Foundation::IInspectable& e);
    };
}
