// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "../TerminalConnection/ConptyInput.h"
#include "../TerminalConnection/ConptyLaunch.h"
#include "../TerminalConnection/ConptyOutput.h"
#include "../TerminalConnection/SessionProcess.h"
#include "../TerminalControl/EventArgs.h"
#include "../TerminalControl/ControlCore.h"
#include "../TerminalControl/HeadlessVtQueue.h"
#include "../TerminalControl/HeadlessControl.h"
#include "../TerminalCore/Screen/Capture.h"
#include "ScreenReplica/Transport.h"
#ifdef _DEBUG
#include "ScreenReplica/ShellOwner.h"
#include "../../types/inc/colorTable.hpp"
#endif
#include "MockControlSettings.h"
#include "MockConnection.h"
#include "../../inc/TestUtils.h"
#include "../../renderer/base/renderer.hpp"
#include "../../renderer/inc/RenderEngineBase.hpp"
#include <filesystem>
#include <thread>
#include <winstring.h>
#include <winrt/Windows.Data.Json.h>

using namespace Microsoft::Console;
using namespace WEX::Logging;
using namespace WEX::TestExecution;
using namespace WEX::Common;

using namespace winrt;
using namespace winrt::Microsoft::Terminal;

namespace ControlUnitTests
{
    namespace Json = winrt::Windows::Data::Json;
    using RowText = wil::unique_any<HSTRING, decltype(&::WindowsDeleteString), ::WindowsDeleteString>;

    // Record every write, even while connecting. The connection must not hide
    // early or reordered replies by buffering, echoing or dropping them itself.
    class RecordingConnection : public winrt::implements<RecordingConnection, TerminalConnection::ITerminalConnection, TerminalConnection::IConptyDrain>
    {
    public:
        explicit RecordingConnection(TerminalConnection::ConnectionState state = TerminalConnection::ConnectionState::Connected) :
            _state{ state } {}

        void Initialize(const winrt::Windows::Foundation::Collections::ValueSet&) {}
        void Start()
        {
            ++starts;
            startSize = size;
            SetState(TerminalConnection::ConnectionState::Connecting);
        }
        void Resize(uint32_t rows, uint32_t columns)
        {
            ++resizes;
            if (auto callback = std::exchange(onResize, {}))
            {
                callback();
            }
            size = { gsl::narrow<int>(columns), gsl::narrow<int>(rows) };
        }
        void Close()
        {
            ++closes;
            SetState(TerminalConnection::ConnectionState::Closed);
        }
        winrt::guid SessionId() const { return {}; }
        TerminalConnection::ConnectionState State() const { return _state; }
        TerminalConnection::DrainStatus STDMETHODCALLTYPE TransportEnd() noexcept override { return transportEnd; }
        HRESULT STDMETHODCALLTYPE CancelAndWait(DWORD) noexcept override { return E_NOTIMPL; }
        TerminalConnection::DrainStatus transportEnd{ TerminalConnection::DrainStatus::Unverified };
        void WriteInput(const winrt::array_view<const char16_t> data)
        {
            if (auto callback = std::exchange(onWrite, {}))
            {
                callback();
            }
            input.append(reinterpret_cast<const wchar_t*>(data.data()), data.size());
        }
        void Emit(const std::wstring_view data)
        {
            TerminalOutput.raise(winrt_wstring_to_array_view(data));
        }
        void Exit(const bool failed = false)
        {
            SetState(failed ? TerminalConnection::ConnectionState::Failed : TerminalConnection::ConnectionState::Closed);
        }
        void SetState(TerminalConnection::ConnectionState state)
        {
            _state = state;
            StateChanged.raise(*this, nullptr);
        }

        int starts{};
        int resizes{};
        int closes{};
        til::size size{};
        til::size startSize{};
        std::function<void()> onWrite;
        std::function<void()> onResize;
        std::wstring input;
        til::event<TerminalConnection::TerminalOutputHandler> TerminalOutput;
        til::typed_event<TerminalConnection::ITerminalConnection, IInspectable> StateChanged;

    private:
        TerminalConnection::ConnectionState _state;
    };

    namespace
    {
        using namespace ::Microsoft::Console::Render;

        struct RecordingBudget : winrt::implements<RecordingBudget, ::Microsoft::Terminal::IHeadlessBudget>
        {
            uint64_t cells{ 12000 };
            uint64_t limit{ 12000 };
            uint64_t peak{ 12000 };
            int64_t imageLimit{ 16 * 1024 * 1024 };
            int64_t imageBytes{};
            int64_t peakImages{};
            int64_t rowLimit{ 64 * 1024 * 1024 };
            int64_t rowBytes{};
            int64_t peakRows{};

            HRESULT STDMETHODCALLTYPE AdjustRowBytes(int64_t delta) noexcept override
            {
                if (delta > rowLimit - rowBytes)
                {
                    return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
                }
                rowBytes += delta;
                peakRows = std::max(peakRows, rowBytes);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE AdjustImageBytes(int64_t delta) noexcept override
            {
                if (delta > imageLimit - imageBytes)
                {
                    return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
                }
                imageBytes += delta;
                peakImages = std::max(peakImages, imageBytes);
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE SetCellCharge(uint64_t value) noexcept override
            {
                if (value > limit)
                {
                    return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
                }
                cells = value;
                peak = std::max(peak, value);
                return S_OK;
            }
        };

        // Record the engine handoff, not the parser's working font buffer.
        class RecordingFontEngine : public RenderEngineBase
        {
        public:
            HRESULT UpdateSoftFont(std::span<const uint16_t> bits, til::size size, size_t hint) noexcept override
            try
            {
                RETURN_IF_FAILED(updateResult);
                pattern.assign(bits.begin(), bits.end());
                cell = size;
                centering = hint;
                ++updates;
                return S_OK;
            }
            CATCH_RETURN();

            std::vector<uint16_t> pattern;
            til::size cell{};
            size_t centering{};
            int updates{};
            HRESULT updateResult = S_OK;

            HRESULT StartPaint() noexcept override { return E_UNEXPECTED; }
            HRESULT EndPaint() noexcept override { return E_UNEXPECTED; }
            HRESULT Present() noexcept override { return E_UNEXPECTED; }
            HRESULT ScrollFrame() noexcept override { return E_UNEXPECTED; }
            HRESULT Invalidate(const til::rect*) noexcept override { return S_OK; }
            HRESULT InvalidateCursor(const til::rect*) noexcept override { return S_OK; }
            HRESULT InvalidateSystem(const til::rect*) noexcept override { return S_OK; }
            HRESULT InvalidateScroll(const til::point*) noexcept override { return S_OK; }
            HRESULT InvalidateAll() noexcept override { return S_OK; }
            HRESULT PaintBackground() noexcept override { return E_UNEXPECTED; }
            HRESULT PaintBufferLine(std::span<const Cluster>, til::point, bool) noexcept override { return E_UNEXPECTED; }
            HRESULT PaintBufferGridLines(GridLineSet, COLORREF, COLORREF, size_t, til::point) noexcept override { return E_UNEXPECTED; }
            HRESULT PaintSelection(const til::rect&) noexcept override { return E_UNEXPECTED; }
            HRESULT PaintCursor(const CursorOptions&) noexcept override { return E_UNEXPECTED; }
            HRESULT UpdateDrawingBrushes(const TextAttribute&, const RenderSettings&, gsl::not_null<IRenderData*>, bool, bool) noexcept override { return E_UNEXPECTED; }
            HRESULT UpdateFont(const FontInfoDesired&, FontInfo&) noexcept override { return E_UNEXPECTED; }
            HRESULT UpdateDpi(int) noexcept override { return E_UNEXPECTED; }
            HRESULT UpdateViewport(const til::inclusive_rect&) noexcept override { return E_UNEXPECTED; }
            HRESULT GetProposedFont(const FontInfoDesired&, FontInfo&, int) noexcept override { return E_UNEXPECTED; }
            HRESULT GetDirtyArea(std::span<const til::rect>&) noexcept override { return E_UNEXPECTED; }
            HRESULT GetFontSize(til::size*) noexcept override { return E_UNEXPECTED; }
            HRESULT IsGlyphWideByFont(std::wstring_view, bool*) noexcept override { return E_UNEXPECTED; }
            HRESULT _DoUpdateTitle(std::wstring_view) noexcept override { return E_UNEXPECTED; }
        };
    }

    class ControlCoreTests
    {
        BEGIN_TEST_CLASS(ControlCoreTests)
            TEST_CLASS_PROPERTY(L"TestTimeout", L"0:0:10") // 10s timeout
        END_TEST_CLASS()

        TEST_METHOD(ComPtrSettings);
        TEST_METHOD(InstantiateCore);
        TEST_METHOD(TestInitialize);
        TEST_METHOD(VisibleGridBeforePaint);
        TEST_METHOD(HeadlessGridBeforePaint);
        TEST_METHOD(LateEngineJoinsAtFrameBoundary);
        TEST_METHOD(HeadlessColdPresentation);
        TEST_METHOD(HeadlessReflowPresentation);
        TEST_METHOD(HeadlessMeasuredViewport);
        TEST_METHOD(HeadlessScaleAndRetirement);
        TEST_METHOD(HeadlessMeasuredResizeFailure);
        TEST_METHOD(HeadlessFocusHandoff);
        TEST_METHOD(HeadlessGridRejectsInvalidSizes);
        TEST_METHOD(HeadlessAlternateScreenAndScroll);
        TEST_METHOD(HeadlessReplyOrder);
        TEST_METHOD(HeadlessReplyWithStalledObserver);
        TEST_METHOD(HeadlessObserverIsolation);
        TEST_METHOD(HeadlessObserverOrderAndReplacement);
        TEST_METHOD(HeadlessObserverByteLimit);
        TEST_METHOD(HeadlessReplyRetirement);
        TEST_METHOD(HeadlessReplacementDuringReply);
        TEST_METHOD(HeadlessReplyOverflow);
        TEST_METHOD(HeadlessSynchronizedOutputDeadline);
        TEST_METHOD(HeadlessSynchronizedOutputRetirement);
        TEST_METHOD(HeadlessSoftFont);
        TEST_METHOD(ConptyOutputDrain);
        TEST_METHOD(ConptyOutputEndReasons);
        TEST_METHOD(ConptyBlockedWrite);
        TEST_METHOD(ConptyWriterOrderAndLimits);
        TEST_METHOD(HeadlessParserDrain);
        TEST_METHOD(HeadlessSequenceBudget);
        TEST_METHOD(HeadlessHyperlinkBudget);
        TEST_METHOD(HeadlessSecondaryHyperlinkBudget);
        TEST_METHOD(HeadlessLimitDuringResize);
        TEST_METHOD(HeadlessFinalScreen);
        TEST_METHOD(HeadlessFinalScreenBoundaries);
        TEST_METHOD(HeadlessFinalScreenLimit);
        TEST_METHOD(HeadlessResizeSignal);
        TEST_METHOD(HeadlessResizeEndBarrier);
        TEST_METHOD(HeadlessAlternateBudget);
        TEST_METHOD(HeadlessPageBudget);
        TEST_METHOD(HeadlessPageRefusal);
        TEST_METHOD(HeadlessImageBudget);
        TEST_METHOD(HeadlessImageCopies);
        TEST_METHOD(HeadlessRowText);
        TEST_METHOD(HeadlessRowAttributes);
        TEST_METHOD(HeadlessRowOffsets);
        TEST_METHOD(HeadlessRowCopies);
        TEST_METHOD(HeadlessImageDecode);
        TEST_METHOD(NativeConptyProjectedGrid);
        TEST_METHOD(NativeConptyInvalidLaunch);
        TEST_METHOD(NativeConptyFastExit);
        TEST_METHOD(NativeConptyStartupClose);
        TEST_METHOD(NativeConptyStalledObserver);
        TEST_METHOD(NativeConptyLaunchFailure);
        TEST_METHOD(NativeConptyRoundTrip);
        TEST_METHOD(NativeConptyRootExit);
        TEST_METHOD(NativeConptyCancel);
        TEST_METHOD(NativeConptyDrainDeadline);
        TEST_METHOD(ScreenStreamConpty);
        TEST_METHOD(ShowScreenReplica);
#ifdef _DEBUG
        TEST_METHOD(ScreenInputConpty);
        TEST_METHOD(ShowScreenPowerShell);
        TEST_METHOD(StopScreenPowerShell);
        void _screenPowerShell(bool stopOnly);
#endif
        enum class NativeCase
        {
            RoundTrip,
            RootExit,
            Observer,
            Cancel,
            Deadline
        };
        void _nativeConptyRoundTrip(NativeCase scenario);
        TEST_METHOD(TestAdjustAcrylic);

        TEST_METHOD(TestFreeAfterClose);

        TEST_METHOD(TestFontInitializedInCtor);

        TEST_METHOD(TestClearScrollback);
        TEST_METHOD(TestClearScreen);
        TEST_METHOD(TestClearAll);
        TEST_METHOD(TestReadEntireBuffer);
        TEST_METHOD(TestReadBufferTail);
        TEST_METHOD(TestReadLastPromptBoundedNoOutput);
        TEST_METHOD(TestReadLastPromptBoundedSkipsUnfinished);
        TEST_METHOD(TestReadLastPromptBoundedWrapAndLimits);
        TEST_METHOD(TestReadLastPromptBoundedUnicode);
        TEST_METHOD(TestReadLastPromptBoundedInvalidLimits);

        TEST_METHOD(TestSelectCommandSimple);
        TEST_METHOD(TestSelectOutputSimple);
        TEST_METHOD(TestCommandContext);
        TEST_METHOD(TestCommandContextWithPwshGhostText);

        TEST_METHOD(TestSelectOutputScrolling);
        TEST_METHOD(TestSelectOutputExactWrap);

        TEST_METHOD(TestSimpleClickSelection);
        TEST_METHOD(ProgramStatusJsonAndTaskbar);
        TEST_METHOD(ProgramStatusFreshnessDoesNotDependOnRepresentative);
        TEST_METHOD(ProgramStatusResultsAndAcknowledgment);
        TEST_METHOD(ProgramStatusConnectionLifecycle);
        TEST_METHOD(ProgramStatusCoalescesInvalidations);
        TEST_METHOD(ProgramStatusCallbackDoesNotWaitForDispatcherSetup);
        TEST_METHOD(ProgramStatusInheritedAppLifecycle);

        TEST_CLASS_SETUP(ModuleSetup)
        {
            winrt::init_apartment(winrt::apartment_type::single_threaded);

            return true;
        }
        TEST_CLASS_CLEANUP(ClassCleanup)
        {
            winrt::uninit_apartment();
            return true;
        }

        std::tuple<winrt::com_ptr<MockControlSettings>, winrt::com_ptr<MockConnection>> _createSettingsAndConnection()
        {
            Log::Comment(L"Create settings object");
            auto settings = winrt::make_self<MockControlSettings>();
            VERIFY_IS_NOT_NULL(settings);

            Log::Comment(L"Create connection object");
            auto conn = winrt::make_self<MockConnection>();
            VERIFY_IS_NOT_NULL(conn);

            return { settings, conn };
        }

        winrt::com_ptr<Control::implementation::ControlCore> createCore(Control::IControlSettings settings,
                                                                        TerminalConnection::ITerminalConnection conn)
        {
            Log::Comment(L"Create ControlCore object");

            auto core = winrt::make_self<Control::implementation::ControlCore>(settings, settings, conn);
            core->_inUnitTests = true;
            return core;
        }

        void _standardInit(winrt::com_ptr<Control::implementation::ControlCore> core)
        {
            // "Consolas" ends up with an actual size of 9x19 at 96DPI. So
            // let's just arbitrarily start with a 270x380px (30x20 chars) window
            core->Initialize(270, 380, 1.0);
#ifndef NDEBUG
            core->_terminal->_suppressLockChecks = true;
#endif
            VERIFY_IS_TRUE(core->_initializedTerminal);
            VERIFY_ARE_EQUAL(20, core->_terminal->GetViewport().Height());
        }
    };

    void ControlCoreTests::ProgramStatusJsonAndTaskbar()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        _standardInit(core);
        core->_terminal->SetProgramStatusEnabled(true);
        conn->Emit(L"\x1b]9;4;1;17\x7");
        VERIFY_ARE_EQUAL(1u, core->TaskbarState());

        conn->Emit(L"\x1b]7501;state=done:app=test\x7"
                   L"\x1b]7501;id=job:state=working:progress=42:title=SGk=:msg=b2s=\x7");
        auto json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_IS_TRUE(json.GetNamedBoolean(L"observed"));
        VERIFY_IS_TRUE(json.HasKey(L"native_lease_active"));
        VERIFY_IS_TRUE(json.GetNamedBoolean(L"native_lease_active"));
        VERIFY_ARE_EQUAL(L"working", json.GetNamedString(L"state"));
        VERIFY_ARE_EQUAL(42.0, json.GetNamedNumber(L"progress"));
        VERIFY_ARE_EQUAL(L"ok", json.GetNamedString(L"message"));
        VERIFY_ARE_EQUAL(L"job", json.GetNamedString(L"task_id"));
        VERIFY_ARE_EQUAL(L"Hi", json.GetNamedString(L"title"));
        VERIFY_ARE_EQUAL(1.0, json.GetNamedNumber(L"working"));
        VERIFY_ARE_EQUAL(1.0, json.GetNamedNumber(L"done"));
        const auto records = json.GetNamedArray(L"records");
        VERIFY_ARE_EQUAL(2u, records.Size());
        bool found = false;
        for (const auto& value : records)
        {
            const auto record = value.GetObject();
            if (record.GetNamedString(L"id") == L"job")
            {
                found = true;
                VERIFY_ARE_EQUAL(L"test", record.GetNamedString(L"app"));
                VERIFY_ARE_EQUAL(L"Hi", record.GetNamedString(L"title"));
                VERIFY_ARE_EQUAL(L"ok", record.GetNamedString(L"message"));
                VERIFY_IS_FALSE(record.GetNamedBoolean(L"unread"));
            }
        }
        VERIFY_IS_TRUE(found);
        VERIFY_ARE_EQUAL(1u, core->TaskbarState());
        VERIFY_ARE_EQUAL(42u, core->TaskbarProgress());

        conn->Emit(L"\x1b]7501;id=other:state=working:progress=65\x7");
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(Json::JsonValueType::Null, json.GetNamedValue(L"progress").ValueType());
        VERIFY_ARE_EQUAL(3u, core->TaskbarState());
        conn->Emit(L"\x1b]7501;id=approval:state=blocked:kind=permission\x7");
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(L"blocked", json.GetNamedString(L"state"));
        VERIFY_ARE_EQUAL(L"permission", json.GetNamedString(L"kind"));
        VERIFY_ARE_EQUAL(4u, core->TaskbarState());

        conn->Emit(L"\x1b]133;A\x7");
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_IS_FALSE(json.GetNamedBoolean(L"native_lease_active"));
        VERIFY_ARE_EQUAL(1u, json.GetNamedArray(L"records").Size());
        VERIFY_ARE_EQUAL(1.0, json.GetNamedNumber(L"done"));
        VERIFY_ARE_EQUAL(0.0, json.GetNamedNumber(L"working"));
        VERIFY_ARE_EQUAL(0.0, json.GetNamedNumber(L"blocked"));
        VERIFY_ARE_EQUAL(0u, core->TaskbarState());
        VERIFY_ARE_EQUAL(0u, core->TaskbarProgress());

        conn->Emit(L"\x1b]9;4;1;99\x7");
        VERIFY_ARE_EQUAL(1u, core->TaskbarState());
        VERIFY_ARE_EQUAL(99u, core->TaskbarProgress());
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_IS_TRUE(json.GetNamedBoolean(L"observed"));
        VERIFY_IS_FALSE(json.GetNamedBoolean(L"native_lease_active"));
    }

    void ControlCoreTests::ProgramStatusFreshnessDoesNotDependOnRepresentative()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        _standardInit(core);
        core->_terminal->SetProgramStatusEnabled(true);
        conn->Emit(L"\x1b]7501;id=approval:state=blocked:kind=permission\x7");
        auto json = Json::JsonObject::Parse(core->ProgramStatusJson());
        for (const auto* report : { L"\x1b]7501;id=job:state=working\x7", L"\x1b]7501;id=job:state=working\x7" })
        {
            const auto baseline = json.GetNamedNumber(L"revision");
            conn->Emit(report);
            json = Json::JsonObject::Parse(core->ProgramStatusJson());
            VERIFY_ARE_EQUAL(L"approval", json.GetNamedString(L"task_id"));
            VERIFY_IS_TRUE(json.GetNamedNumber(L"report_revision") > baseline);
        }

        conn->Emit(L"\x1b]7501;id=finished:state=done\x7");
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        const auto reportRevision = json.GetNamedNumber(L"report_revision");
        core->AcknowledgeProgramStatusForUserInput();
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(0.0, json.GetNamedNumber(L"unseen_done"));
        VERIFY_ARE_EQUAL(reportRevision, json.GetNamedNumber(L"report_revision"));
        conn->Emit(L"\x1b]7501;?\x7");
        VERIFY_ARE_EQUAL(reportRevision, Json::JsonObject::Parse(core->ProgramStatusJson()).GetNamedNumber(L"report_revision"));
        conn->Emit(L"\x1b" L"c");
        VERIFY_ARE_EQUAL(0.0, Json::JsonObject::Parse(core->ProgramStatusJson()).GetNamedNumber(L"report_revision"));
    }

    void ControlCoreTests::ProgramStatusResultsAndAcknowledgment()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        _standardInit(core);
        core->_terminal->SetProgramStatusEnabled(true);
        conn->Emit(L"\x1b]7501;state=done\x7");
        const auto firstRevision = core->_terminal->GetProgramStatusSnapshot().revision;
        conn->Emit(L"\x1b]7501;id=job:state=done:msg=ZmluaXNoZWQ=\x7\x1b]7501;id=job:state=idle\x7");
        auto json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(2.0, json.GetNamedNumber(L"unseen_done"));
        VERIFY_ARE_EQUAL(0u, core->TaskbarState());
        bool retainedResult = false;
        for (const auto& value : json.GetNamedArray(L"results"))
        {
            const auto result = value.GetObject();
            if (result.GetNamedString(L"id") == L"job")
            {
                retainedResult = true;
                VERIFY_ARE_EQUAL(hstring{ L"done" }, result.GetNamedString(L"state"));
                VERIFY_ARE_EQUAL(hstring{ L"finished" }, result.GetNamedString(L"message"));
                VERIFY_IS_TRUE(result.GetNamedBoolean(L"unread"));
            }
        }
        VERIFY_IS_TRUE(retainedResult);

        conn->Emit(L"\x1b]7501;?\x1b\\");
        VERIFY_IS_FALSE(conn->input.empty());
        core->SendInput(L"programmatic");
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(2.0, json.GetNamedNumber(L"unseen_done"));
        core->AcknowledgeProgramStatus(firstRevision);
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(1.0, json.GetNamedNumber(L"unseen_done"));
        const auto observedRevision = core->_terminal->GetProgramStatusSnapshot().revision;
        conn->Emit(L"\x1b]7501;id=job:state=error\x7");
        core->AcknowledgeProgramStatus(observedRevision);
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(1.0, json.GetNamedNumber(L"unseen_error"));
        VERIFY_ARE_EQUAL(2u, core->TaskbarState());
        core->AcknowledgeProgramStatus(core->_terminal->GetProgramStatusSnapshot().revision);
        VERIFY_ARE_EQUAL(0u, core->TaskbarState());
        conn->Emit(L"\x1b]7501;id=job:state=error:msg=Zmlyc3Q=\x7");
        core->ProgramStatusJson();
        conn->Emit(L"\x1b]7501;id=job:state=error:msg=bGF0ZXI=\x7");
        core->AcknowledgeProgramStatusForUserInput();
        VERIFY_ARE_EQUAL(1.0, Json::JsonObject::Parse(core->ProgramStatusJson()).GetNamedNumber(L"unseen_error"));
        core->AcknowledgeProgramStatusForUserInput();
        VERIFY_ARE_EQUAL(0u, core->TaskbarState());
    }

    void ControlCoreTests::ProgramStatusConnectionLifecycle()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        _standardInit(core);
        core->_terminal->SetProgramStatusEnabled(true);
        conn->Emit(L"\x1b]7501;id=live:state=working\x7\x1b]7501;id=final:state=done\x7");
        core->Detach();
        core->AttachToNewControl();
        VERIFY_ARE_EQUAL(2u, core->_terminal->GetProgramStatusSnapshot().records.size());
        conn->Exit();
        auto json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(0.0, json.GetNamedNumber(L"working"));
        VERIFY_ARE_EQUAL(1.0, json.GetNamedNumber(L"done"));
        VERIFY_ARE_EQUAL(1.0, json.GetNamedNumber(L"unseen_done"));
        VERIFY_IS_FALSE(json.GetNamedBoolean(L"native_lease_active"));
        conn->Emit(L"\x1b]9;4;1;64\x7");
        VERIFY_ARE_EQUAL(1u, core->TaskbarState());
        VERIFY_ARE_EQUAL(64u, core->TaskbarProgress());
        conn->Emit(L"\x1b]7501;id=late-live:state=working\x7\x1b]7501;id=late-result:state=done\x7");
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_ARE_EQUAL(0.0, json.GetNamedNumber(L"working"));
        VERIFY_ARE_EQUAL(2.0, json.GetNamedNumber(L"unseen_done"));
        const auto oldRevision = core->_terminal->GetProgramStatusSnapshot().revision;

        const auto replacement = winrt::make_self<RecordingConnection>();
        core->Connection(*replacement);
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_IS_FALSE(json.GetNamedBoolean(L"observed"));
        VERIFY_ARE_EQUAL(0u, json.GetNamedArray(L"records").Size());
        replacement->Emit(L"\x1b]7501;state=done\x7");
        core->AcknowledgeProgramStatus(oldRevision);
        VERIFY_ARE_EQUAL(1.0, Json::JsonObject::Parse(core->ProgramStatusJson()).GetNamedNumber(L"unseen_done"));
        replacement->Emit(L"\x1b]7501;state=working\x7");
        replacement->Exit(true);
        core->AcknowledgeProgramStatus(core->_terminal->GetProgramStatusSnapshot().revision);
        VERIFY_ARE_EQUAL(2u, core->TaskbarState());
        core->Close();
        json = Json::JsonObject::Parse(core->ProgramStatusJson());
        VERIFY_IS_FALSE(json.GetNamedBoolean(L"observed"));
        VERIFY_ARE_EQUAL(0u, json.GetNamedArray(L"records").Size());
        VERIFY_ARE_EQUAL(0.0, json.GetNamedNumber(L"unseen_done"));
    }

    void ControlCoreTests::ProgramStatusCoalescesInvalidations()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        _standardInit(core);
        core->_terminal->SetProgramStatusEnabled(true);
        wil::unique_event changed;
        changed.create();
        std::atomic<uint32_t> count{ 0 };
        const auto revoker = core.as<Control::ControlCore>().ProgramStatusChanged(winrt::auto_revoke, [&](const auto&, const auto&) {
            ++count;
            changed.SetEvent();
        });
        conn->Emit(L"\x1b]7501;id=job:state=working\x7\x1b]7501;id=job:state=done\x7\x1b]7501;id=job:state=idle\x7");
        VERIFY_IS_TRUE(changed.wait(3000));
        VERIFY_ARE_EQUAL(1u, count.load());
        VERIFY_ARE_EQUAL(1.0, Json::JsonObject::Parse(core->ProgramStatusJson()).GetNamedNumber(L"unseen_done"));
    }

    void ControlCoreTests::ProgramStatusCallbackDoesNotWaitForDispatcherSetup()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        _standardInit(core);
        core->_terminal->SetProgramStatusEnabled(true);
        {
            const auto setupLock = core->_shared.lock();
            const auto streamLock = core->_terminal->LockForWriting();
            core->_terminal->ApplyProgramStatus(*::Microsoft::Console::VirtualTerminal::ProgramStatus::Parse(L"state=done"));
        }
        VERIFY_ARE_EQUAL(1u, core->_terminal->GetProgramStatusSnapshot().results.size());
    }

    void ControlCoreTests::ProgramStatusInheritedAppLifecycle()
    {
        const auto findApp = [](const Json::JsonArray& values, const hstring& id) {
            for (const auto& value : values)
            {
                const auto item = value.GetObject();
                if (item.GetNamedString(L"id") == id)
                {
                    const auto app = item.GetNamedValue(L"app");
                    return app.ValueType() == Json::JsonValueType::String ? app.GetString() : hstring{};
                }
            }
            return hstring{};
        };

        const auto settings = winrt::make_self<MockControlSettings>();
        const auto promptConnection = winrt::make_self<RecordingConnection>();
        const auto promptCore = createCore(*settings, *promptConnection);
        _standardInit(promptCore);
        promptCore->_terminal->SetProgramStatusEnabled(true);
        promptConnection->Emit(L"\x1b]7501;state=working:app=copilot\x7"
                               L"\x1b]7501;state=done:id=task\x7"
                               L"\x1b]7501;state=working:app=builder\x7"
                               L"\x1b]133;A\x7");
        auto json = Json::JsonObject::Parse(promptCore->ProgramStatusJson());
        VERIFY_ARE_EQUAL(hstring{ L"builder" }, findApp(json.GetNamedArray(L"records"), L"task"));
        VERIFY_ARE_EQUAL(hstring{ L"copilot" }, findApp(json.GetNamedArray(L"results"), L"task"));

        const auto exitConnection = winrt::make_self<RecordingConnection>();
        const auto exitCore = createCore(*settings, *exitConnection);
        _standardInit(exitCore);
        exitCore->_terminal->SetProgramStatusEnabled(true);
        exitConnection->Emit(L"\x1b]7501;state=working:app=claude\x7"
                             L"\x1b]7501;state=error:id=task\x7");
        exitConnection->Exit();
        json = Json::JsonObject::Parse(exitCore->ProgramStatusJson());
        VERIFY_ARE_EQUAL(hstring{ L"claude" }, findApp(json.GetNamedArray(L"records"), L"task"));
        VERIFY_ARE_EQUAL(hstring{ L"claude" }, findApp(json.GetNamedArray(L"results"), L"task"));
    }

    void ControlCoreTests::ComPtrSettings()
    {
        Log::Comment(L"Just make sure we can instantiate a settings obj in a com_ptr");
        auto settings = winrt::make_self<MockControlSettings>();

        Log::Comment(L"Verify literally any setting, it doesn't matter");
        VERIFY_ARE_EQUAL(DEFAULT_FOREGROUND, settings->DefaultForeground());
    }

    void ControlCoreTests::InstantiateCore()
    {
        auto [settings, conn] = _createSettingsAndConnection();

        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
    }

    void ControlCoreTests::TestInitialize()
    {
        auto [settings, conn] = _createSettingsAndConnection();

        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);

        VERIFY_IS_FALSE(core->_initializedTerminal);
        // "Consolas" ends up with an actual size of 9x19 at 96DPI. So
        // let's just arbitrarily start with a 270x380px (30x20 chars) window
        core->Initialize(270, 380, 1.0);
#ifndef NDEBUG
        core->_terminal->_suppressLockChecks = true;
#endif
        VERIFY_IS_TRUE(core->_initializedTerminal);
        VERIFY_ARE_EQUAL(30, core->_terminal->GetViewport().Width());
        const auto state = core.as<Control::ICoreState>();
        VERIFY_ARE_EQUAL(30, state.ViewWidth());
        VERIFY_ARE_EQUAL(20, state.ViewHeight());

        core->SizeChanged(450, 380);
        VERIFY_ARE_EQUAL(50, core->_terminal->GetViewport().Width());
        VERIFY_ARE_EQUAL(50, state.ViewWidth());
        VERIFY_ARE_EQUAL(20, state.ViewHeight());
    }

    void ControlCoreTests::VisibleGridBeforePaint()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>(State::NotConnected);
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        VERIFY_IS_FALSE(core->Initialize(0, 0, 1.0f));
        VERIFY_ARE_EQUAL(0, conn->resizes);
        VERIFY_IS_TRUE(core->Initialize(270, 380, 1.0f));
        VERIFY_IS_TRUE(static_cast<bool>(core->_renderEngine));
        VERIFY_IS_FALSE(core->InitializeHeadless({ 120, 40 }));
        VERIFY_ARE_EQUAL(1, conn->resizes);
        conn->Start();
        VERIFY_IS_TRUE((conn->startSize == til::size{ 30, 20 }));
        conn->Emit(L"\x1b[3;5H\x1b[6n");
        VERIFY_IS_TRUE(conn->input.empty());
        conn->SetState(State::Connected);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;5R" }, conn->input);
        // Unlike initial grid creation, a layout change requires dispatcher
        // access. Exercise the normal thread check even on a TAEF worker.
        if (core->_dispatcher.HasThreadAccess())
        {
            core->SizeChanged(450, 380);
        }
        else
        {
            wil::shared_event resized;
            resized.create();
            VERIFY_IS_TRUE(core->_dispatcher.TryEnqueue([core, resized] {
                core->SizeChanged(450, 380);
                resized.SetEvent();
            }));
            VERIFY_IS_TRUE(resized.wait(3000));
        }
        VERIFY_IS_TRUE((conn->size == til::size{ 50, 20 }));
        VERIFY_ARE_EQUAL(1, conn->starts);
    }

    void ControlCoreTests::LateEngineJoinsAtFrameBoundary()
    {
        // Park one engine outside the grid lock, precisely where UIA can be
        // registered concurrently. No device, GUI thread or time-based race.
        struct FrameEngine final : RecordingFontEngine
        {
            wil::unique_event arrived{ wil::EventOptions::ManualReset };
            wil::unique_event release;
            std::atomic<bool> started{}, premature{}, timedOut{};
            HRESULT UpdateViewport(const til::inclusive_rect&) noexcept override { return S_OK; }
            HRESULT StartPaint() noexcept override
            {
                started = true;
                return S_FALSE;
            }
            void WaitUntilCanRender() noexcept override
            {
                if (!started)
                {
                    premature = true;
                }
            }
            HRESULT Present() noexcept override
            {
                if (!started)
                {
                    premature = true;
                }
                arrived.SetEvent();
                if (release && !release.wait(3000))
                {
                    timedOut = true;
                }
                return S_OK;
            }
        } first, late;
        first.release.create(wil::EventOptions::ManualReset);
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 24 }));
        const auto stop = wil::scope_exit([&]() noexcept {
            first.release.SetEvent();
            core->_renderer->TriggerTeardown();
        });
        {
            const auto lock = core->_terminal->LockForWriting();
            core->_renderer->AddRenderEngine(&first);
            core->_renderer->TriggerRedrawAll();
            core->_renderer->EnablePainting();
        }
        VERIFY_IS_TRUE(first.arrived.wait(3000));
        {
            const auto lock = core->_terminal->LockForWriting();
            core->_renderer->AddRenderEngine(&late);
            core->_renderer->TriggerRedrawAll();
        }
        first.release.SetEvent();
        VERIFY_IS_TRUE(late.arrived.wait(3000));
        core->Close();
        VERIFY_IS_FALSE(core->_renderer->IsPaintingEnabled());
        VERIFY_IS_FALSE(first.timedOut.load());
        VERIFY_IS_TRUE(late.started.load());
        VERIFY_IS_FALSE(late.premature.load());
        const auto lock = core->_terminal->LockForWriting();
        core->_renderer->RemoveRenderEngine(&late);
        core->_renderer->RemoveRenderEngine(&first);
    }

    void ControlCoreTests::HeadlessGridBeforePaint()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>(State::NotConnected);
        // Use normal callback dispatch, with no TermControl or layout pass.
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        VERIFY_ARE_EQUAL(0, conn->starts);
        VERIFY_ARE_EQUAL(1, conn->resizes);
        conn->Start();
        VERIFY_IS_TRUE((conn->startSize == til::size{ 120, 40 }));
        conn->SetState(State::Connected);
        conn->Emit(L"\x1b[2J\x1b[3;5HABCDE\x1b[3;");
        conn->Emit(L"7Hxy\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;9R" }, conn->input);

        const auto resizes = conn->resizes;
        VERIFY_IS_FALSE(core->InitializeHeadless({ 80, 25 }));
        VERIFY_IS_FALSE(core->Initialize(640, 480, 1.0f));
        settings->FontSize(16.0f);
        core->UpdateSettings(*settings, *settings);
        core->EnablePainting();
        core->ResumeRendering();
        core->SizeOrScaleChanged(640, 480, 2.0f);
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        VERIFY_ARE_EQUAL(0.0f, core->_compositionScale);
        VERIFY_ARE_EQUAL(0ull, core->SwapChainHandle());
        VERIFY_ARE_EQUAL(resizes, conn->resizes);
        VERIFY_ARE_EQUAL(1, conn->starts);
        VERIFY_ARE_EQUAL(120, core->ViewWidth());
        VERIFY_ARE_EQUAL(40, core->ViewHeight());
        {
            const auto lock = core->_terminal->LockForReading();
            const auto [buffer, viewport, isMainBuffer] = core->_terminal->GetBufferAndViewport();
            VERIFY_IS_TRUE(isMainBuffer);
            VERIFY_IS_TRUE(buffer.GetRowByOffset(viewport.top + 2).GetText(4, 9) == L"ABxyE");
            VERIFY_IS_TRUE((buffer.GetCursor().GetPosition() - viewport.origin() == til::point{ 8, 2 }));
        }
        core->Close();
        core->Close();
        VERIFY_ARE_EQUAL(1, conn->closes);
        VERIFY_IS_FALSE(core->InitializeHeadless({ 120, 40 }));
    }

    static auto presentationDispatcher(const winrt::Windows::System::DispatcherQueue& dispatcher)
    {
        return [dispatcher](auto action) {
            if (dispatcher.HasThreadAccess())
            {
                return action();
            }
            auto result = std::make_shared<HRESULT>(E_PENDING);
            wil::shared_event done;
            done.create();
            VERIFY_IS_TRUE(dispatcher.TryEnqueue([action, result, done] {
                *result = action();
                done.SetEvent();
            }));
            VERIFY_IS_TRUE(done.wait(5000));
            return *result;
        };
    }

    void ControlCoreTests::HeadlessColdPresentation()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>(State::NotConnected);
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->Start();
        conn->transportEnd = TerminalConnection::DrainStatus::Pending;
        conn->SetState(State::Connected);
        conn->Emit(L"\x1b[2J\x1b[3;5HABCDE\x1b[3;7Hxy\x1b[6n");
        const auto grid = [&] {
            const auto lock = core->_terminal->LockForReading();
            return &core->_terminal->GetTextBuffer();
        };
        const auto original = grid();
        const auto onDispatcher = presentationDispatcher(core->_dispatcher);
        const auto bind = [&](float width) {
            return onDispatcher([core, width] { return core->InitializeColdPresentation(width, 760, 1.0f); });
        };
        const auto rebind = [&](float width) {
            return onDispatcher([core, width] { return core->ReattachPresentation(width, 760, 1.0f); });
        };
        // Same 9 x 19 font as VisibleGridBeforePaint. No fallback resize.
        VERIFY_ARE_EQUAL(E_ILLEGAL_METHOD_CALL, rebind(1080));
        VERIFY_ARE_EQUAL(E_INVALIDARG, bind(0));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BAD_LENGTH), bind(1079));
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        VERIFY_ARE_EQUAL(0.0f, core->_compositionScale);
        VERIFY_IS_FALSE(core->Initialize(1080, 760, 1.0f));
        VERIFY_ARE_EQUAL(S_OK, bind(1080));
        VERIFY_IS_TRUE(static_cast<bool>(core->_renderEngine));
        VERIFY_ARE_EQUAL(E_ILLEGAL_METHOD_CALL, bind(1080));
        VERIFY_IS_TRUE(grid() == original);
        VERIFY_ARE_EQUAL(1, conn->starts);
        VERIFY_ARE_EQUAL(1, conn->resizes);
        VERIFY_ARE_EQUAL(12000ull, budget->peak);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;9R" }, conn->input);
        {
            const auto lock = core->_terminal->LockForReading();
            VERIFY_IS_TRUE(original->GetRowByOffset(2).GetText(4, 9) == L"ABxyE");
            VERIFY_IS_TRUE((original->GetCursor().GetPosition() == til::point{ 8, 2 }));
        }
        // Force the old timer to enqueue on this very dispatcher before
        // detaching. A new listener must not inherit the old notification.
        const auto firstEpoch = core->_presentationGeneration;
        const auto idle = std::make_shared<std::atomic<unsigned>>();
        VERIFY_SUCCEEDED(onDispatcher([core, idle] {
            core->SizeChanged(270, 380); // No legacy UI resize while presenting a retained grid.
            auto& pending = *core->_shared.lock_shared()->outputIdle;
            pending();
            pending.flush();
            core->Detach();
            core->OutputIdle([idle](auto&&, auto&&) { ++*idle; });
            return S_OK;
        }));
        VERIFY_SUCCEEDED(onDispatcher([] { return S_OK; })); // Drain earlier dispatcher work.
        VERIFY_ARE_EQUAL(0u, idle->load());
        VERIFY_ARE_EQUAL(1, conn->resizes);
        VERIFY_ARE_EQUAL(120, core->ViewWidth());
        VERIFY_ARE_EQUAL(E_ILLEGAL_METHOD_CALL, bind(1080)); // No reattach through the first-bind entry.
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        VERIFY_IS_TRUE(grid() == original);
        VERIFY_ARE_EQUAL(0, conn->closes);
        conn->Emit(L"\x1b[4;6HNEW42\x1b[4;10H\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;9R\x1b[4;10R" }, conn->input);
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BAD_LENGTH), rebind(1079));
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        VERIFY_IS_FALSE(static_cast<bool>(core->_shared.lock_shared()->outputIdle));
        VERIFY_ARE_EQUAL(S_OK, rebind(1080));
        VERIFY_ARE_EQUAL(E_ILLEGAL_METHOD_CALL, rebind(1080));
        VERIFY_IS_TRUE(grid() == original);
        {
            const auto lock = core->_terminal->LockForReading();
            VERIFY_IS_TRUE(original->GetRowByOffset(2).GetText(4, 9) == L"ABxyE");
            VERIFY_IS_TRUE(original->GetRowByOffset(3).GetText(5, 10) == L"NEW42");
        }
        const auto swaps = std::make_shared<std::atomic<unsigned>>();
        VERIFY_SUCCEEDED(onDispatcher([core, firstEpoch, swaps] {
            // Exercise the delivery half of a posted handoff without a device.
            core->SwapChainChanged([swaps](auto&&, auto&&) { ++*swaps; });
            winrt::handle live{ CreateEventW(nullptr, TRUE, FALSE, nullptr) };
            winrt::handle stale{ CreateEventW(nullptr, TRUE, FALSE, nullptr) };
            RETURN_HR_IF(E_FAIL, !live || !stale);
            const auto expected = reinterpret_cast<uint64_t>(live.get());
            core->_publishSwapChain(core->_presentationGeneration, std::move(live));
            core->_publishSwapChain(firstEpoch, std::move(stale));
            RETURN_HR_IF(E_FAIL, core->SwapChainHandle() != expected);
            auto& pending = *core->_shared.lock_shared()->outputIdle;
            pending();
            pending.flush();
            return S_OK;
        }));
        VERIFY_SUCCEEDED(onDispatcher([core] {
            core->Detach();
            return S_OK;
        }));
        VERIFY_ARE_EQUAL(1u, swaps->load());
        VERIFY_ARE_EQUAL(1u, idle->load());
        VERIFY_ARE_EQUAL(0ull, core->SwapChainHandle());
        VERIFY_ARE_EQUAL(1, conn->resizes);
        VERIFY_ARE_EQUAL(1, conn->starts);
        VERIFY_ARE_EQUAL(0, conn->closes);
        conn->transportEnd = TerminalConnection::DrainStatus::TransportEof;
        VERIFY_ARE_EQUAL(RO_E_CLOSED, rebind(1080));
        VERIFY_ARE_EQUAL(RO_E_CLOSED, bind(1080));
        core->Close();
        VERIFY_ARE_EQUAL(1, conn->closes);
    }

    void ControlCoreTests::HeadlessReflowPresentation()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>(State::NotConnected);
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->Start();
        conn->transportEnd = TerminalConnection::DrainStatus::Pending;
        conn->SetState(State::Connected);
        conn->Emit(L"\x1b[3;5HABxyE");
        const auto onDispatcher = presentationDispatcher(core->_dispatcher);
        const auto detach = [core] {
            core->Detach();
            return S_OK;
        };
        const auto present = [core] { return core->ReattachPresentation(720, 475, 1.0f); }; // 80 x 25, 9 x 19 font
        VERIFY_SUCCEEDED(onDispatcher([core] { return core->InitializeColdPresentation(1080, 760, 1.0f); }));
        VERIFY_ARE_EQUAL(E_ILLEGAL_METHOD_CALL, core->ResizeGrid(80, 25));
        VERIFY_SUCCEEDED(onDispatcher(detach));
        conn->Emit(L"\x1b[6;1H" + std::wstring(80, L'x') + L"     WRAP5\x1b[6;90H\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[6;90R" }, conn->input);
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BAD_LENGTH), onDispatcher(present));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(1, conn->resizes);
        budget->limit = 12800;
        HRESULT premature = E_PENDING;
        conn->onResize = [&] {
            // Local reflow is visible but transport handoff is still pending.
            // No engine may start yet, and the CPR must wait for submission.
            premature = onDispatcher(present);
            conn->Emit(L"\x1b[6n");
            VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[6;90R" }, conn->input);
        };
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(E_ILLEGAL_METHOD_CALL, premature);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[6;90R\x1b[7;10R" }, conn->input);
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BAD_LENGTH), onDispatcher([core] { return core->ReattachPresentation(711, 475, 1.0f); }));
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        VERIFY_ARE_EQUAL(S_OK, onDispatcher(present));
        {
            const auto lock = core->_terminal->LockForReading();
            const auto& grid = core->_terminal->GetTextBuffer();
            VERIFY_IS_TRUE(grid.GetRowByOffset(2).GetText(4, 9) == L"ABxyE");
            VERIFY_IS_TRUE(grid.GetRowByOffset(5).WasWrapForced());
            VERIFY_IS_TRUE(grid.GetRowByOffset(6).GetText(5, 10) == L"WRAP5");
        }
        VERIFY_SUCCEEDED(onDispatcher(detach));
        VERIFY_ARE_EQUAL(5600ull, budget->cells);
        VERIFY_ARE_EQUAL(12800ull, budget->peak);
        VERIFY_ARE_EQUAL(2, conn->resizes);
        VERIFY_ARE_EQUAL(1, conn->starts);
        VERIFY_ARE_EQUAL(0, conn->closes);
        core->Close();
    }

    void ControlCoreTests::HeadlessMeasuredViewport()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = TerminalConnection::DrainStatus::Pending;
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        const auto ui = presentationDispatcher(core->_dispatcher);
        Control::PanelMeasurement panel;
        const auto measure = [&](float w, float h) {
            return ui([&] { return core->MeasureViewport(w, h, 1, panel); });
        };
        VERIFY_ARE_EQUAL(E_PENDING, measure(0, 475));
        VERIFY_ARE_EQUAL(E_PENDING, measure(8, 475));
        VERIFY_ARE_EQUAL(E_INVALIDARG, measure(720, 32768));
        VERIFY_ARE_EQUAL(S_FALSE, measure(900, 570));
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        VERIFY_ARE_EQUAL(100u, panel.grid.columns);
        VERIFY_ARE_EQUAL(30u, panel.grid.rows);
        const auto expired = panel.grid;
        VERIFY_ARE_EQUAL(RPC_E_WRONG_THREAD, ui([&] { return core->ResizeMeasuredGrid(expired); }));
        VERIFY_ARE_EQUAL(S_FALSE, measure(900, 570));
        const auto retry = HRESULT_FROM_WIN32(ERROR_RETRY);
        VERIFY_ARE_EQUAL(retry, core->ResizeMeasuredGrid(expired));
        auto wrong = panel.grid;
        ++wrong.rows;
        VERIFY_ARE_EQUAL(retry, core->ResizeMeasuredGrid(wrong));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), core->ResizeMeasuredGrid(panel.grid));
        VERIFY_ARE_EQUAL(1, conn->resizes);
        VERIFY_ARE_EQUAL(120, core->ViewWidth());
        budget->limit = 30000;
        VERIFY_ARE_EQUAL(S_FALSE, measure(900, 570));
        VERIFY_ARE_EQUAL(S_OK, core->ResizeMeasuredGrid(panel.grid));
        VERIFY_ARE_EQUAL(retry, core->ResizeMeasuredGrid(panel.grid));
        VERIFY_ARE_EQUAL(S_OK, measure(900, 570));
        VERIFY_ARE_EQUAL(S_OK, ui([&] { return core->InitializeColdPresentation(900, 570, 1); }));
        const auto engine = core->_renderEngine.get();
        conn->Emit(L"\x1b[6;1H" + std::wstring(80, L'x') + L"     WRAP5\x1b[6;90H");
        VERIFY_ARE_EQUAL(S_FALSE, measure(720.6f, 476.4f));
        VERIFY_ARE_EQUAL(80u, panel.grid.columns);
        VERIFY_ARE_EQUAL(25u, panel.grid.rows);
        VERIFY_ARE_EQUAL(E_ILLEGAL_METHOD_CALL, core->ResizeGrid(80, 25));
        bool early{};
        conn->onResize = [&] {
            core->SendInput(L"a");
            conn->Emit(L"\x1b[6n");
            core->SendInput(L"\u4e2d\u6587");
            early = !conn->input.empty();
        };
        VERIFY_ARE_EQUAL(S_OK, core->ResizeMeasuredGrid(panel.grid));
        VERIFY_IS_FALSE(early);
        VERIFY_ARE_EQUAL(std::wstring{ L"a\x1b[7;10R\u4e2d\u6587" }, conn->input);
        VERIFY_ARE_EQUAL(3, conn->resizes);
        VERIFY_IS_TRUE((core->_retainedPixels == til::size{ 721, 476 }));
        VERIFY_ARE_EQUAL(S_OK, measure(728, 493)); // Extra pixels, still 80 x 25.
        VERIFY_IS_TRUE((core->_retainedPixels == til::size{ 728, 493 }));
        VERIFY_ARE_EQUAL(3, conn->resizes);
        VERIFY_ARE_EQUAL(E_INVALIDARG, core->ResizeMeasuredGrid(panel.grid));
        VERIFY_IS_TRUE(core->_renderEngine.get() == engine);
        VERIFY_SUCCEEDED(ui([&] {
            core->Detach();
            return S_OK;
        }));
        core->Close();
    }

    void ControlCoreTests::HeadlessScaleAndRetirement()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = TerminalConnection::DrainStatus::Pending;
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        budget->limit = 50000;
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        const auto ui = presentationDispatcher(core->_dispatcher);
        VERIFY_SUCCEEDED(ui([&] { return core->InitializeColdPresentation(1080, 760, 1); }));
        Control::PanelMeasurement panel;
        const auto measure = [&](float scale) {
            return ui([&] { return core->MeasureViewport(1080, 760, scale, panel); });
        };
        const auto engine = core->_renderEngine.get();
        for (const auto scale : { 1.25f, 1.5f, 2.f, 1.f })
        {
            const auto result = measure(scale);
            VERIFY_SUCCEEDED(result);
            VERIFY_ARE_EQUAL(static_cast<uint32_t>(1080 * scale), panel.width);
            VERIFY_ARE_EQUAL(static_cast<uint32_t>(760 * scale), panel.height);
            VERIFY_ARE_EQUAL(panel.width / panel.cellWidth, panel.grid.columns);
            VERIFY_ARE_EQUAL(panel.height / panel.cellHeight, panel.grid.rows);
            VERIFY_ARE_EQUAL(scale, core->_compositionScale);
            if (result == S_FALSE)
            {
                VERIFY_ARE_EQUAL(S_OK, core->ResizeMeasuredGrid(panel.grid));
            }
            VERIFY_ARE_EQUAL(S_OK, measure(scale));
            VERIFY_ARE_EQUAL(static_cast<int>(panel.grid.columns), conn->size.width);
            VERIFY_ARE_EQUAL(static_cast<int>(panel.grid.rows), conn->size.height);
            VERIFY_IS_TRUE(core->_renderEngine.get() == engine);
        }
        const auto smaller = [&] { return core->MeasureViewport(720, 475, 1, panel); };
        VERIFY_ARE_EQUAL(S_FALSE, ui(smaller));
        const auto stale = panel.grid;
        core->InvalidateMeasurement();
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_RETRY), core->ResizeMeasuredGrid(stale));
        VERIFY_ARE_EQUAL(S_FALSE, ui(smaller));
        const auto handoff = panel.grid;
        HRESULT detached = E_PENDING;
        conn->onResize = [&] {
            detached = ui([&] {
                core->Detach();
                return S_OK;
            });
        };
        VERIFY_ARE_EQUAL(S_OK, core->ResizeMeasuredGrid(handoff));
        VERIFY_ARE_EQUAL(S_OK, detached);
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        VERIFY_IS_TRUE((core->_retainedPixels == til::size{}));
        VERIFY_ARE_EQUAL(S_OK, ui([&] { return core->ReattachPresentation(720, 475, 1); }));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_RETRY), core->ResizeMeasuredGrid(handoff));
        VERIFY_ARE_EQUAL(S_FALSE, measure(1));
        const auto retired = panel.grid;
        VERIFY_SUCCEEDED(ui([&] {
            core->Detach();
            return core->ReattachPresentation(720, 475, 1);
        }));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_RETRY), core->ResizeMeasuredGrid(retired));
        VERIFY_ARE_EQUAL(80, core->ViewWidth());
        conn->transportEnd = TerminalConnection::DrainStatus::TransportEof;
        VERIFY_ARE_EQUAL(RO_E_CLOSED, ui(smaller));
        VERIFY_ARE_EQUAL(0, conn->closes);
        VERIFY_SUCCEEDED(ui([&] {
            core->Detach();
            return S_OK;
        }));
        core->Close();
    }

    void ControlCoreTests::HeadlessMeasuredResizeFailure()
    {
        using TerminalConnection::DrainStatus;
        for (const auto overflow : { false, true })
        {
            const auto settings = winrt::make_self<MockControlSettings>();
            settings->HistorySize(20);
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            budget->limit = 12800;
            VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
            const auto ui = presentationDispatcher(core->_dispatcher);
            VERIFY_SUCCEEDED(ui([&] { return core->InitializeColdPresentation(1080, 760, 1); }));
            Control::PanelMeasurement panel;
            VERIFY_ARE_EQUAL(S_FALSE, ui([&] { return core->MeasureViewport(720, 475, 1, panel); }));
            conn->onResize = [&] {
                core->SendInput(L"deferred");
                if (overflow)
                {
                    core->SendInput(std::wstring(65536, L'x'));
                }
                else
                {
                    conn->transportEnd = DrainStatus::TransportEof;
                    conn->Exit();
                }
            };
            VERIFY_ARE_EQUAL(RO_E_CLOSED, core->ResizeMeasuredGrid(panel.grid));
            VERIFY_IS_TRUE(conn->input.empty());
            VERIFY_ARE_EQUAL(2, conn->resizes);
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::DeliveryFailed);
            VERIFY_THROWS(core->SendInput(L"late"), wil::ResultException);
            VERIFY_SUCCEEDED(ui([&] {
                core->Detach();
                return S_OK;
            }));
            core->Close();
        }
    }

    void ControlCoreTests::HeadlessFocusHandoff()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = TerminalConnection::DrainStatus::Pending;
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->Emit(L"\x1b[?1004h");
        const auto onDispatcher = presentationDispatcher(core->_dispatcher);
        std::wstring expected;
        for (int pass = 0; pass < 3; ++pass)
        {
            VERIFY_SUCCEEDED(onDispatcher([core, pass] {
                RETURN_IF_FAILED(pass ? core->ReattachPresentation(1080, 760, 1.0f) : core->InitializeColdPresentation(1080, 760, 1.0f));
                core->GotFocus();
                auto& pending = *core->_shared.lock_shared()->focusChanged;
                pending.flush();
                if (pass != 0)
                {
                    core->LostFocus();
                    if (pass == 2)
                    {
                        pending.flush();
                    }
                }
                // Detach can precede XAML LostFocus, race its timer, or
                // follow the delivered event. All three must end unfocused.
                core->Detach();
                return S_OK;
            }));
            expected.append(L"\x1b[I\x1b[O");
            VERIFY_ARE_EQUAL(expected, conn->input);
            const auto lock = core->_terminal->LockForReading();
            VERIFY_IS_FALSE(core->_terminal->IsFocused());
        }
        VERIFY_ARE_EQUAL(1, conn->resizes);
        VERIFY_ARE_EQUAL(0, conn->closes);
        core->Close();
    }

    void ControlCoreTests::HeadlessGridRejectsInvalidSizes()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(10);
        const auto conn = winrt::make_self<RecordingConnection>(TerminalConnection::ConnectionState::NotConnected);
        const auto core = createCore(*settings, *conn);
        const auto resizes = conn->resizes;
        for (const auto size : { til::size{ 0, 40 }, til::size{ 120, -1 }, til::size{ SHRT_MAX + 1, 40 }, til::size{ 1, SHRT_MAX } })
        {
            VERIFY_IS_FALSE(core->InitializeHeadless(size));
        }
        VERIFY_IS_FALSE(core->_initializedTerminal);
        VERIFY_ARE_EQUAL(resizes, conn->resizes);
        VERIFY_ARE_EQUAL(0, conn->starts);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
    }

    void ControlCoreTests::HeadlessAlternateScreenAndScroll()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(10);
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 8, 3 }));
        conn->Emit(L"one\r\ntwo\r\ntri\r\nfor\r\nfiv");
        conn->Emit(L"\x1b[?1049h\x1b[He\u0301\u4e2d\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[1;4R" }, conn->input);
        {
            const auto lock = core->_terminal->LockForReading();
            const auto [buffer, viewport, isMainBuffer] = core->_terminal->GetBufferAndViewport();
            VERIFY_IS_FALSE(isMainBuffer);
            VERIFY_ARE_EQUAL(0, viewport.top);
            VERIFY_IS_TRUE(buffer.GetRowByOffset(0).GetText(0, 3) == L"e\u0301\u4e2d");
        }
        conn->Emit(L"\x1b[?1049l");
        core->UserScrollViewport(0);
        const auto lock = core->_terminal->LockForReading();
        // The renderer sees scrollback. The application's active grid and
        // cursor are still relative to the bottom three rows of the buffer.
        const auto [buffer, viewport, isMainBuffer] = core->_terminal->GetBufferAndViewport();
        VERIFY_IS_TRUE(isMainBuffer);
        VERIFY_ARE_EQUAL(2, viewport.top);
        VERIFY_IS_TRUE(buffer.GetRowByOffset(viewport.top).GetText(0, 3) == L"tri");
        VERIFY_IS_TRUE((buffer.GetCursor().GetPosition() - viewport.origin() == til::point{ 3, 2 }));
        VERIFY_ARE_EQUAL(0, core->_terminal->GetViewport().Top());
        VERIFY_IS_TRUE((core->_terminal->GetViewportRelativeCursorPosition() == til::point{ 3, 4 }));
    }

    void ControlCoreTests::HeadlessReplyOrder()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>(State::NotConnected);
        const auto core = createCore(*settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->Emit(L"\x1b[3;5H\x1b[6n");
        VERIFY_IS_TRUE(conn->input.empty());
        conn->Start();
        conn->Emit(L"\x1b[4;10H\x1b[6n");
        VERIFY_IS_TRUE(conn->input.empty());
        // A reply generated during the first handoff cannot jump the queue.
        conn->onWrite = [&] {
            core->_terminal->_assertUnlocked();
            conn->Emit(L"\x1b[5;2H\x1b[6n");
        };
        conn->SetState(State::Connected);
        conn->SetState(State::Connected);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;5R\x1b[4;10R\x1b[5;2R" }, conn->input);

        // Observe at entry, not after Emit returns. A slow observer must not
        // delay the reply from the same output batch.
        conn->input.clear();
        std::wstring seenByObserver;
        wil::unique_event observed;
        observed.create();
        const auto revoker = core.as<Control::ControlCore>().VtSequenceReceived(winrt::auto_revoke, [&](auto&&, auto&&) {
            seenByObserver = conn->input;
            observed.SetEvent();
        });
        conn->Emit(L"\x1b]2;example\x07\x1b[6n");
        VERIFY_IS_TRUE(observed.wait(3000));
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[5;2R" }, seenByObserver);
    }

    void ControlCoreTests::HeadlessReplyWithStalledObserver()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>(State::NotConnected);
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->Emit(L"\x1b[3;5H\x1b[6n");
        conn->Start();

        // Publish readiness on another thread only once the output callback
        // has reached a blocking observer. Neither thread pumps a dispatcher.
        wil::unique_event entered;
        wil::unique_event published;
        wil::unique_event finished;
        entered.create();
        published.create();
        finished.create();
        bool earlyWrite = false;
        std::wstring seenWhileBlocked;
        const auto revoker = core.as<Control::ControlCore>().VtSequenceReceived(winrt::auto_revoke, [&](auto&&, auto&&) {
            earlyWrite = !conn->input.empty();
            entered.SetEvent();
            if (published.wait(3000))
            {
                seenWhileBlocked = conn->input;
            }
            finished.SetEvent();
        });
        std::jthread publisher{ [&] {
            if (entered.wait(3000))
            {
                conn->SetState(State::Connected);
                published.SetEvent();
            }
        } };
        conn->Emit(L"\x1b]2;example\x07\x1b[4;10H\x1b[6n");
        publisher.join();
        VERIFY_IS_TRUE(finished.wait(3000));
        VERIFY_IS_FALSE(earlyWrite);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;5R\x1b[4;10R" }, seenWhileBlocked);
        VERIFY_ARE_EQUAL(seenWhileBlocked, conn->input);
    }

    void ControlCoreTests::HeadlessObserverIsolation()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 25 }));
        wil::shared_event entered;
        wil::shared_event resume;
        wil::shared_event finished;
        entered.create();
        resume.create(wil::EventOptions::ManualReset);
        finished.create();
        const auto revoker = core.as<Control::ControlCore>().VtSequenceReceived(winrt::auto_revoke, [entered, resume, finished](auto&&, auto&&) {
            entered.SetEvent();
            resume.wait(3000);
            finished.SetEvent();
        });
        const auto cleanup = wil::scope_exit([&]() noexcept { resume.SetEvent(); });
        conn->Emit(L"\x1b]2;observer\x07");
        VERIFY_IS_TRUE(entered.wait(2000));
        if (!core->_dispatcher.HasThreadAccess())
        {
            wil::shared_event responsive;
            responsive.create();
            VERIFY_IS_TRUE(core->_dispatcher.TryEnqueue([responsive] { responsive.SetEvent(); }));
            VERIFY_IS_TRUE(responsive.wait(2000));
        }
        // Include the executing callback in the budget. Overflow stops only
        // the observer stream, never parsing or required protocol replies.
        for (int i = 1; i < 256; ++i)
        {
            conn->Emit(L"\x1b]2;queued\x07");
        }
        VERIFY_IS_FALSE(core->HeadlessObserverGap());
        conn->Emit(L"\x1b]2;overflow\x07\x1b[4;10H\x1b[6n");
        VERIFY_IS_TRUE(core->HeadlessObserverGap());
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[4;10R" }, conn->input);
        VERIFY_IS_FALSE(finished.wait(0));
        resume.SetEvent();
        VERIFY_IS_TRUE(finished.wait(2000));
    }

    void ControlCoreTests::HeadlessObserverOrderAndReplacement()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto first = winrt::make_self<RecordingConnection>();
        const auto next = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *first);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 25 }));
        wil::shared_event entered;
        wil::shared_event resume;
        wil::shared_event done;
        entered.create();
        resume.create(wil::EventOptions::ManualReset);
        done.create();
        const auto received = std::make_shared<std::vector<hstring>>();
        const auto revoker = core.as<Control::ControlCore>().VtSequenceReceived(winrt::auto_revoke, [=](auto&&, const hstring& text) {
            received->push_back(text);
            if (received->size() == 1)
            {
                entered.SetEvent();
                resume.wait(3000);
            }
            if (std::wstring_view{ text }.ends_with(L"new"))
            {
                done.SetEvent();
            }
        });
        const auto cleanup = wil::scope_exit([&]() noexcept { resume.SetEvent(); });
        first->onWrite = [&] { first->Emit(L"\x1b]2;nested\x07"); };
        first->Emit(L"\x1b]2;outer\x07\x1b[6n");
        VERIFY_IS_TRUE(entered.wait(2000));
        core->Connection(*next);
        next->Emit(L"\x1b]2;new\x07");
        resume.SetEvent();
        VERIFY_IS_TRUE(done.wait(2000));
        VERIFY_ARE_EQUAL(2u, received->size());
        VERIFY_IS_TRUE(std::wstring_view{ received->front() }.ends_with(L"outer"));
        VERIFY_IS_TRUE(std::wstring_view{ received->back() }.ends_with(L"new"));
    }

    void ControlCoreTests::HeadlessObserverByteLimit()
    {
        using Queue = Control::implementation::HeadlessVtQueue;
        const auto queue = std::make_shared<Queue>();
        std::shared_ptr<Queue::Batch> batch;
        // Exercise the payload limit independently of the parser's OSC limits
        // and the smaller-notification count test above.
        queue->Append(batch, std::wstring(1024 * 1024 / sizeof(wchar_t), L'x'));
        VERIFY_IS_FALSE(queue->HasGap());
        queue->Append(batch, L"x");
        VERIFY_IS_TRUE(queue->HasGap());
        std::shared_ptr<Queue::Batch> later;
        queue->Append(later, L"late");
        VERIFY_IS_FALSE(static_cast<bool>(later));
    }

    void ControlCoreTests::HeadlessReplyRetirement()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>(State::NotConnected);
        const auto core = createCore(*settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->Emit(L"\x1b[3;5H\x1b[6n");
        conn->Start();
        conn->Emit(L"\x1b[4;10H\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;5R\x1b[4;10R" }, core->_pendingResponses);
        conn->Exit(true);
        VERIFY_IS_TRUE(core->_pendingResponses.empty());
        conn->SetState(State::Connected);
        conn->Emit(L"\x1b[6n");
        VERIFY_IS_TRUE(conn->input.empty());
        const auto next = winrt::make_self<RecordingConnection>();
        core->Connection(*next);
        conn->SetState(State::Connected);
        next->Emit(L"\x1b[H\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[1;1R" }, next->input);
        core->Close();
        next->Emit(L"\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[1;1R" }, next->input);
    }

    void ControlCoreTests::HeadlessReplacementDuringReply()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto first = winrt::make_self<RecordingConnection>();
        const auto next = winrt::make_self<RecordingConnection>(State::NotConnected);
        const auto core = createCore(*settings, *first);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 25 }));

        bool staleNotification = false;
        const auto revoker = core.as<Control::ControlCore>().VtSequenceReceived(winrt::auto_revoke, [&](auto&&, auto&&) {
            staleNotification = true;
        });
        first->onWrite = [&] {
            core->Connection(*next);
            next->Start();
            next->Emit(L"\x1b[2;4H\x1b[6n");
        };
        first->Emit(L"\x1b]2;old\x07\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[1;1R" }, first->input);
        VERIFY_IS_TRUE(next->input.empty());
        next->SetState(State::Connected);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[2;4R" }, next->input);
        VERIFY_IS_FALSE(staleNotification);
    }

    void ControlCoreTests::HeadlessReplyOverflow()
    {
        using State = TerminalConnection::ConnectionState;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>(State::NotConnected);
        const auto core = createCore(*settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 25 }));
        conn->Start();
        {
            const auto lock = core->_terminal->LockForWriting();
            core->_terminal->ReturnResponse(std::wstring(64 * 1024, L'x'));
            VERIFY_ARE_EQUAL(64u * 1024u, core->_pendingResponses.size());
        }
        conn->Emit(L"\x1b[6n");
        conn->SetState(State::Connected);
        VERIFY_IS_TRUE(core->_responseState == State::Failed);
        VERIFY_IS_TRUE(core->_pendingResponses.empty());
        VERIFY_IS_TRUE(conn->input.empty());
    }

    void ControlCoreTests::HeadlessSynchronizedOutputDeadline()
    {
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;
        static thread_local Clock::time_point now;
        now = {};
        RecordingFontEngine engine;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 25 }, []() noexcept { return now; }));
        const auto query = [&](bool expected) {
            conn->input.clear();
            conn->Emit(L"\x1b[?2026$p");
            VERIFY_ARE_EQUAL(std::wstring{ expected ? L"\x1b[?2026;1$y" : L"\x1b[?2026;2$y" }, conn->input);
        };

        conn->Emit(L"\x1b[?2026hA\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[1;2R" }, conn->input);
        now += 99ms;
        conn->Emit(L"\x1b[?2026h"); // Repeated set cannot buy another interval.
        query(true);
        now += 1ms;
        query(false);

        conn->Emit(L"\x1b[?2026h");
        now += 50ms;
        {
            const auto lock = core->_terminal->LockForWriting();
            core->_renderer->AddRenderEngine(&engine);
        }
        query(true);
        now += 50ms;
        query(false); // Adding an engine did not start a fresh timeout.
        conn->Emit(L"\x1b[?2026h");
        now += 75ms;
        conn->Emit(L"\x1b[?2026l");
        query(false);
        conn->Emit(L"\x1b[?2026h");
        now += 25ms;
        query(true); // The prior interval's deadline is irrelevant.
        now += 75ms;
        // Even without an intervening query or paint this is a new hold.
        conn->Emit(L"\x1b[?2026h");
        query(true);
        conn->Emit(L"\x1b"
                   L"c");
        query(false);
        const auto lock = core->_terminal->LockForWriting();
        core->_renderer->RemoveRenderEngine(&engine);
    }

    void ControlCoreTests::HeadlessSynchronizedOutputRetirement()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        // Freeze time so retirement cannot accidentally pass through timeout.
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 25 }, []() noexcept { return std::chrono::steady_clock::time_point{}; }));
        const auto held = [&] {
            const auto lock = core->_terminal->LockForReading();
            return core->_terminal->GetRenderSettings().GetRenderMode(Render::RenderSettings::Mode::SynchronizedOutput);
        };
        conn->Emit(L"\x1b[?2026h\x1b[?2026$p");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[?2026;1$y" }, conn->input);
        conn->Exit();
        VERIFY_IS_FALSE(held());
        conn->Emit(L"\x1b[?2026h"); // Final output after the exit notification.
        VERIFY_IS_FALSE(held());

        const auto next = winrt::make_self<RecordingConnection>();
        core->Connection(*next);
        next->Emit(L"\x1b[?2026h");
        VERIFY_IS_TRUE(held());
        core->Connection(*winrt::make_self<RecordingConnection>());
        VERIFY_IS_FALSE(held());
    }

    void ControlCoreTests::HeadlessSoftFont()
    {
        RecordingFontEngine first;
        RecordingFontEngine next;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 25 }));
        // DECDLD: download '#' in the unregistered set, then select it in G0.
        // The first sixel column is centered in a 15x12 text cell.
        conn->Emit(L"\x1bP1;3;2;8{ @~\x1b\\\x1b( @#\x1b(B");
        {
            const auto lock = core->_terminal->LockForWriting();
            const auto [buffer, viewport, isMainBuffer] = core->_terminal->GetBufferAndViewport();
            VERIFY_IS_TRUE(buffer.GetRowByOffset(viewport.top).GetText(0, 1) == L"\uef23");
            core->_renderer->AddRenderEngine(&first);
            VERIFY_ARE_EQUAL(1, first.updates);
            VERIFY_IS_TRUE((first.cell == til::size{ 15, 12 }));
            VERIFY_ARE_EQUAL(1u, first.centering);
            VERIFY_ARE_EQUAL(96u * 12, first.pattern.size());
            VERIFY_ARE_EQUAL(0x1000, first.pattern.at(3 * 12));
            core->_renderer->RemoveRenderEngine(&first);
        }

        // A partial replacement must not modify the retained definition.
        conn->Emit(L"\x1bP1;3;2;8{ @?~/");
        {
            const auto lock = core->_terminal->LockForWriting();
            next.updateResult = E_FAIL;
            VERIFY_THROWS_SPECIFIC(
                core->_renderer->AddRenderEngine(&next),
                wil::ResultException,
                [](const wil::ResultException& e) { return e.GetErrorCode() == E_FAIL; });
            next.updateResult = S_OK;
            core->_renderer->AddRenderEngine(&next);
            VERIFY_IS_TRUE(first.pattern == next.pattern);
        }
        conn->Emit(L"\x1b\\");
        VERIFY_ARE_EQUAL(2, next.updates);
        VERIFY_ARE_EQUAL(0x0800, next.pattern.at(3 * 12));
        VERIFY_ARE_EQUAL(1, first.updates);
        // RIS also clears the definition for detached engines.
        conn->Emit(L"\x1b"
                   L"c");
        VERIFY_IS_TRUE(next.pattern.empty());
        const auto lock = core->_terminal->LockForWriting();
        core->_renderer->RemoveRenderEngine(&next);
        core->_renderer->AddRenderEngine(&first);
        VERIFY_ARE_EQUAL(2, first.updates);
        VERIFY_IS_TRUE(first.pattern.empty());
        VERIFY_IS_TRUE(first.cell == til::size{});
        core->_renderer->RemoveRenderEngine(&first);
    }

    void ControlCoreTests::ConptyOutputDrain()
    {
        // Force a multibyte split between real pipe reads. Closing before the
        // next ReadFile fails it synchronously; closing in the last publication
        // breaks the already pending read. Both must deliver the same prefix.
        for (const bool closeEarly : { false, true })
        {
            auto pipe = Utils::CreateOverlappedPipe(PIPE_ACCESS_DUPLEX, 4096);
            wil::unique_event completed;
            completed.create(wil::EventOptions::ManualReset);
            const auto write = [&](const std::string_view bytes) noexcept {
                OVERLAPPED overlapped{ .hEvent = completed.get() };
                DWORD written{};
                const auto ok = WriteFile(pipe.client.get(), bytes.data(), gsl::narrow_cast<DWORD>(bytes.size()), &written, &overlapped) ||
                                (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(pipe.client.get(), &overlapped, &written, TRUE));
                return ok && written == bytes.size();
            };
            VERIFY_IS_TRUE(write("A\xe4"));
            int reads = 0;
            bool sent = false;
            std::wstring result;
            result.reserve(32);
            const auto accept = [&](std::string_view) noexcept {
                if (++reads == 1)
                {
                    sent = write("\xb8\xad!");
                    if (!sent || closeEarly)
                    {
                        pipe.client.reset();
                    }
                }
                return sent;
            };
            const auto publish = [&](std::wstring_view text) {
                result.append(text);
                if (!closeEarly && reads == 2)
                {
                    pipe.client.reset();
                }
                return true;
            };
            wil::unique_event readEvent;
            readEvent.create(wil::EventOptions::ManualReset);
            const auto end = TerminalConnection::implementation::ReadConptyOutput(pipe.server.get(), readEvent.get(), accept, publish);
            VERIFY_IS_TRUE(end == TerminalConnection::DrainStatus::TransportEof);
            VERIFY_IS_TRUE(sent);
            VERIFY_ARE_EQUAL(2, reads);
            VERIFY_ARE_EQUAL(std::wstring{ L"A\u4e2d!" }, result);
        }
    }

    void ControlCoreTests::ConptyOutputEndReasons()
    {
        using namespace TerminalConnection;
        wil::unique_event readEvent;
        readEvent.create(wil::EventOptions::ManualReset);
        const auto accept = [](std::string_view) noexcept { return true; };
        const auto publish = [](std::wstring_view) noexcept { return true; };
        for (const auto expected : { DrainStatus::TruncatedUtf8, DrainStatus::Cancelled, DrainStatus::DeliveryFailed })
        {
            auto pipe = Utils::CreateOverlappedPipe(PIPE_ACCESS_DUPLEX, 4096);
            OVERLAPPED write{};
            DWORD written{};
            VERIFY_WIN32_BOOL_SUCCEEDED(WriteFile(pipe.client.get(), "A\xe4", 2, &written, &write));
            VERIFY_ARE_EQUAL(2u, written);
            if (expected == DrainStatus::TruncatedUtf8)
            {
                pipe.client.reset();
            }
            bool sawPrefix = false;
            const auto onText = [&](const std::wstring_view text) noexcept {
                sawPrefix = text == L"A";
                if (expected == DrainStatus::Cancelled)
                {
                    CancelIoEx(pipe.server.get(), nullptr);
                }
                return expected != DrainStatus::DeliveryFailed;
            };
            const auto end = implementation::ReadConptyOutput(pipe.server.get(), readEvent.get(), accept, onText);
            VERIFY_IS_TRUE(sawPrefix);
            VERIFY_IS_TRUE(end == expected);
        }
        // An invalid read direction is not a clean peer disconnect.
        auto outbound = Utils::CreateOverlappedPipe(PIPE_ACCESS_OUTBOUND, 4096);
        VERIFY_IS_TRUE(implementation::ReadConptyOutput(outbound.server.get(), readEvent.get(), accept, publish) == DrainStatus::ReadFailed);
    }

    void ControlCoreTests::ConptyBlockedWrite()
    {
        using namespace TerminalConnection;
        auto pipe = Utils::CreateOverlappedPipe(PIPE_ACCESS_DUPLEX, 4096);
        implementation::ConptyInput writer{ pipe.server.get() };
        VERIFY_SUCCEEDED(writer.Submit(std::wstring(64 * 1024, L'x')));
        // Reading just one byte proves the oversized write has started. Leave
        // the rest blocked and submit a reply from the real output loop.
        wil::unique_event event;
        event.create(wil::EventOptions::ManualReset);
        OVERLAPPED overlapped{ .hEvent = event.get() };
        DWORD count{};
        char byte{};
        VERIFY_IS_TRUE(ReadFile(pipe.client.get(), &byte, 1, &count, &overlapped) ||
                       (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(pipe.client.get(), &overlapped, &count, TRUE)));
        VERIFY_ARE_EQUAL('x', byte);
        VERIFY_WIN32_BOOL_SUCCEEDED(WriteFile(pipe.client.get(), "query", 5, &count, &overlapped));
        wil::unique_event readEvent;
        readEvent.create(wil::EventOptions::ManualReset);
        HRESULT submitted = E_FAIL;
        const auto publish = [&](std::wstring_view text) noexcept {
            if (text == L"query")
            {
                submitted = writer.Submit(L"reply");
            }
            writer.Retire();
            return true;
        };
        const auto end = implementation::ReadConptyOutput(pipe.server.get(), readEvent.get(), [](std::string_view) { return true; }, publish, writer.StopEvent());
        VERIFY_SUCCEEDED(submitted);
        VERIFY_IS_TRUE(end == DrainStatus::Cancelled);
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED), writer.Join());
        VERIFY_FAILED(writer.Submit(L"late"));
    }

    void ControlCoreTests::ConptyWriterOrderAndLimits()
    {
        using TerminalConnection::implementation::ConptyInput;
        auto pipe = Utils::CreateOverlappedPipe(PIPE_ACCESS_DUPLEX, 4096);
        ConptyInput writer{ pipe.server.get() };
        VERIFY_SUCCEEDED(writer.Submit(L"first"));
        VERIFY_SUCCEEDED(writer.Submit(L"\u4e2d"));
        VERIFY_SUCCEEDED(writer.Submit(L"last"));
        std::string actual;
        while (actual.size() < 12)
        {
            char bytes[32];
            DWORD count{};
            OVERLAPPED overlapped{};
            VERIFY_IS_TRUE(ReadFile(pipe.client.get(), bytes, sizeof(bytes), &count, &overlapped) ||
                           (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(pipe.client.get(), &overlapped, &count, TRUE)));
            VERIFY_IS_TRUE(count > 0);
            actual.append(bytes, count);
        }
        VERIFY_IS_TRUE(actual == "first\xe4\xb8\xadlast");
        VERIFY_SUCCEEDED(writer.Join());
        VERIFY_FAILED(writer.Submit(L"late"));

        ConptyInput full{ pipe.server.get() };
        VERIFY_SUCCEEDED(full.Submit(std::wstring(ConptyInput::MaxBytes, L'a')));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW), full.Submit(L"x"));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW), full.Join());

        auto stalled = Utils::CreateOverlappedPipe(PIPE_ACCESS_DUPLEX, 4096);
        ConptyInput timed{ stalled.server.get(), 0 };
        VERIFY_SUCCEEDED(timed.Submit(std::wstring(64 * 1024, L'x')));
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(timed.StopEvent(), 3000));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_TIMEOUT), timed.Join());
    }

    void ControlCoreTests::HeadlessParserDrain()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 80, 25 }));
        conn->Exit();
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Unverified);
        for (const auto prefix : { L"A\x1b[3;", L"\x1b]2;title", L"\x1bP1;3;2;8{ @~" })
        {
            const auto next = winrt::make_self<RecordingConnection>();
            core->Connection(*next);
            core->HardResetWithoutErase();
            next->transportEnd = DrainStatus::TransportEof;
            next->Emit(prefix);
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
            next->Exit();
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::TruncatedVt);
        }

        const auto pending = winrt::make_self<RecordingConnection>(TerminalConnection::ConnectionState::NotConnected);
        core->Connection(*pending);
        core->HardResetWithoutErase();
        pending->transportEnd = DrainStatus::TransportEof;
        pending->Emit(L"\x1b[6n");
        pending->Exit();
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::WriteFailed);

        const auto clean = winrt::make_self<RecordingConnection>();
        core->Connection(*clean);
        clean->transportEnd = DrainStatus::TransportEof;
        clean->Emit(L"A\x1b[3;");
        clean->Emit(L"2H");
        clean->Exit(true); // Application failure does not imply a truncated stream.
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Complete);
        core->Close();
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Complete);
    }

    void ControlCoreTests::HeadlessFinalScreen()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 5, 3 }));
        winrt::com_ptr<Control::IFinalScreen> screen;
        VERIFY_ARE_EQUAL(E_PENDING, core->GetFinalScreen(screen.put()));
        conn->Emit(L"\x1b[?1049h\x1b[H\x1b[?25le\u0301\u4e2dxyZ");
        conn->transportEnd = DrainStatus::TransportEof;
        conn->Exit();
        VERIFY_SUCCEEDED(core->GetFinalScreen(screen.put()));
        const auto sealedAt = core->FinalizedAtMs();
        VERIFY_IS_TRUE(sealedAt != 0);
        Control::FinalScreenInfo info;
        VERIFY_SUCCEEDED(screen->GetInfo(&info));
        VERIFY_IS_TRUE(info.drain == DrainStatus::Complete);
        VERIFY_IS_TRUE(info.revision != 0);
        VERIFY_IS_FALSE(info.primary);
        VERIFY_IS_FALSE(info.cursorVisible);
        VERIFY_ARE_EQUAL(5u, info.columns);
        VERIFY_ARE_EQUAL(3u, info.rows);
        VERIFY_ARE_EQUAL(1, info.cursorX);
        VERIFY_ARE_EQUAL(1, info.cursorY);
        conn->Emit(L"\x1b[2J\x1b[?1049l"); // Too late to change the sealed revision.
        conn->Exit();
        winrt::com_ptr<Control::IFinalScreen> repeated;
        VERIFY_SUCCEEDED(core->GetFinalScreen(repeated.put()));
        VERIFY_ARE_EQUAL(sealedAt, core->FinalizedAtMs());
        VERIFY_IS_TRUE(screen == repeated);
        core->Close();
        repeated = nullptr;
        VERIFY_ARE_EQUAL(RO_E_CLOSED, core->GetFinalScreen(repeated.put()));

        // A caller-owned immutable copy survives source teardown. Boundaries
        // span the entire combining sequence and mark the wide continuation.
        uint32_t offsets[6]{};
        uint32_t readable{};
        BOOL wrapped{};
        RowText text;
        VERIFY_FAILED(screen->ReadRow(3, 6, offsets, &readable, &wrapped, text.addressof()));
        VERIFY_FAILED(screen->ReadRow(0, 5, offsets, &readable, &wrapped, text.addressof()));
        VERIFY_SUCCEEDED(screen->ReadRow(0, 6, offsets, &readable, &wrapped, text.addressof()));
        VERIFY_ARE_EQUAL(5u, readable);
        VERIFY_IS_TRUE(wrapped);
        VERIFY_IS_TRUE(std::wstring_view{ WindowsGetStringRawBuffer(text.get(), nullptr) } == L"e\u0301\u4e2dxy");
        constexpr uint32_t expected[]{ 0, 2, 3, 3, 4, 5 };
        VERIFY_IS_TRUE(std::ranges::equal(expected, offsets));
        text.reset();
        VERIFY_SUCCEEDED(screen->ReadRow(2, 6, offsets, &readable, &wrapped, text.addressof()));
        VERIFY_IS_FALSE(wrapped);
        VERIFY_IS_TRUE(std::wstring_view{ WindowsGetStringRawBuffer(text.get(), nullptr) } == L"     ");
    }

    void ControlCoreTests::HeadlessResizeSignal()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        VERIFY_ARE_EQUAL(RO_E_CLOSED, core->ResizeGrid(80, 25)); // An unverified transport is not live.
        conn->transportEnd = TerminalConnection::DrainStatus::Pending;
        budget->limit = 12799; // Old primary (7200) plus the new pair (5600).
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(12000ull, budget->cells);
        VERIFY_ARE_EQUAL(1, conn->resizes);
        VERIFY_ARE_EQUAL(S_FALSE, core->ResizeGrid(120, 40));
        budget->limit = 12800;
        bool early = false;
        HRESULT nested{};
        HRESULT input{};
        conn->onResize = [&] {
            nested = core->ResizeGrid(80, 25);
            try
            {
                core->SendInput(L"stale");
            }
            catch (...)
            {
                input = wil::ResultFromCaughtException();
            }
            conn->Emit(L"\x1b[2;7H\x1b[6n");
            early = !conn->input.empty();
        };
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BUSY), nested);
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_BUSY), input);
        VERIFY_IS_FALSE(early);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[2;7R" }, conn->input);
        VERIFY_ARE_EQUAL(5600ull, budget->cells);
        VERIFY_ARE_EQUAL(12800ull, budget->peak);
        conn->onResize = [] { winrt::throw_hresult(E_ABORT); };
        VERIFY_ARE_EQUAL(E_ABORT, core->ResizeGrid(90, 25));
        VERIFY_ARE_EQUAL(6300ull, budget->cells); // Local grid changed; no fake rollback.
        VERIFY_ARE_EQUAL(80, conn->size.width);
        VERIFY_FAILED(core->ResizeGrid(80, 25));
        VERIFY_THROWS(core->SendInput(L"late"), wil::ResultException);
        conn->transportEnd = TerminalConnection::DrainStatus::TransportEof;
        conn->Exit();
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == TerminalConnection::DrainStatus::DeliveryFailed);
        winrt::com_ptr<Control::IFinalScreen> screen;
        VERIFY_FAILED(core->GetFinalScreen(screen.put()));
    }

    void ControlCoreTests::HeadlessResizeEndBarrier()
    {
        using TerminalConnection::DrainStatus;
        for (const auto before : { true, false })
        {
            const auto settings = winrt::make_self<MockControlSettings>();
            settings->HistorySize(20);
            const auto conn = winrt::make_self<RecordingConnection>();
            const auto core = createCore(*settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            budget->limit = 12800;
            VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
            if (before)
            {
                // The transport publishes its result before StateChanged.
                // A final stream must never be reflowed in this interval.
                conn->transportEnd = DrainStatus::TransportEof;
            }
            else
            {
                conn->transportEnd = DrainStatus::Pending;
                conn->onResize = [&] {
                    conn->transportEnd = DrainStatus::TransportEof;
                    conn->Exit();
                };
            }
            VERIFY_ARE_EQUAL(RO_E_CLOSED, core->ResizeGrid(80, 25));
            winrt::com_ptr<Control::IFinalScreen> screen;
            if (before)
            {
                VERIFY_ARE_EQUAL(1, conn->resizes);
                VERIFY_ARE_EQUAL(12000ull, budget->cells);
                conn->Exit();
                VERIFY_SUCCEEDED(core->GetFinalScreen(screen.put()));
                Control::FinalScreenInfo info;
                VERIFY_SUCCEEDED(screen->GetInfo(&info));
                VERIFY_ARE_EQUAL(120u, info.columns);
                VERIFY_ARE_EQUAL(40u, info.rows);
                VERIFY_IS_TRUE(info.drain == DrainStatus::Complete);
            }
            else
            {
                VERIFY_ARE_EQUAL(2, conn->resizes);
                VERIFY_ARE_EQUAL(5600ull, budget->cells);
                VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::DeliveryFailed);
                VERIFY_FAILED(core->GetFinalScreen(screen.put()));
            }
        }
    }

    void ControlCoreTests::HeadlessAlternateBudget()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->transportEnd = TerminalConnection::DrainStatus::Pending;
        conn->Emit(L"\x1b[39;110H\x1b[?1049h");
        budget->limit = 17599;
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(12000ull, budget->cells);
        budget->limit = 17600;
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(17600ull, budget->peak);
        VERIFY_ARE_EQUAL(12800ull, budget->cells);
        budget->limit = 14000;
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(120, 40)); // Back to the resident primary; cancel its replacement.
        VERIFY_ARE_EQUAL(12000ull, budget->cells);
        budget->limit = 17600;
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
        budget->peak = 0;
        budget->limit = 14800;
        conn->Emit(L"\x1b[?1049h\x1b[1;99H\x1b[6n");
        VERIFY_ARE_EQUAL(14800ull, budget->peak); // Both alternates coexist during replacement.
        VERIFY_ARE_EQUAL(12800ull, budget->cells);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[1;80R" }, conn->input);
        budget->limit = budget->cells;
        conn->Emit(L"\x1b[?1049l\x1b[?1049h"); // Same parse batch. Do not charge the deferred main twice.
        VERIFY_ARE_EQUAL(5600ull, budget->cells);
        budget->limit = budget->cells;
        conn->Emit(L"\x1b[?1049h"); // No space for an overlapping second alternate.
        VERIFY_ARE_EQUAL(5600ull, budget->cells);
        conn->transportEnd = TerminalConnection::DrainStatus::TransportEof;
        conn->Exit();
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == TerminalConnection::DrainStatus::DeliveryFailed);
    }

    void ControlCoreTests::HeadlessSequenceBudget()
    {
        using TerminalConnection::DrainStatus;
        constexpr size_t limit = 64 * 1024;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        for (const bool managed : { true, false })
        {
            for (const bool split : { true, false })
            {
                for (const std::wstring_view head : { L"\x1b]2;", L"\x1b[", L"\x1bPq" })
                {
                    const auto conn = winrt::make_self<RecordingConnection>();
                    conn->transportEnd = DrainStatus::Pending;
                    const auto core = createCore(*settings, *conn);
                    if (managed)
                    {
                        const auto budget = winrt::make_self<RecordingBudget>();
                        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
                    }
                    VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
                    const std::wstring_view tail = head == L"\x1b]2;" ? L"\x07" : (head == L"\x1b[" ? L"m" : L"\x1b\\");
                    const auto body = head == L"\x1bPq" ? L'\x7f' : L'0';
                    const auto legal = std::wstring{ head } + std::wstring(limit - head.size() - tail.size(), body) + std::wstring{ tail };
                    auto emit = [&](std::wstring_view text) {
                        const auto step = split ? 257u : text.size();
                        while (!text.empty())
                        {
                            const auto part = text.substr(0, step);
                            conn->Emit(part);
                            text.remove_prefix(part.size());
                        }
                    };
                    // A limit on an unfinished sequence must not become a
                    // lifetime or read-batch limit. Include both terminators.
                    emit(legal + legal + L"\x1b[H\x1b[6n");
                    VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
                    VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[1;1R" }, conn->input);
                    conn->input.clear();
                    auto oversized = legal;
                    oversized.insert(head.size(), 1, body);
                    emit(oversized + L"\x1b[6n");
                    if (managed)
                    {
                        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::SequenceLimitExceeded);
                        VERIFY_IS_TRUE(conn->input.empty());
                        conn->Emit(L"\x1b[6n");
                        VERIFY_IS_TRUE(conn->input.empty());
                        VERIFY_THROWS(core->SendInput(L"late"), wil::ResultException);
                        VERIFY_FAILED(core->ResizeGrid(80, 25));
                    }
                    else
                    {
                        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[1;1R" }, conn->input);
                    }
                    conn->transportEnd = DrainStatus::TransportEof;
                    conn->Exit();
                    winrt::com_ptr<Control::IFinalScreen> screen;
                    if (managed)
                    {
                        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::SequenceLimitExceeded);
                        VERIFY_FAILED(core->GetFinalScreen(screen.put()));
                    }
                    else
                    {
                        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Complete);
                        VERIFY_SUCCEEDED(core->GetFinalScreen(screen.put()));
                    }
                }
            }
        }
    }

    void ControlCoreTests::HeadlessLimitDuringResize()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = DrainStatus::Pending;
        const auto core = createCore(*settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        budget->limit = 12800;
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->onResize = [&] { conn->Emit(L"\x1b]2;" + std::wstring(65536, L'v')); };
        VERIFY_FAILED(core->ResizeGrid(80, 25));
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::SequenceLimitExceeded);
        conn->transportEnd = DrainStatus::TransportEof;
        conn->Exit();
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::SequenceLimitExceeded);
    }

    void ControlCoreTests::HeadlessHyperlinkBudget()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        std::wstring uri{ L"https://example.invalid/" };
        uri.resize(1024, L'x');
        const auto link = L"\x1b]8;;" + uri + L"\x07";
        for (const bool managed : { true, false })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = createCore(*settings, *conn);
            if (managed)
            {
                const auto budget = winrt::make_self<RecordingBudget>();
                budget->limit = 12800;
                VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            }
            VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
            for (int i = 0; i < 512; ++i)
            {
                conn->Emit(link);
            }
            if (managed)
            {
                VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
            }
            {
                const auto lock = core->_terminal->LockForWriting();
                auto& buffer = core->_terminal->GetBufferAndViewport().buffer;
                VERIFY_ARE_EQUAL(uri, buffer.GetHyperlinkUriFromId(1));
                buffer.RemoveHyperlinkFromMap(1);
            }
            conn->Emit(link); // Return the reclaimed 1024 UTF-16 units to the quota.
            conn->Emit(L"\x1b]8;;\x07\x1b[6n");
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
            VERIFY_IS_FALSE(conn->input.empty());
            conn->input.clear();
            conn->Emit(link);
            conn->Emit(L"\x1b[6n");
            VERIFY_ARE_EQUAL(managed, conn->input.empty());
            conn->transportEnd = DrainStatus::TransportEof;
            conn->Exit();
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == (managed ? DrainStatus::HyperlinkLimitExceeded : DrainStatus::Complete));
            winrt::com_ptr<Control::IFinalScreen> screen;
            VERIFY_ARE_EQUAL(!managed, SUCCEEDED(core->GetFinalScreen(screen.put())));
        }
    }

    void ControlCoreTests::HeadlessSecondaryHyperlinkBudget()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        for (const auto mode : { L"\x1b[?1049h", L"\x1b[?64l\x1b[2 P" })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = createCore(*settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            budget->limit = 16800; // Includes one uncoupled DEC backing page.
            VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
            conn->Emit(L"\x1b]8;;main\x07\x1b]8;;\x07");
            conn->Emit(mode);
            // Independent storage even on a non-visible DEC page. Repeating
            // the same custom link must not exhaust the entry budget.
            std::wstring links;
            for (int i = 0; i < 4095; ++i)
            {
                links.append(L"\x1b]8;;x\x07");
            }
            links.append(L"\x1b]8;id=k;y\x07\x1b]8;id=k;y\x07");
            conn->Emit(links);
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
            conn->input.clear();
            conn->Emit(L"\x1b]8;;overflow\x07\x1b[6n");
            VERIFY_IS_TRUE(conn->input.empty());
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::HyperlinkLimitExceeded);
        }
    }

    void ControlCoreTests::HeadlessFinalScreenLimit()
    {
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(0);
        const auto conn = winrt::make_self<RecordingConnection>();
        const auto core = createCore(*settings, *conn);
        // The offset table alone exceeds the 8 MiB observation budget.
        VERIFY_IS_TRUE(core->InitializeHeadless({ 2048, 1024 }));
        conn->transportEnd = TerminalConnection::DrainStatus::TransportEof;
        conn->Exit();
        winrt::com_ptr<Control::IFinalScreen> screen;
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), core->GetFinalScreen(screen.put()));
        VERIFY_IS_FALSE(static_cast<bool>(screen));
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == TerminalConnection::DrainStatus::Complete);
    }

    void ControlCoreTests::HeadlessFinalScreenBoundaries()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(10);
        for (const auto end : { DrainStatus::TransportEof, DrainStatus::TruncatedUtf8, DrainStatus::DeadlineExpired, DrainStatus::Cancelled, DrainStatus::Unverified })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            const auto core = createCore(*settings, *conn);
            VERIFY_IS_TRUE(core->InitializeHeadless({ 8, 3 }));
            conn->Emit(L"one\r\ntwo\r\ntri\r\nfor\r\nfiv\x1b[3;");
            core->UserScrollViewport(0);
            conn->transportEnd = end;
            conn->Exit();
            winrt::com_ptr<Control::IFinalScreen> screen;
            const auto result = core->GetFinalScreen(screen.put());
            if (end != DrainStatus::TransportEof && end != DrainStatus::TruncatedUtf8)
            {
                VERIFY_FAILED(result);
                VERIFY_IS_FALSE(static_cast<bool>(screen));
                continue;
            }
            VERIFY_SUCCEEDED(result);
            Control::FinalScreenInfo info;
            VERIFY_SUCCEEDED(screen->GetInfo(&info));
            VERIFY_IS_TRUE(info.primary);
            VERIFY_IS_TRUE(info.drain == (end == DrainStatus::TransportEof ? DrainStatus::TruncatedVt : end));
            VERIFY_ARE_EQUAL(3, info.cursorX);
            VERIFY_ARE_EQUAL(2, info.cursorY);
            uint32_t offsets[9]{};
            uint32_t readable{};
            BOOL wrapped{};
            RowText text;
            VERIFY_SUCCEEDED(screen->ReadRow(0, 9, offsets, &readable, &wrapped, text.addressof()));
            VERIFY_IS_TRUE(std::wstring_view{ WindowsGetStringRawBuffer(text.get(), nullptr) } == L"tri     ");
        }
    }

    static winrt::Windows::Foundation::Collections::ValueSet nativeLaunch(const std::filesystem::path& directory, const hstring& role, const std::wstring& barrier = {})
    {
        using winrt::Windows::Foundation::PropertyValue;
        const auto client = directory / L"HeadlessConptyClient.exe";
        const hstring arguments[]{ role, L"", L"a b", L"\u4e2d\u6587", L"a\"b", LR"(C:\dir with space\)", LR"(slash\\\"quote)", L"%SystemRoot%", L"one;two", L"\t" };
        std::vector<hstring> environment{ L"GRID_PROBE=120x40", L"GRID_LITERAL=%SystemRoot%", L"GRID_EMPTY=", L"tmp" };
        if (!barrier.empty())
        {
            environment.emplace_back(L"GRID_OWNER_BARRIER=" + barrier);
        }
        const winrt::Windows::Foundation::Collections::ValueSet launch;
        launch.Insert(L"applicationOutputOnly", winrt::box_value(true));
        launch.Insert(L"nativeExecutable", winrt::box_value(hstring{ client.c_str() }));
        launch.Insert(L"nativeArguments", PropertyValue::CreateStringArray(arguments));
        launch.Insert(L"nativeEnvironment", PropertyValue::CreateStringArray(environment));
        launch.Insert(L"startingDirectory", winrt::box_value(hstring{ directory.c_str() }));
        // Only the grid initialization step should supply the final size.
        launch.Insert(L"initialRows", winrt::box_value(24u));
        launch.Insert(L"initialCols", winrt::box_value(80u));
        return launch;
    }

    void ControlCoreTests::ScreenStreamConpty()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:45")
        END_TEST_METHOD_PROPERTIES()
        namespace S = ::Microsoft::Terminal::ScreenSync;
        using namespace TerminalConnection;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        const auto barrier = Utils::GuidToPlainString(Utils::CreateGuid());
        const auto prefix = L"Local\\WT.Grid." + barrier;
        wil::unique_event ack, resume;
        ack.create(wil::EventOptions::None, (prefix + L".ack").c_str());
        resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
        const ConptyConnection connection;
        connection.Initialize(nativeLaunch(directory, L"reflow fixture", barrier));
        const auto id = connection.SessionId();
        const S::Stream stream{ std::bit_cast<std::array<uint8_t, 16>>(id), 2 };
        ScreenLab::Transport viewer{ directory, stream };
        S::Publisher source{ stream };
        S::Replica reference{ stream };
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto budget = winrt::make_self<RecordingBudget>();
        budget->limit = 12800; // 7,200 resident cells plus the new 3,600 + 2,000 pair.
        const auto token = budget.as<::IUnknown>();
        VERIFY_SUCCEEDED(connection.as<::Microsoft::Terminal::IHeadlessLifetime>()->RetainReservation(token.get()));
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, connection);
        VERIFY_SUCCEEDED(core->RetainReservation(token.get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        wil::shared_event ended;
        ended.create();
        const auto state = connection.StateChanged(winrt::auto_revoke, [ended](const auto& sender, auto&&) {
            if (sender.State() >= ConnectionState::Closed)
            {
                ended.SetEvent();
            }
        });
        auto cleanup = wil::scope_exit([&]() noexcept {
            resume.SetEvent();
            core->Close();
        });
        const auto capture = [&] {
            S::Image image;
            VERIFY_ARE_EQUAL(S_OK, S::Capture(*core->_terminal, image));
            return image;
        };
        connection.Start();
        wil::unique_handle root;
        VERIFY_SUCCEEDED(connection.as<IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
        VERIFY_IS_TRUE(ack.wait(8000)); // The application consumed its first cursor reply.
        const auto first = source.next(capture());
        VERIFY_IS_TRUE(source.current().lines.at(2).text.substr(4, 5) == L"ABxyE");
        viewer.park(first);
        resume.SetEvent();
        VERIFY_IS_TRUE(ack.wait(8000)); // Second reply while the viewer is still parked.
        auto later = capture();
        VERIFY_IS_TRUE(later.lines.at(3).text.substr(5, 5) == L"NEW42" && later.view.cursor.x == 89);
        VERIFY_IS_TRUE(viewer.release() == S::Result::Applied && reference.apply(first.bytes) == S::Result::Applied);
        VERIFY_IS_TRUE(viewer.equals(reference) && reference.current() == source.current());
        const auto patch = source.next(std::move(later));
        VERIFY_IS_TRUE(patch.base == 1 && patch.changed == 2);
        VERIFY_IS_TRUE(viewer.send(patch.bytes) == S::Result::Applied && reference.apply(patch.bytes) == S::Result::Applied);
        VERIFY_IS_TRUE(viewer.equals(reference) && reference.current() == source.current());
        if (viewer.atlas().enabled)
        {
            const auto rendered = viewer.atlas();
            VERIFY_IS_TRUE(rendered.frames == 2 && rendered.revision == patch.revision && rendered.projectedRows == 2);
            VERIFY_IS_TRUE(rendered.width == 120 * rendered.cellWidth && rendered.height == 40 * rendered.cellHeight);
        }
        VERIFY_IS_TRUE(viewer.stop());

        // No viewer exists during resize. Reuse the real B4 application
        // barrier (OS size, then CPR) rather than treating a signal as an ack.
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(12800ull, budget->peak);
        VERIFY_ARE_EQUAL(5600ull, budget->cells);
        resume.SetEvent();
        VERIFY_IS_TRUE(ack.wait(8000));
        resume.SetEvent();
        VERIFY_IS_TRUE(ack.wait(8000));
        const S::Stream next{ stream.session, 4 };
        ScreenLab::Transport replacement{ directory, next };
        S::Replica restored{ next };
        S::Publisher rebound{ next };
        VERIFY_IS_TRUE(replacement.send(first.bytes) == S::Result::OtherStream);
        const auto show = [&] {
            const auto update = rebound.next(capture());
            VERIFY_IS_TRUE(restored.apply(update.bytes) == S::Result::Applied && replacement.send(update.bytes) == S::Result::Applied);
            VERIFY_IS_TRUE(replacement.equals(restored) && restored.current() == rebound.current());
        };
        show();
        const auto& picture = restored.current();
        VERIFY_IS_TRUE(picture.view.columns == 80 && picture.view.rows == 25 && picture.view.cursor.x == 9 && picture.view.cursor.y - picture.view.top == 6);
        VERIFY_IS_TRUE(picture.lines[5].wrapped && picture.lines[6].text.substr(5, 5) == L"WRAP5");
        VERIFY_IS_TRUE(core->Connection().SessionId() == id && GetProcessId(root.get()) == SessionProcess::Read(connection).root.pid);
        VERIFY_ARE_EQUAL(DWORD{ WAIT_TIMEOUT }, WaitForSingleObject(root.get(), 0));
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        resume.SetEvent();
        VERIFY_IS_TRUE(ended.wait(10000));
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Complete && core->FinalizedAtMs());
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 5000));
        DWORD code{};
        VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
        VERIFY_ARE_EQUAL(0u, code);
        show();
        VERIFY_IS_TRUE(picture.lines[0].text.starts_with(L"\u4e2dEND-42") && picture.lines[0].glyph(1).empty());
        core->Close();
        cleanup.release();
        VERIFY_IS_TRUE(replacement.send({}, ScreenLab::Request::Repaint) == S::Result::Applied && replacement.equals(restored));
        if (replacement.atlas().enabled)
        {
            const auto rendered = replacement.atlas();
            VERIFY_IS_TRUE(rendered.frames == 3 && rendered.revision == restored.revision() && rendered.recoveries == 1);
            VERIFY_IS_TRUE(rendered.width == 80 * rendered.cellWidth && rendered.height == 25 * rendered.cellHeight);
            Log::Comment(fmt::format(L"TS5b Atlas live {}x{} -> {}x{} recovered={} present={:08X}", viewer.atlas().width, viewer.atlas().height, rendered.width, rendered.height, rendered.recoveries, static_cast<unsigned>(rendered.submission)).c_str());
        }
        VERIFY_IS_TRUE(replacement.stop());
        Log::Comment(fmt::format(L"TS5 live owner={} app={} viewers={}/{} session={} bytes={}/{} reflow=120x40->80x25 cursor=9,6 final=END-42", GetCurrentProcessId(), GetProcessId(root.get()), viewer.pid(), replacement.pid(), winrt::to_hstring(id).c_str(), first.bytes.size(), patch.bytes.size()).c_str());
    }

#ifdef _DEBUG
    void ControlCoreTests::ScreenInputConpty()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:1:00")
        END_TEST_METHOD_PROPERTIES()
        namespace S = ::Microsoft::Terminal::ScreenSync;
        namespace Input = ScreenLab::Interaction;
        using namespace TerminalConnection;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        VERIFY_IS_TRUE(std::filesystem::is_regular_file(directory / L".screen-shell-smoke"));
        const auto barrier = Utils::GuidToPlainString(Utils::CreateGuid());
        const auto prefix = L"Local\\WT.Grid." + barrier;
        wil::unique_event ack, resume;
        ack.create(wil::EventOptions::None, (prefix + L".ack").c_str());
        resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
        const ConptyConnection connection;
        connection.Initialize(nativeLaunch(directory, L"focus reflow", barrier));
        const auto session = connection.SessionId();
        const auto budget = winrt::make_self<RecordingBudget>();
        budget->limit = 12800;
        const auto reservation = winrt::make_self<ScreenLab::ShellReservation>(budget.as<::Microsoft::Terminal::IHeadlessBudget>());
        const auto token = reservation.as<::IUnknown>();
        VERIFY_SUCCEEDED(connection.as<::Microsoft::Terminal::IHeadlessLifetime>()->RetainReservation(token.get()));
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, connection);
        VERIFY_SUCCEEDED(core->RetainReservation(token.get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        auto cleanup = wil::scope_exit([&]() noexcept {
            resume.SetEvent();
            core->Close();
        });
        connection.Start();
        wil::unique_handle root;
        VERIFY_SUCCEEDED(connection.as<IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
        VERIFY_IS_TRUE(ack.wait(8000));
        ScreenLab::ShellStats stats;
        Input::Batch old;
        const auto exercise = [&](const uint64_t generation, const Input::Grid grid) {
            const S::Stream stream{ std::bit_cast<std::array<uint8_t, 16>>(session), generation };
            S::Publisher publisher{ stream };
            Input::Gate gate{ stream };
            ScreenLab::ShellDispatch input{ *core, *core->_terminal, stats, [&](bool focused) { core->_focusChanged(focused); } };
            ScreenLab::Transport viewer{ directory, stream, ScreenLab::Presentation::InputSmoke, grid, GetProcessId(root.get()) };
            VERIFY_IS_TRUE(connection.SessionId() == session && SessionProcess::Read(connection).root.pid == GetProcessId(root.get()));
            resume.SetEvent();
            Input::Frame shown;
            Input::Batch batch;
            const auto start = GetTickCount64();
            bool redraw{};
            while (!gate.closed())
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() - start >= 8000 || WaitForSingleObject(root.get(), 0) != WAIT_TIMEOUT);
                S::Image image;
                THROW_HR_IF(E_FAIL, S::Capture(*core->_terminal, image) != S_OK);
                const auto frame = publisher.next(std::move(image), redraw);
                viewer.exchangeInput(frame, gate.accepted(), batch);
                if (frame.revision)
                {
                    redraw = !viewer.ready();
                    if (redraw && !viewer.offscreen() && viewer.atlas().occluded >= 10)
                    {
                        Log::Comment(L"TS5c native input blocked: Present1=087A0001 (DXGI_STATUS_OCCLUDED)");
                        THROW_HR(E_FAIL);
                    }
                    if (!redraw)
                    {
                        const auto& v = publisher.current().view;
                        VERIFY_IS_TRUE(v.columns == grid.columns && v.rows == grid.rows && viewer.atlas().revision == frame.revision);
                        shown = { frame.revision, grid, v.top, v.alternate };
                    }
                }
                if (!gate.accepted() && batch.count)
                {
                    if (generation == 2)
                    {
                        old = batch;
                    }
                    else
                    {
                        // Even a correctly numbered first batch from the
                        // retired viewer is not input for this binding.
                        VERIFY_IS_TRUE(old.count && old.first == batch.first && !gate.accept(old, shown) && !gate.accepted());
                    }
                }
                THROW_HR_IF(E_UNEXPECTED, !gate.accept(batch, shown));
                for (uint32_t i = 0; i < batch.count; ++i)
                {
                    if (batch.events[i].kind == Input::Kind::Resize)
                    {
                        Log::Comment(fmt::format(L"TS5c unexpected initial resize {}x{} -> {}x{}", grid.columns, grid.rows, batch.events[i].x, batch.events[i].y).c_str());
                        VERIFY_FAIL(L"A retained grid should open at its existing dimensions.");
                    }
                    if (!Input::terminalAction(batch.events[i].kind))
                    {
                        input.apply(batch.events[i]);
                    }
                }
                if (!gate.closed())
                {
                    Sleep(16);
                }
            }
            VERIFY_IS_TRUE(batch.count && batch.events[batch.count - 1].kind == (generation == 2 ? Input::Kind::Replace : Input::Kind::Detach));
            VERIFY_IS_TRUE(ack.wait(5000)); // ACK and the separate CPR both reached the client.
            VERIFY_IS_TRUE(viewer.ready() && viewer.stop());
            Log::Comment(fmt::format(L"TS5c input viewer={} generation={} target={} frames={} visible={} readbacks={} occluded={}", viewer.pid(), generation, viewer.target(), viewer.atlas().frames, viewer.atlas().visible, viewer.atlas().readbacks, viewer.atlas().occluded).c_str());
            return viewer.pid(); // ShellDispatch emits the final focus-out after this process exits.
        };
        const auto first = exercise(2, { 120, 40 });
        resume.SetEvent();
        VERIFY_IS_TRUE(ack.wait(5000)); // New output only after the first focus-out.
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
        for (int i = 0; i < 2; ++i)
        {
            resume.SetEvent();
            VERIFY_IS_TRUE(ack.wait(5000)); // Actual OS size and post-reflow CPR.
        }
        const auto second = exercise(4, { 80, 25 });
        resume.SetEvent();
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 10000));
        DWORD code{};
        VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
        VERIFY_ARE_EQUAL(0u, code);
        VERIFY_IS_TRUE(first != second && stats.characters == 2 && stats.keys == 2 && stats.commits == 4 && !stats.selections && !stats.wheels);
        VERIFY_IS_TRUE(reservation->trace.starts == 1 && !core->_renderEngine);
        Log::Comment(fmt::format(L"TS5c native app={} viewers={}/{} ACK-A ACK-B focus=8 SGR=6 commits=4 grid=120x40->80x25 stale=refused exit={}", GetProcessId(root.get()), first, second, code).c_str());
    }

    void ControlCoreTests::ShowScreenPowerShell()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:16:00")
        END_TEST_METHOD_PROPERTIES()
        _screenPowerShell(false);
    }

    void ControlCoreTests::StopScreenPowerShell()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:1:30")
        END_TEST_METHOD_PROPERTIES()
        _screenPowerShell(true);
    }

    void ControlCoreTests::_screenPowerShell(const bool stopOnly)
    {
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        ScreenLab::ShellOwner owner{ directory, stopOnly };
        if (!owner.claim())
        {
            return;
        }
        const TerminalConnection::ConptyConnection connection;
        const winrt::Windows::Foundation::Collections::ValueSet recipe;
        recipe.Insert(L"applicationOutputOnly", winrt::box_value(true));
        recipe.Insert(L"coldBindPowerShell", winrt::box_value(true));
        connection.Initialize(recipe);
        const auto budget = winrt::make_self<RecordingBudget>();
        budget->limit = 512 * 1024;
        budget->cells = budget->peak = 88 * (1024 + 2 * 24);
        const auto reservation = winrt::make_self<ScreenLab::ShellReservation>(budget.as<::Microsoft::Terminal::IHeadlessBudget>());
        const auto token = reservation.as<::IUnknown>();
        VERIFY_SUCCEEDED(connection.as<::Microsoft::Terminal::IHeadlessLifetime>()->RetainReservation(token.get()));
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(1024);
        // Unlike TerminalSettings, the mock has no fallback ANSI palette.
        // PSReadLine selects indexed colors for commands, strings and variables.
        // Install the normal Campbell palette before the first parser write.
        using Color = winrt::Microsoft::Terminal::Core::Color;
        std::array<Color, 16> palette{};
        const auto campbell = Utils::CampbellColorTable();
        VERIFY_ARE_EQUAL(palette.size(), campbell.size());
        std::ranges::transform(campbell, palette.begin(), [](const auto color) { return static_cast<Color>(color); });
        settings->SetColorTable(palette);
        settings->DefaultForeground(til::color{ 0xee, 0xf3, 0xff });
        settings->DefaultBackground(til::color{ 0x0c, 0x13, 0x20 });
        settings->SelectionBackground(til::color{ 0x34, 0x56, 0x76 });
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, connection);
        VERIFY_SUCCEEDED(core->RetainReservation(token.get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 88, 24 }));
        owner.run(*core, *core->_terminal, connection, reservation->trace, [&](const bool focused) { core->_focusChanged(focused); });
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
    }
#endif

    void ControlCoreTests::ShowScreenReplica()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:2:30")
        END_TEST_METHOD_PROPERTIES()
        namespace S = ::Microsoft::Terminal::ScreenSync;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        const TerminalConnection::ConptyConnection connection;
        connection.Initialize(nativeLaunch(directory, L"screen demo"));
        const auto id = connection.SessionId();
        const auto smoke = std::filesystem::is_regular_file(directory / L".screen-replica-smoke");
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, connection);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 96, 24 }));
        auto cleanup = wil::scope_exit([&]() noexcept { core->Close(); });
        connection.Start();
        wil::unique_handle root;
        VERIFY_SUCCEEDED(connection.as<TerminalConnection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
        const auto started = GetTickCount64();
        uint64_t minimumTick{};
        DWORD previousViewer{};
        for (uint64_t generation = 2;; generation += 2)
        {
            // No viewer is alive during this barrier. Wait for the same
            // application's counter to advance, never start another client.
            const auto deadline = GetTickCount64() + 10000;
            const auto capture = [&](S::Image& image, uint64_t& tick) {
                const auto hr = S::Capture(*core->_terminal, image);
                THROW_IF_FAILED(hr);
                if (hr == S_FALSE)
                {
                    return false;
                }
                const auto& line = image.lines.at(10).text;
                const auto marker = line.find(L"tick ");
                if (marker == std::wstring::npos || line.find(L"elapsed ") == std::wstring::npos)
                {
                    return false;
                }
                tick = std::wcstoull(line.c_str() + marker + 5, nullptr, 10);
                return tick >= minimumTick;
            };
            S::Image image;
            uint64_t tick{};
            while (!capture(image, tick))
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() >= deadline);
                THROW_HR_IF(E_ABORT, WaitForSingleObject(root.get(), 16) != WAIT_TIMEOUT);
            }
            const auto firstTick = tick;
            const S::Stream stream{ std::bit_cast<std::array<uint8_t, 16>>(id), generation };
            ScreenLab::Transport viewer{ directory, stream, smoke ? ScreenLab::Presentation::Smoke : ScreenLab::Presentation::Manual };
            S::Publisher publisher{ stream };
            VERIFY_IS_TRUE(viewer.pid() != previousViewer && connection.SessionId() == id && GetProcessId(root.get()) == TerminalConnection::SessionProcess::Read(connection).root.pid);
            bool repair{};
            unsigned gaps{}, dropped{};
            for (;;)
            {
                THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() - started >= (smoke ? 20000ull : 130000ull));
                const auto packet = publisher.next(std::move(image), repair);
                if (!packet.bytes.empty())
                {
                    try
                    {
                        const auto status = viewer.send(packet.bytes, ScreenLab::Request::Present);
                        THROW_HR_IF(E_FAIL, status == S::Result::Invalid || status == S::Result::OtherStream);
                        if (smoke && viewer.atlas().enabled && viewer.atlas().occluded >= 10 && !viewer.atlas().visible)
                        {
                            Log::Comment(L"TS5b Atlas visible check blocked: Present1=087A0001 (DXGI_STATUS_OCCLUDED)");
                            THROW_HR(E_FAIL);
                        }
                        repair = status == S::Result::NeedSnapshot;
                        gaps += repair;
                        dropped += status == S::Result::Late;
                    }
                    catch (...)
                    {
                        if (WaitForSingleObject(viewer.process(), 0) != WAIT_OBJECT_0)
                        {
                            throw;
                        }
                        break;
                    }
                }
                while (WaitForSingleObject(viewer.process(), 16) == WAIT_TIMEOUT && WaitForSingleObject(root.get(), 0) == WAIT_TIMEOUT && !capture(image, tick))
                {
                    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), GetTickCount64() - started >= (smoke ? 20000ull : 130000ull));
                }
                if (WaitForSingleObject(viewer.process(), 0) != WAIT_TIMEOUT || WaitForSingleObject(root.get(), 0) != WAIT_TIMEOUT)
                {
                    break;
                }
            }
            const auto replace = viewer.replacementRequested();
            const auto atlas = viewer.atlas();
            if (atlas.enabled)
            {
                Log::Comment(fmt::format(L"TS5b Atlas HWND viewer={} pixels={}x{} frames={} visible={} occluded={} rebuilds={} present={:08X}", viewer.pid(), atlas.width, atlas.height, atlas.frames, atlas.visible, atlas.occluded, atlas.recoveries, static_cast<unsigned>(atlas.submission)).c_str());
                if (smoke)
                {
                    VERIFY_IS_TRUE(atlas.visible >= 4 && atlas.submission == S_OK && atlas.revision == publisher.revision());
                    VERIFY_ARE_EQUAL(generation == 2 ? 1u : 0u, atlas.recoveries);
                    VERIFY_IS_TRUE(!atlas.recoveries || atlas.recoverySubmission == S_OK);
                }
            }
            Log::Comment(fmt::format(L"TS5 demo owner={} app={} viewer={} session={} binding={} ticks={}->{} revisions={} skipped={} repairs={}", GetCurrentProcessId(), GetProcessId(root.get()), viewer.pid(), winrt::to_hstring(id).c_str(), generation, firstTick, tick, publisher.revision(), dropped, gaps).c_str());
            if (smoke)
            {
                VERIFY_IS_TRUE(generation == 2 ? (replace && dropped == 4 && gaps == 2) : (generation == 4 && !replace && !dropped && !gaps));
                VERIFY_IS_TRUE(tick > firstTick && viewer.revision() == publisher.revision());
            }
            if (!replace)
            {
                VERIFY_IS_TRUE(viewer.stop());
                break;
            }
            minimumTick = tick + 1;
            previousViewer = viewer.pid();
        }
        core->Close();
        cleanup.release();
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 6000));
    }

    void ControlCoreTests::NativeConptyProjectedGrid()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        // This suite also links the static control. Resolve the projected
        // factory explicitly: the ABI check must exercise the staged DLL.
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        const auto factory = winrt::get_activation_factory<Control::ControlInteractivity, Control::IControlInteractivityFactory>();
        const auto module = GetModuleHandleW(L"Microsoft.Terminal.Control.dll");
        VERIFY_IS_NOT_NULL(module);
        VERIFY_IS_TRUE(std::filesystem::equivalent(directory / L"Microsoft.Terminal.Control.dll", wil::GetModuleFileNameW<std::wstring>(module)));
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>(TerminalConnection::ConnectionState::NotConnected);
        const auto content = factory.CreateInstance(*settings, *settings, *conn);
        const auto close = wil::scope_exit([&]() noexcept { content.Close(); });
        const auto core = content.Core();
        const auto grid = core.try_as<Control::IHeadlessControl>();
        VERIFY_IS_TRUE(static_cast<bool>(grid));
        VERIFY_FAILED(grid->InitializeGrid(120, 40, 19)); // Undercharged history.
        VERIFY_FAILED(grid->InitializeGrid(UINT32_MAX, 40, 20));
        VERIFY_ARE_EQUAL(0, conn->resizes);
        VERIFY_SUCCEEDED(grid->InitializeGrid(120, 40, 20));
        VERIFY_FAILED(grid->InitializeGrid(80, 24, 20));
        VERIFY_ARE_EQUAL(1, conn->resizes);
        VERIFY_ARE_EQUAL(0, conn->starts);
        VERIFY_ARE_EQUAL(0ull, core.SwapChainHandle());
        conn->Start();
        conn->SetState(TerminalConnection::ConnectionState::Connected);
        conn->Emit(L"\x1b[2J\x1b[3;5HABCDE\x1b[3;7Hxy\x1b[6n");
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;9R" }, conn->input);
        VERIFY_IS_TRUE(std::wstring_view{ core.ReadEntireBuffer() }.find(L"ABxyE") != std::wstring_view::npos);
        conn->transportEnd = TerminalConnection::DrainStatus::TransportEof;
        conn->Exit();
        VERIFY_IS_TRUE(grid->HeadlessDrainStatus() == TerminalConnection::DrainStatus::Complete);
    }

    void ControlCoreTests::NativeConptyInvalidLaunch()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()
        using winrt::Windows::Foundation::PropertyValue;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        // Ordinary profile launches keep their existing command-line expansion
        // and cannot be mistaken for a qualified native request.
        const TerminalConnection::ConptyConnection legacy;
        legacy.Initialize(TerminalConnection::ConptyConnection::CreateSettings(L"%SystemRoot%\\example.exe", directory.c_str(), L"", false, L"", nullptr, 24, 80, {}, {}));
        VERIFY_ARE_EQUAL(hstring{ wil::ExpandEnvironmentStringsW<std::wstring>(L"%SystemRoot%\\example.exe") }, legacy.Commandline());
        TerminalConnection::LaunchEvidence legacyFacts;
        VERIFY_ARE_EQUAL(E_NOTIMPL, legacy.as<TerminalConnection::IConptyLaunch>()->GetLaunchEvidence(&legacyFacts));
        legacy.Close();

        const auto reject = [&](const hstring& key, const winrt::Windows::Foundation::IInspectable& value) {
            const auto launch = nativeLaunch(directory, L"native fixture");
            launch.Insert(key, value);
            const TerminalConnection::ConptyConnection conn;
            VERIFY_THROWS(conn.Initialize(launch), winrt::hresult_error);
            VERIFY_IS_FALSE(conn.ProcessStarted());
        };
        reject(L"nativeExecutable", PropertyValue::CreateString(L"relative.exe"));
        reject(L"nativeExecutable", PropertyValue::CreateString(L"C:\\tools\\script.cmd"));
        reject(L"nativeExecutable", PropertyValue::CreateString(L"C:\\Windows\\System32\\wsl.exe"));
        reject(L"nativeExecutable", PropertyValue::CreateString(L"C:\\Program Files\\PowerShell\\7\\pwsh.exe"));
        reject(L"coldBindPowerShell", winrt::box_value(true));
        // The normal DLL must also reject the complete, unmodified lab recipe.
        const winrt::Windows::Foundation::Collections::ValueSet shell;
        shell.Insert(L"applicationOutputOnly", winrt::box_value(true));
        shell.Insert(L"coldBindPowerShell", winrt::box_value(true));
        const TerminalConnection::ConptyConnection unsupported;
        VERIFY_THROWS(unsupported.Initialize(shell), winrt::hresult_error);
        VERIFY_IS_FALSE(unsupported.ProcessStarted());
        reject(L"startingDirectory", PropertyValue::CreateString(L"C:relative"));
        reject(L"commandline", PropertyValue::CreateString(L"ignored.exe"));
        reject(L"applicationOutputOnly", winrt::box_value(false));
        reject(L"sessionId", winrt::box_value(winrt::guid{}));
        reject(L"initialRows", winrt::box_value(0u));
        reject(L"nativeArguments", PropertyValue::CreateString(L"not an array"));
        const hstring embedded[]{ hstring{ L"a\0b", 3 } };
        reject(L"nativeArguments", PropertyValue::CreateStringArray(embedded));
        const hstring tooLong[]{ hstring{ std::wstring(32767, L'x') } };
        reject(L"nativeArguments", PropertyValue::CreateStringArray(tooLong));
        const hstring duplicate[]{ L"Probe=first", L"PROBE" };
        reject(L"nativeEnvironment", PropertyValue::CreateStringArray(duplicate));
        for (const auto* key : { L"Wt_SeSsIoN=x", L"wt_com_clsid", L"WTA_CHANNEL=x", L"=value" })
        {
            const hstring invalid[]{ key };
            reject(L"nativeEnvironment", PropertyValue::CreateStringArray(invalid));
        }

        // The unquoted input fits, but the escaped form exceeds CreateProcessW's limit.
        const auto launch = nativeLaunch(directory, L"native fixture");
        const hstring slashes[]{ hstring{ std::wstring(17000, L'\\') } };
        launch.Insert(L"nativeArguments", PropertyValue::CreateStringArray(slashes));
        const TerminalConnection::ConptyConnection connection;
        connection.Initialize(launch);
        VERIFY_THROWS_SPECIFIC(connection.Start(), winrt::hresult_error, [](const winrt::hresult_error& e) { return e.code() == E_INVALIDARG; });
        VERIFY_IS_FALSE(connection.ProcessStarted());
        connection.Close();
    }

    void ControlCoreTests::NativeConptyFastExit()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:30")
        END_TEST_METHOD_PROPERTIES()
        using namespace TerminalConnection;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        const ConptyConnection connection;
        connection.Initialize(nativeLaunch(directory, L"fast exit"));
        const auto evidence = connection.as<IConptyLaunch>();
        LaunchEvidence facts;
        VERIFY_SUCCEEDED(evidence->GetLaunchEvidence(&facts));
        VERIFY_ARE_EQUAL(E_PENDING, facts.result);
        VERIFY_IS_TRUE(facts.stage == LaunchStage::BeforeCreation);
        VERIFY_ARE_EQUAL(0u, facts.rootPid);
        const auto settings = winrt::make_self<MockControlSettings>();
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, connection);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        wil::shared_event disconnected;
        disconnected.create();
        const auto state = connection.StateChanged(winrt::auto_revoke, [disconnected](const auto& sender, auto&&) {
            if (sender.State() >= ConnectionState::Closed)
            {
                disconnected.SetEvent();
            }
        });
        connection.Start();
        VERIFY_IS_TRUE(disconnected.wait(8000));
        VERIFY_IS_TRUE(connection.State() == ConnectionState::Failed);
        VERIFY_ARE_EQUAL(0ull, connection.RootProcessHandle());
        VERIFY_SUCCEEDED(evidence->GetLaunchEvidence(&facts));
        VERIFY_ARE_EQUAL(S_OK, facts.result);
        VERIFY_IS_TRUE(facts.stage == LaunchStage::Ready);
        VERIFY_IS_TRUE(facts.sessionId == connection.SessionId());
        VERIFY_IS_TRUE(facts.rootPid != 0);
        wil::unique_handle root;
        VERIFY_SUCCEEDED(evidence->DuplicateRootProcess(root.addressof()));
        VERIFY_ARE_EQUAL(facts.rootPid, GetProcessId(root.get()));
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 5000));
        DWORD exitCode{};
        VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &exitCode));
        VERIFY_ARE_EQUAL(37u, exitCode);
        VERIFY_THROWS(connection.Start(), winrt::hresult_error);
        core->Close();
        wil::unique_handle late;
        VERIFY_FAILED(evidence->DuplicateRootProcess(late.addressof()));
        VERIFY_SUCCEEDED(evidence->GetLaunchEvidence(&facts));
        VERIFY_ARE_EQUAL(GetProcessId(root.get()), facts.rootPid);
    }

    void ControlCoreTests::NativeConptyStartupClose()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:45")
        END_TEST_METHOD_PROPERTIES()
        using namespace TerminalConnection;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        const auto settings = winrt::make_self<MockControlSettings>();
        for (int i = 0; i < 4; ++i)
        {
            const ConptyConnection connection;
            connection.Initialize(nativeLaunch(directory, L"silent close"));
            const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, connection);
            VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
            const auto evidence = connection.as<IConptyLaunch>();
            const auto drain = connection.as<IConptyDrain>();
            connection.Start();
            wil::unique_handle root;
            VERIFY_SUCCEEDED(evidence->DuplicateRootProcess(root.addressof()));
            // No client output, layout, input or readiness delay. The host
            // must finish attach before Close breaks the ConPTY signal pipe.
            VERIFY_SUCCEEDED(drain->CancelAndWait(5000));
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 6000));
            DWORD code{};
            VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &code));
            VERIFY_ARE_EQUAL(static_cast<DWORD>(STATUS_CONTROL_C_EXIT), code);
            VERIFY_IS_TRUE(drain->TransportEnd() == DrainStatus::Cancelled);
            core->Close();
        }
    }

    void ControlCoreTests::NativeConptyStalledObserver()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:30")
        END_TEST_METHOD_PROPERTIES()
        _nativeConptyRoundTrip(NativeCase::Observer);
    }

    void ControlCoreTests::NativeConptyLaunchFailure()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        // Inject a pre-launch failure through the existing startupError path.
        // The owner needs the actual HRESULT, not a localized line in the grid.
        const TerminalConnection::ConptyConnection connection;
        const winrt::Windows::Foundation::Collections::ValueSet launch;
        launch.Insert(L"applicationOutputOnly", winrt::box_value(true));
        launch.Insert(L"startupError", winrt::box_value(static_cast<int32_t>(E_ACCESSDENIED)));
        connection.Initialize(launch);
        bool sawOutput = false;
        const auto output = connection.TerminalOutput(winrt::auto_revoke, [&](auto&&) { sawOutput = true; });
        VERIFY_THROWS_SPECIFIC(connection.Start(), winrt::hresult_error, [](const winrt::hresult_error& e) { return e.code() == E_ACCESSDENIED; });
        VERIFY_IS_TRUE(connection.State() == TerminalConnection::ConnectionState::Failed);
        VERIFY_IS_TRUE(connection.as<TerminalConnection::IConptyDrain>()->TransportEnd() == TerminalConnection::DrainStatus::LaunchFailed);
        VERIFY_IS_FALSE(connection.ProcessStarted());
        TerminalConnection::LaunchEvidence facts;
        VERIFY_SUCCEEDED(connection.as<TerminalConnection::IConptyLaunch>()->GetLaunchEvidence(&facts));
        VERIFY_ARE_EQUAL(E_ACCESSDENIED, facts.result);
        VERIFY_IS_TRUE(facts.stage == TerminalConnection::LaunchStage::BeforeCreation);
        VERIFY_ARE_EQUAL(0u, facts.rootPid);
        VERIFY_IS_FALSE(sawOutput);
        connection.Close();
    }

    void ControlCoreTests::NativeConptyRoundTrip()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            // Only Run-HeadlessConpty.ps1 stages the side-by-side host and client.
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:30")
        END_TEST_METHOD_PROPERTIES()

        _nativeConptyRoundTrip(NativeCase::RoundTrip);
    }

    void ControlCoreTests::NativeConptyRootExit()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:30")
        END_TEST_METHOD_PROPERTIES()
        _nativeConptyRoundTrip(NativeCase::RootExit);
    }

    void ControlCoreTests::NativeConptyCancel()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:30")
        END_TEST_METHOD_PROPERTIES()
        _nativeConptyRoundTrip(NativeCase::Cancel);
    }

    void ControlCoreTests::NativeConptyDrainDeadline()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"Ignore", L"true")
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
            TEST_METHOD_PROPERTY(L"TestTimeout", L"0:0:45")
        END_TEST_METHOD_PROPERTIES()
        _nativeConptyRoundTrip(NativeCase::Deadline);
    }

    void ControlCoreTests::_nativeConptyRoundTrip(const NativeCase scenario)
    {
        using namespace TerminalConnection;
        const auto rootExitsFirst = scenario == NativeCase::RootExit;
        const auto directory = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(wil::GetModuleInstanceHandle()) }.parent_path();
        const auto client = directory / L"HeadlessConptyClient.exe";
        VERIFY_IS_TRUE(std::filesystem::is_regular_file(client));
        VERIFY_IS_TRUE(std::filesystem::is_regular_file(directory / L"OpenConsole.exe"));
        const ConptyConnection connection;
        const auto module = GetModuleHandleW(L"Microsoft.Terminal.TerminalConnection.dll");
        VERIFY_IS_NOT_NULL(module);
        VERIFY_IS_TRUE(std::filesystem::equivalent(directory / L"Microsoft.Terminal.TerminalConnection.dll", wil::GetModuleFileNameW<std::wstring>(module)));

        const auto launch = nativeLaunch(directory, rootExitsFirst ? L"root fixture" : L"native fixture");
        connection.Initialize(launch);
        launch.Clear(); // No mutable request or environment references after initialization.
        VERIFY_IS_TRUE(std::wstring_view{ connection.Commandline() } == client.native());
        const auto session = connection.SessionId();
        const auto prefix = L"Local\\WT.Grid." + Utils::GuidToPlainString(session);
        wil::unique_event acknowledged;
        wil::unique_event resume;
        wil::unique_event disconnected;
        bool exists{};
        acknowledged.create(wil::EventOptions::None, (prefix + L".ack").c_str(), nullptr, &exists);
        VERIFY_IS_FALSE(exists);
        resume.create(wil::EventOptions::None, (prefix + L".resume").c_str(), nullptr, &exists);
        VERIFY_IS_FALSE(exists);
        disconnected.create();

        const auto settings = winrt::make_self<MockControlSettings>();
        const auto core = winrt::make_self<Control::implementation::ControlCore>(*settings, *settings, connection);
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        std::wstring stream;
        wil::unique_event entered;
        wil::unique_event release;
        entered.create();
        release.create(wil::EventOptions::ManualReset);
        wil::shared_event observerEntered;
        wil::shared_event observerRelease;
        wil::shared_event observerDone;
        observerEntered.create();
        observerRelease.create(wil::EventOptions::ManualReset);
        observerDone.create();
        const auto observer = core.as<Control::ControlCore>().VtSequenceReceived(winrt::auto_revoke, [=](auto&&, const hstring& text) {
            if (scenario == NativeCase::Observer && std::wstring_view{ text }.ends_with(L"fixture"))
            {
                observerEntered.SetEvent();
                observerRelease.wait(12000);
                observerDone.SetEvent();
            }
        });
        bool blocked = false;
        bool released = false;
        const auto output = connection.TerminalOutput(winrt::auto_revoke, [&](const winrt::array_view<const char16_t> data) {
            stream.append(winrt_array_to_wstring_view(data));
            if (scenario == NativeCase::Deadline && !blocked && stream.find(L"END-42") != std::wstring::npos)
            {
                blocked = true;
                entered.SetEvent();
                released = release.wait(10000);
            }
        });
        const auto state = connection.StateChanged(winrt::auto_revoke, [&](const auto& sender, auto&&) {
            if (sender.State() >= ConnectionState::Closed)
            {
                disconnected.SetEvent();
            }
        });
        // Join the output thread before releasing any callback captures, even
        // if a verification throws while the client is waiting for permission.
        auto cleanup = wil::scope_exit([&]() noexcept {
            observerRelease.SetEvent();
            release.SetEvent();
            resume.SetEvent();
            core->Close();
        });
        VERIFY_IS_FALSE(connection.ProcessStarted());
        connection.Start();
        VERIFY_IS_TRUE(connection.ProcessStarted());
        const HANDLE signals[]{ acknowledged.get(), disconnected.get() };
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForMultipleObjects(ARRAYSIZE(signals), signals, FALSE, 8000));
        VERIFY_IS_TRUE(connection.State() == ConnectionState::Connected);
        VERIFY_IS_TRUE(core->Connection().SessionId() == session);
        VERIFY_IS_FALSE(static_cast<bool>(core->_renderEngine));
        VERIFY_ARE_EQUAL(0ull, core->SwapChainHandle());
        {
            const auto lock = core->_terminal->LockForReading();
            const auto [buffer, viewport, primary] = core->_terminal->GetBufferAndViewport();
            VERIFY_IS_TRUE(primary);
            VERIFY_IS_TRUE((viewport.size() == til::size{ 120, 40 }));
            VERIFY_IS_TRUE(buffer.GetRowByOffset(viewport.top + 2).GetText(4, 9) == L"ABxyE");
            VERIFY_IS_TRUE((buffer.GetCursor().GetPosition() - viewport.origin() == til::point{ 8, 2 }));
        }

        if (scenario == NativeCase::Observer)
        {
            VERIFY_IS_TRUE(observerEntered.wait(3000));
        }
        const auto evidence = connection.as<IConptyLaunch>();
        LaunchEvidence facts;
        VERIFY_SUCCEEDED(evidence->GetLaunchEvidence(&facts));
        VERIFY_ARE_EQUAL(S_OK, facts.result);
        VERIFY_IS_TRUE(facts.sessionId == session);
        VERIFY_ARE_EQUAL(120u, facts.columns);
        VERIFY_ARE_EQUAL(40u, facts.rows);
        wil::unique_handle root;
        VERIFY_SUCCEEDED(evidence->DuplicateRootProcess(root.addressof()));
        VERIFY_ARE_EQUAL(GetProcessId(root.get()), facts.rootPid);
        VERIFY_ARE_EQUAL(DWORD{ WAIT_TIMEOUT }, WaitForSingleObject(root.get(), 0));
        if (scenario == NativeCase::Cancel)
        {
            // The client is parked and the next pipe read can never complete
            // from new client output. Shutdown must interrupt the read itself.
            const auto drain = connection.as<IConptyDrain>();
            VERIFY_ARE_EQUAL(E_INVALIDARG, drain->CancelAndWait(INFINITE));
            VERIFY_SUCCEEDED(drain->CancelAndWait(5000));
            VERIFY_IS_TRUE(drain->TransportEnd() == DrainStatus::Cancelled);
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Cancelled);
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 8000));
            return;
        }
        resume.SetEvent();
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(root.get(), 10000));
        DWORD exitCode{};
        VERIFY_WIN32_BOOL_SUCCEEDED(GetExitCodeProcess(root.get(), &exitCode));
        VERIFY_ARE_EQUAL(0u, exitCode);
        if (rootExitsFirst)
        {
            // The second client cannot issue its query until after we have
            // observed root exit and verified that the original stream is live.
            VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForMultipleObjects(ARRAYSIZE(signals), signals, FALSE, 8000));
            VERIFY_IS_TRUE(connection.State() == ConnectionState::Connected);
            VERIFY_IS_TRUE(core->Connection().SessionId() == session);
            const auto snapshot = SessionProcess::Read(connection);
            VERIFY_IS_TRUE(snapshot.state == ConnectionState::Connected);
            VERIFY_ARE_EQUAL(facts.rootPid, snapshot.root.pid);
            VERIFY_IS_TRUE(snapshot.root.hasExitCode && snapshot.root.exitCode == exitCode);
            VERIFY_ARE_EQUAL(0ull, core->FinalizedAtMs());
            resume.SetEvent();
        }
        if (scenario == NativeCase::Deadline)
        {
            VERIFY_IS_TRUE(entered.wait(8000));
            const auto drain = connection.as<IConptyDrain>();
            VERIFY_IS_TRUE(drain->TransportEnd() == DrainStatus::Pending);
            // Zero budget deterministically exercises the deadline with a real
            // callback in flight. No sleep or thread scheduling assumption.
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_TIMEOUT), drain->CancelAndWait(0));
            VERIFY_IS_TRUE(drain->TransportEnd() == DrainStatus::DeadlineExpired);
            VERIFY_IS_FALSE(disconnected.wait(0));
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
            winrt::com_ptr<Control::IFinalScreen> unavailable;
            VERIFY_ARE_EQUAL(E_PENDING, core->GetFinalScreen(unavailable.put()));
            VERIFY_THROWS(connection.WriteInput(winrt_wstring_to_array_view(L"late")), winrt::hresult_error);
            release.SetEvent();
            VERIFY_SUCCEEDED(drain->CancelAndWait(5000));
            VERIFY_IS_TRUE(released);
            VERIFY_IS_TRUE(disconnected.wait(0));
            VERIFY_IS_TRUE(drain->TransportEnd() == DrainStatus::DeadlineExpired);
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::DeadlineExpired);
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NO_DATA), core->GetFinalScreen(unavailable.put()));
            VERIFY_IS_FALSE(static_cast<bool>(unavailable));
            return;
        }
        VERIFY_IS_TRUE(disconnected.wait(10000));
        VERIFY_IS_TRUE(connection.State() == ConnectionState::Closed);
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Complete);
        winrt::com_ptr<Control::IFinalScreen> screen;
        VERIFY_SUCCEEDED(core->GetFinalScreen(screen.put()));
        Control::FinalScreenInfo info;
        VERIFY_SUCCEEDED(screen->GetInfo(&info));
        VERIFY_IS_TRUE(info.sessionId == session);
        VERIFY_IS_TRUE(info.drain == DrainStatus::Complete);
        if (scenario == NativeCase::Observer)
        {
            VERIFY_IS_FALSE(observerDone.wait(0));
            observerRelease.SetEvent();
            VERIFY_IS_TRUE(observerDone.wait(3000));
        }
        core->Close();
        cleanup.release();
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Complete);
        VERIFY_IS_TRUE(stream.find(L"\x1b[3;7Hxy\x1b[6n") != std::wstring::npos);
        // Check all 256 KiB in order, not just a count that could hide a lost
        // block followed by a duplicate. Each 4 KiB block has a distinct tag.
        std::wstring expectedTail{ L"\x1b[4;10H\x1b[6n" };
        for (int i = 0; i < 64; ++i)
        {
            expectedTail.push_back(static_cast<wchar_t>(L'!' + i));
            expectedTail.append(4095, L'~');
        }
        // VtIo::Shutdown resets focus reporting and Win32 input after the
        // client's last byte. Both resets must drain, without a restart banner.
        expectedTail.append(L"\x1b[2J\x1b[H\u4e2dEND-42\x1b[?1004l\x1b[?9001l");
        VERIFY_IS_TRUE(stream.ends_with(expectedTail));
        VERIFY_ARE_EQUAL(stream.find(L"END-42"), stream.rfind(L"END-42"));
        const auto lock = core->_terminal->LockForReading();
        const auto [buffer, viewport, primary] = core->_terminal->GetBufferAndViewport();
        VERIFY_IS_TRUE(primary);
        VERIFY_IS_TRUE(buffer.GetRowByOffset(viewport.top).GetText(0, 8) == L"\u4e2dEND-42");
    }

    void ControlCoreTests::HeadlessPageBudget()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = DrainStatus::Pending;
        const auto core = createCore(*settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        budget->limit = 16800;
        conn->Emit(L"\x1b[?64l\x1b[2 PSECOND\x1b[1 P\x1b[2 P\x1b[1 P");
        VERIFY_ARE_EQUAL(16800ull, budget->cells); // One 120 x 40 page, no history.
        conn->Emit(L"\x1b[?1049h");
        budget->limit = 22399;
        VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(16800ull, budget->cells);
        budget->limit = 22400;
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(22400ull, budget->peak);
        VERIFY_ARE_EQUAL(17600ull, budget->cells);
        conn->Emit(L"\x1b[?1049l");
        VERIFY_ARE_EQUAL(10400ull, budget->cells); // Page 2 is still its old size.
        budget->peak = 0;
        budget->limit = 12400;
        conn->Emit(L"\x1b[2 P");
        VERIFY_ARE_EQUAL(12400ull, budget->peak); // Both page arenas coexist during resize.
        VERIFY_ARE_EQUAL(7600ull, budget->cells);
        conn->Emit(L"\x1b[?64h"); // Making 2 visible also needs backing for 1.
        VERIFY_ARE_EQUAL(9600ull, budget->cells);
        VERIFY_IS_TRUE(std::wstring_view{ core->ReadBufferTail(1, 80) }.starts_with(L"SECOND"));
        budget->limit = 17600;
        conn->Emit(L"\x1b[3 P\x1b[4 P\x1b[5 P\x1b[6 P\x1b[99 P");
        VERIFY_ARE_EQUAL(17600ull, budget->cells); // Six pages, including the visible page's backing.
        conn->Emit(L"\033c\x1b[6n");
        VERIFY_ARE_EQUAL(5600ull, budget->cells);
        VERIFY_IS_TRUE(conn->input.ends_with(L"\x1b[1;1R"));
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
        conn->Emit(L"\x1b[2 P\x1b[1 P");
        VERIFY_ARE_EQUAL(9600ull, budget->cells); // RIS did not leave stale reservations.
        conn->transportEnd = DrainStatus::TransportEof;
        conn->Exit();
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Complete);
        VERIFY_ARE_EQUAL(9600ull, budget->cells); // EOF is not disposal.
    }

    void ControlCoreTests::HeadlessPageRefusal()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(20);
        // PPA, DECCRA and DECRSPS reach the allocator via different dispatch paths.
        for (const auto command : { L"\x1b[2 P", L"\x1b[1;1;1;1;2;1;1;3$v", L"\x1bP1$t1;1;2;\x1b\\" })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = createCore(*settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            budget->limit = 21599; // One cell short of two backing pages.
            VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
            conn->Emit(std::wstring{ L"BEFORE" } + command + L"\033cAFTER\x1b[6n");
            VERIFY_IS_TRUE(conn->input.empty());
            VERIFY_ARE_EQUAL(16800ull, budget->cells);
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::PageStorageFailed);
            VERIFY_IS_TRUE(std::wstring_view{ core->ReadBufferTail(1, 120) }.starts_with(L"BEFORE"));
            VERIFY_THROWS(core->SendInput(L"late"), wil::ResultException);
            VERIFY_FAILED(core->ResizeGrid(80, 25));
            conn->transportEnd = DrainStatus::TransportEof;
            conn->Exit();
            winrt::com_ptr<Control::IFinalScreen> screen;
            VERIFY_FAILED(core->GetFinalScreen(screen.put()));
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::PageStorageFailed);
        }

        // A printable run on a non-visible active page can itself require a
        // resize. Keep its old arena charged if the overlapping new one won't fit.
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = DrainStatus::Pending;
        const auto core = createCore(*settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        budget->limit = 17600;
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 120, 40 }));
        conn->Emit(L"\x1b[?64l\x1b[2 P");
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(80, 25));
        VERIFY_ARE_EQUAL(10400ull, budget->cells);
        budget->limit = 12399;
        conn->Emit(L"new text\033c\x1b[6n");
        budget->limit = 17600;
        conn->Emit(L"\033c\x1b[6n"); // More capacity cannot revive a failed stream.
        VERIFY_IS_TRUE(conn->input.empty());
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::PageStorageFailed);
        VERIFY_ARE_EQUAL(10400ull, budget->cells);
    }

    void ControlCoreTests::HeadlessImageBudget()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(0);
        for (const bool managed : { false, true })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = createCore(*settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            if (managed)
            {
                VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            }
            VERIFY_IS_TRUE(core->InitializeHeadless({ 256, 128 }));
            // A six-unit command requests an opaque full-screen background:
            // 13,107,200 indexed bytes plus 26,214,400 retained pixel bytes.
            conn->Emit(L"\x1bPq~\x1b\\\x1b[6n");
            uint64_t bytes = 0;
            {
                const auto lock = core->_terminal->LockForReading();
                const auto [buffer, viewport, primary] = core->_terminal->GetBufferAndViewport();
                for (auto y = viewport.top; y < viewport.bottom; ++y)
                {
                    if (const auto image = buffer.GetRowByOffset(y).GetImageSlice())
                    {
                        VERIFY_IS_FALSE(image->Pixels().empty());
                        bytes += image->Pixels().size_bytes();
                    }
                }
            }
            Log::Comment(fmt::format(L"Sixel managed={} retained={} bytes", managed, bytes).c_str());
            if (managed)
            {
                // Only 17 complete 204,800-byte rows fit alongside the decoder.
                VERIFY_ARE_EQUAL(17ull * 204800, bytes);
                VERIFY_ARE_EQUAL(13107200ll + 17 * 204800, budget->peakImages);
                VERIFY_ARE_EQUAL(static_cast<int64_t>(bytes), budget->imageBytes);
                VERIFY_IS_TRUE(conn->input.empty());
                VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::ImageStorageFailed);
                VERIFY_THROWS(core->SendInput(L"late"), wil::ResultException);
                VERIFY_FAILED(core->ResizeGrid(80, 25));
                conn->transportEnd = DrainStatus::TransportEof;
                conn->Exit();
                VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::ImageStorageFailed);
                winrt::com_ptr<Control::IFinalScreen> screen;
                VERIFY_FAILED(core->GetFinalScreen(screen.put()));
            }
            else
            {
                VERIFY_ARE_EQUAL(26214400ull, bytes);
                VERIFY_IS_FALSE(conn->input.empty());
            }
        }
    }

    void ControlCoreTests::HeadlessImageDecode()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(0);
        // 10 x 4: initial raster is 100 x 12 x 2. Growing to a full background
        // requires the old allocation AND 100 x 80 x 2. Flush adds 32,000 RGB bytes.
        for (const auto limit : { 2399, 18399, 47999, 48000 })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = createCore(*settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            budget->imageLimit = limit;
            VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            VERIFY_IS_TRUE(core->InitializeHeadless({ 10, 4 }));
            conn->Emit(L"\x1bPq");
            VERIFY_ARE_EQUAL(limit < 2400 ? 0ll : 2400ll, budget->imageBytes);
            conn->Emit(L"~");
            VERIFY_ARE_EQUAL(limit < 18400 ? 0ll : 16000ll, budget->imageBytes);
            conn->Emit(L"\x1b\\\x1b[6n");
            if (limit < 48000)
            {
                VERIFY_ARE_EQUAL(limit < 18400 ? 0ll : 24000ll, budget->imageBytes);
                VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::ImageStorageFailed);
                conn->Emit(L"\033c\x1b[6n");
                VERIFY_IS_TRUE(conn->input.empty());
            }
            else
            {
                VERIFY_ARE_EQUAL(48000ll, budget->peakImages);
                VERIFY_ARE_EQUAL(32000ll, budget->imageBytes);
                VERIFY_IS_FALSE(conn->input.empty());
                conn->Emit(L"\x1b[2J");
                VERIFY_ARE_EQUAL(0ll, budget->imageBytes);
                conn->Emit(L"\x1bPq~\x1b\\\033c");
                VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
                VERIFY_ARE_EQUAL(0ll, budget->imageBytes);
            }
        }
    }

    void ControlCoreTests::HeadlessImageCopies()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(0);
        for (const bool alternate : { false, true })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = createCore(*settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            VERIFY_IS_TRUE(core->InitializeHeadless({ 10, 4 }));
            if (alternate)
            {
                conn->Emit(L"\x1b[?1049h");
            }
            conn->Emit(L"\x1bPq~\x1b\\\x1b[4;1H");
            VERIFY_ARE_EQUAL(32000ll, budget->imageBytes);
            // A rejected owner resize can discard the candidate. No parser
            // failure and no signal to the client until it actually succeeds.
            budget->imageLimit = 63999;
            const auto before = conn->resizes;
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), core->ResizeGrid(11, 4));
            VERIFY_ARE_EQUAL(before, conn->resizes);
            VERIFY_ARE_EQUAL(32000ll, budget->imageBytes);
            VERIFY_ARE_EQUAL(80ull, budget->cells);
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
            budget->imageLimit = 64000;
            VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(11, 4));
            VERIFY_ARE_EQUAL(64000ll, budget->peakImages);
            VERIFY_ARE_EQUAL(32000ll, budget->imageBytes);
            conn->Emit(L"\x1b[6n");
            VERIFY_IS_FALSE(conn->input.empty());
            if (alternate)
            {
                conn->Emit(L"\x1b[?1049l");
                VERIFY_ARE_EQUAL(0ll, budget->imageBytes);
            }
            else
            {
                // The save copy for page 1 duplicates each image slice.
                budget->imageLimit = 63999;
                conn->input.clear();
                conn->Emit(L"\x1b[2 P\x1b[6n");
                VERIFY_IS_TRUE(conn->input.empty());
                VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::ImageStorageFailed);
                VERIFY_ARE_EQUAL(56000ll, budget->imageBytes);
            }
        }

        // A deferred main reflow runs inside a client-requested buffer switch.
        // It cannot be retried as if the original owner resize never happened.
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = DrainStatus::Pending;
        const auto core = createCore(*settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 10, 4 }));
        conn->Emit(L"\x1bPq~\x1b\\\x1b[4;1H\x1b[?1049h");
        VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(11, 4));
        budget->imageLimit = 63999;
        conn->Emit(L"\x1b[?1049l\x1b[6n");
        VERIFY_IS_TRUE(conn->input.empty());
        VERIFY_ARE_EQUAL(32000ll, budget->imageBytes);
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::ImageStorageFailed);
    }

    void ControlCoreTests::HeadlessRowText()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(0);
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = DrainStatus::Pending;
        const auto core = createCore(*settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 16, 4 }));
        conn->Emit(L"A");
        VERIFY_ARE_EQUAL(0ll, budget->rowBytes);
        conn->Emit(std::wstring(32, L'\u0301'));
        {
            const auto lock = core->_terminal->LockForReading();
            const auto& row = core->_terminal->GetBufferAndViewport().buffer.GetRowByOffset(0);
            Log::Comment(fmt::format(L"Row stride header={}, length={}, glyph={}", ROW::CalculateRowSize(), row.GetText().size(), row.GlyphAt(0).size()).c_str());
            VERIFY_ARE_EQUAL(33u, row.GlyphAt(0).size());
        }
        VERIFY_ARE_EQUAL(96ll, budget->rowBytes); // 48 UTF-16 units including blank cells.
        budget->rowLimit = 239; // 48 old + 72 proposed units, one byte short.
        conn->Emit(L"\u0301\x1b[6n");
        VERIFY_IS_TRUE(conn->input.empty());
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::RowStorageFailed);
        VERIFY_ARE_EQUAL(0ll, budget->rowBytes); // Failed offset edits reset the affected row.
        VERIFY_THROWS(core->SendInput(L"late"), wil::ResultException);
        VERIFY_FAILED(core->ResizeGrid(80, 25));
        conn->transportEnd = DrainStatus::TransportEof;
        conn->Exit();
        winrt::com_ptr<Control::IFinalScreen> screen;
        VERIFY_FAILED(core->GetFinalScreen(screen.put()));
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::RowStorageFailed);
    }

    void ControlCoreTests::HeadlessRowAttributes()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(0);
        const auto conn = winrt::make_self<RecordingConnection>();
        conn->transportEnd = DrainStatus::Pending;
        const auto core = createCore(*settings, *conn);
        const auto budget = winrt::make_self<RecordingBudget>();
        VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
        VERIFY_IS_TRUE(core->InitializeHeadless({ 16, 4 }));
        constexpr int64_t run = sizeof(RowAttributes::rle_type);
        conn->Emit(L"\x1b[31mA");
        VERIFY_ARE_EQUAL(0ll, budget->rowBytes);
        conn->Emit(L"\x1b[32mB");
        {
            const auto lock = core->_terminal->LockForReading();
            const auto& runs = core->_terminal->GetBufferAndViewport().buffer.GetRowByOffset(0).Attributes().runs();
            Log::Comment(fmt::format(L"Attribute runs={}, capacity={}, bytes per run={}", runs.size(), runs.capacity(), run).c_str());
            VERIFY_ARE_EQUAL(3u, runs.size());
        }
        VERIFY_ARE_EQUAL(3 * run, budget->rowBytes);
        budget->rowLimit = 7 * run - 1;
        conn->Emit(L"\x1b[33mC\x1b[6n");
        VERIFY_IS_TRUE(conn->input.empty());
        VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::RowStorageFailed);
        VERIFY_ARE_EQUAL(3 * run, budget->rowBytes);
        const auto lock = core->_terminal->LockForReading();
        const auto& runs = core->_terminal->GetBufferAndViewport().buffer.GetRowByOffset(0).Attributes().runs();
        VERIFY_ARE_EQUAL(3u, runs.size());
        VERIFY_ARE_EQUAL(14u, runs.back().length); // No partial split before quota denial.
    }

    void ControlCoreTests::HeadlessRowOffsets()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(0);
        for (const auto split : { false, true })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = createCore(*settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            VERIFY_IS_TRUE(core->InitializeHeadless({ 16, 4 }));
            const auto cluster = L"A" + std::wstring(32767 - 16, L'\u0301');
            if (split)
            {
                conn->Emit(cluster);
                const auto lock = core->_terminal->LockForReading();
                const auto& row = core->_terminal->GetBufferAndViewport().buffer.GetRowByOffset(0);
                VERIFY_ARE_EQUAL(32767u, row.GetText().size());
                VERIFY_IS_TRUE(row.GlyphAt(0) == cluster);
                VERIFY_ARE_EQUAL(65534ll, budget->rowBytes);
            }
            conn->Emit((split ? std::wstring{} : cluster) + L"\u0301\x1b[6n");
            VERIFY_IS_TRUE(conn->input.empty());
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::RowStorageFailed);
            VERIFY_ARE_EQUAL(0ll, budget->rowBytes);
        }
    }

    void ControlCoreTests::HeadlessRowCopies()
    {
        using TerminalConnection::DrainStatus;
        const auto settings = winrt::make_self<MockControlSettings>();
        settings->HistorySize(0);
        constexpr int64_t runs = 3 * sizeof(RowAttributes::rle_type);
        constexpr int64_t initial = 48 + runs;
        constexpr int64_t resized = 60 + runs;
        for (const auto alternate : { false, true })
        {
            const auto conn = winrt::make_self<RecordingConnection>();
            conn->transportEnd = DrainStatus::Pending;
            const auto core = createCore(*settings, *conn);
            const auto budget = winrt::make_self<RecordingBudget>();
            VERIFY_SUCCEEDED(core->RetainReservation(budget.as<::IUnknown>().get()));
            VERIFY_IS_TRUE(core->InitializeHeadless({ 16, 4 }));
            if (alternate)
            {
                conn->Emit(L"\x1b[?1049h");
            }
            conn->Emit(L"\x1b[31mA\u0301\x1b[32mB\x1b[m");
            VERIFY_ARE_EQUAL(initial, budget->rowBytes);
            budget->rowLimit = initial + resized - 1;
            const auto before = conn->resizes;
            VERIFY_ARE_EQUAL(HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA), core->ResizeGrid(20, 4));
            VERIFY_ARE_EQUAL(before, conn->resizes);
            VERIFY_ARE_EQUAL(initial, budget->rowBytes);
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
            ++budget->rowLimit;
            VERIFY_ARE_EQUAL(S_OK, core->ResizeGrid(20, 4));
            VERIFY_ARE_EQUAL(initial + resized, budget->peakRows);
            VERIFY_ARE_EQUAL(resized, budget->rowBytes);
            VERIFY_IS_TRUE(std::wstring_view{ core->ReadEntireBuffer() }.starts_with(L"A\u0301B"));
            if (alternate)
            {
                conn->Emit(L"\x1b[?1049l");
                VERIFY_ARE_EQUAL(0ll, budget->rowBytes);
            }
            else
            {
                budget->rowLimit = 2 * resized;
                conn->Emit(L"\x1b[?64l\x1b[2 P\x1b[H\x1b[31mA\u0301\x1b[32mB");
                VERIFY_ARE_EQUAL(2 * resized, budget->rowBytes);
                conn->Emit(L"\033c");
                VERIFY_IS_TRUE(budget->rowBytes <= resized); // Main may retain its heap capacity.
            }
            VERIFY_IS_TRUE(core->HeadlessDrainStatus() == DrainStatus::Pending);
        }
    }

    void ControlCoreTests::TestAdjustAcrylic()
    {
        auto [settings, conn] = _createSettingsAndConnection();

        settings->UseAcrylic(true);
        settings->Opacity(0.5f);

        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);

        // A callback to make sure that we're raising TransparencyChanged events
        auto expectedOpacity = 0.5f;
        auto opacityCallback = [&](auto&&, Control::TransparencyChangedEventArgs args) mutable {
            VERIFY_ARE_EQUAL(expectedOpacity, args.Opacity());
            VERIFY_ARE_EQUAL(expectedOpacity, core->Opacity());
            // The Settings object's opacity shouldn't be changed
            VERIFY_ARE_EQUAL(0.5f, settings->Opacity());

            if (expectedOpacity < 1.0f)
            {
                VERIFY_IS_TRUE(settings->UseAcrylic());
                VERIFY_IS_TRUE(core->_settings.UseAcrylic());
            }

            // GH#603: Adjusting opacity shouldn't change whether or not we
            // requested acrylic.

            auto expectedUseAcrylic = expectedOpacity < 1.0f;
            VERIFY_IS_TRUE(core->_settings.UseAcrylic());
            VERIFY_ARE_EQUAL(expectedUseAcrylic, core->UseAcrylic());
        };
        core->TransparencyChanged(opacityCallback);

        VERIFY_IS_FALSE(core->_initializedTerminal);
        // "Cascadia Mono" ends up with an actual size of 9x19 at 96DPI. So
        // let's just arbitrarily start with a 270x380px (30x20 chars) window
        core->Initialize(270, 380, 1.0);
        VERIFY_IS_TRUE(core->_initializedTerminal);

        Log::Comment(L"Increasing opacity till fully opaque");
        expectedOpacity += 0.1f; // = 0.6;
        core->AdjustOpacity(0.1f);
        expectedOpacity += 0.1f; // = 0.7;
        core->AdjustOpacity(0.1f);
        expectedOpacity += 0.1f; // = 0.8;
        core->AdjustOpacity(0.1f);
        expectedOpacity += 0.1f; // = 0.9;
        core->AdjustOpacity(0.1f);
        expectedOpacity += 0.1f; // = 1.0;
        // cast to float because floating point numbers are mean
        VERIFY_ARE_EQUAL(1.0f, expectedOpacity);
        core->AdjustOpacity(0.1f);

        Log::Comment(L"Increasing opacity more doesn't actually change it to be >1.0");

        expectedOpacity = 1.0f;
        core->AdjustOpacity(0.1f);

        Log::Comment(L"Decrease opacity");
        expectedOpacity -= 0.25f; // = 0.75;
        core->AdjustOpacity(-0.25f);
        expectedOpacity -= 0.25f; // = 0.5;
        core->AdjustOpacity(-0.25f);
        expectedOpacity -= 0.25f; // = 0.25;
        core->AdjustOpacity(-0.25f);
        expectedOpacity -= 0.25f; // = 0.05;
        // cast to float because floating point numbers are mean
        VERIFY_ARE_EQUAL(0.0f, expectedOpacity);
        core->AdjustOpacity(-0.25f);

        Log::Comment(L"Decreasing opacity more doesn't actually change it to be < 0");
        expectedOpacity = 0.0f;
        core->AdjustOpacity(-0.25f);
    }

    void ControlCoreTests::TestFreeAfterClose()
    {
        {
            auto [settings, conn] = _createSettingsAndConnection();

            auto core = createCore(*settings, *conn);
            VERIFY_IS_NOT_NULL(core);

            Log::Comment(L"Close the Core, like a TermControl would");
            core->Close();
        }

        VERIFY_IS_TRUE(true, L"Make sure that the test didn't crash when the core when out of scope");
    }

    void ControlCoreTests::TestFontInitializedInCtor()
    {
        // This is to catch a dumb programming mistake I made while working on
        // the core/control split. We want the font initialized in the ctor,
        // before we even get to Core::Initialize.

        auto [settings, conn] = _createSettingsAndConnection();

        // Make sure to use something dumb like "Impact" as a font name here so
        // that you don't default to Cascadia*
        settings->FontFace(L"Impact");

        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);

        VERIFY_ARE_EQUAL(L"Impact", std::wstring_view{ core->_actualFont.GetFaceName() });
    }

    void ControlCoreTests::TestClearScrollback()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print 40 rows of 'Foo', and a single row of 'Bar' "
                     L"(leaving the cursor after 'Bar')");
        for (auto i = 0; i < 40; ++i)
        {
            conn->WriteInput(winrt_wstring_to_array_view(L"Foo\r\n"));
        }
        conn->WriteInput(winrt_wstring_to_array_view(L"Bar"));

        // We printed that 40 times, but the final \r\n bumped the view down one MORE row.
        Log::Comment(L"Check the buffer viewport before the clear");
        VERIFY_ARE_EQUAL(20, core->_terminal->GetViewport().Height());
        VERIFY_ARE_EQUAL(21, core->ScrollOffset());
        VERIFY_ARE_EQUAL(20, core->ViewHeight());
        VERIFY_ARE_EQUAL(41, core->BufferHeight());

        Log::Comment(L"Clear the buffer");
        core->ClearBuffer(Control::ClearBufferType::Scrollback);

        Log::Comment(L"Check the buffer after the clear");
        VERIFY_ARE_EQUAL(20, core->_terminal->GetViewport().Height());
        VERIFY_ARE_EQUAL(0, core->ScrollOffset());
        VERIFY_ARE_EQUAL(20, core->ViewHeight());
        VERIFY_ARE_EQUAL(20, core->BufferHeight());

        // In this test, we can't actually check if we cleared the buffer
        // contents. ConPTY will handle the actual clearing of the buffer
        // contents. We can only ensure that the viewport moved when we did a
        // clear scrollback.
    }
    void ControlCoreTests::TestClearScreen()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print 40 rows of 'Foo', and a single row of 'Bar' "
                     L"(leaving the cursor after 'Bar')");
        for (auto i = 0; i < 40; ++i)
        {
            conn->WriteInput(winrt_wstring_to_array_view(L"Foo\r\n"));
        }
        conn->WriteInput(winrt_wstring_to_array_view(L"Bar"));

        // We printed that 40 times, but the final \r\n bumped the view down one MORE row.
        Log::Comment(L"Check the buffer viewport before the clear");
        VERIFY_ARE_EQUAL(20, core->_terminal->GetViewport().Height());
        VERIFY_ARE_EQUAL(21, core->ScrollOffset());
        VERIFY_ARE_EQUAL(20, core->ViewHeight());
        VERIFY_ARE_EQUAL(41, core->BufferHeight());

        Log::Comment(L"Clear the buffer");
        core->ClearBuffer(Control::ClearBufferType::Screen);

        Log::Comment(L"Check the buffer after the clear");
        VERIFY_ARE_EQUAL(20, core->_terminal->GetViewport().Height());
        VERIFY_ARE_EQUAL(21, core->ScrollOffset());
        VERIFY_ARE_EQUAL(20, core->ViewHeight());
        VERIFY_ARE_EQUAL(41, core->BufferHeight());

        // In this test, we can't actually check if we cleared the buffer
        // contents. ConPTY will handle the actual clearing of the buffer
        // contents. We can only ensure that the viewport moved when we did a
        // clear scrollback.
    }
    void ControlCoreTests::TestClearAll()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print 40 rows of 'Foo', and a single row of 'Bar' "
                     L"(leaving the cursor after 'Bar')");
        for (auto i = 0; i < 40; ++i)
        {
            conn->WriteInput(winrt_wstring_to_array_view(L"Foo\r\n"));
        }
        conn->WriteInput(winrt_wstring_to_array_view(L"Bar"));

        // We printed that 40 times, but the final \r\n bumped the view down one MORE row.
        Log::Comment(L"Check the buffer viewport before the clear");
        VERIFY_ARE_EQUAL(20, core->_terminal->GetViewport().Height());
        VERIFY_ARE_EQUAL(21, core->ScrollOffset());
        VERIFY_ARE_EQUAL(20, core->ViewHeight());
        VERIFY_ARE_EQUAL(41, core->BufferHeight());

        Log::Comment(L"Clear the buffer");
        core->ClearBuffer(Control::ClearBufferType::All);

        Log::Comment(L"Check the buffer after the clear");
        VERIFY_ARE_EQUAL(20, core->_terminal->GetViewport().Height());
        VERIFY_ARE_EQUAL(0, core->ScrollOffset());
        VERIFY_ARE_EQUAL(20, core->ViewHeight());
        VERIFY_ARE_EQUAL(20, core->BufferHeight());

        // In this test, we can't actually check if we cleared the buffer
        // contents. ConPTY will handle the actual clearing of the buffer
        // contents. We can only ensure that the viewport moved when we did a
        // clear scrollback.
    }

    void ControlCoreTests::TestReadEntireBuffer()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print some text");
        conn->WriteInput(winrt_wstring_to_array_view(L"This is some text     \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"with varying amounts  \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"of whitespace         \r\n"));

        Log::Comment(L"Check the buffer contents");
        VERIFY_ARE_EQUAL(L"This is some text\r\nwith varying amounts\r\nof whitespace\r\n",
                         core->ReadEntireBuffer());
    }

    void ControlCoreTests::TestReadBufferTail()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        for (auto i = 0; i < 200; ++i)
        {
            conn->WriteInput(winrt_wstring_to_array_view(fmt::format(L"line-{:03}\r\n", i)));
        }

        VERIFY_ARE_EQUAL(L"line-199\r\n", core->ReadBufferTail(1, 100));
        VERIFY_ARE_EQUAL(
            L"line-197\r\nline-198\r\nline-199\r\n",
            core->ReadBufferTail(3, 100));
        VERIFY_ARE_EQUAL(L"-199\r\n", core->ReadBufferTail(10, 6));

        VERIFY_THROWS_SPECIFIC(
            core->ReadBufferTail(0, 100),
            wil::ResultException,
            [](const wil::ResultException& e) { return e.GetErrorCode() == E_INVALIDARG; });
        VERIFY_THROWS_SPECIFIC(
            core->ReadBufferTail(1, 0),
            wil::ResultException,
            [](const wil::ResultException& e) { return e.GetErrorCode() == E_INVALIDARG; });

        auto [unicodeSettings, unicodeConn] = _createSettingsAndConnection();
        auto unicodeCore = createCore(*unicodeSettings, *unicodeConn);
        VERIFY_IS_NOT_NULL(unicodeCore);
        _standardInit(unicodeCore);
        unicodeConn->WriteInput(winrt_wstring_to_array_view(L"A\U0001F366B\r\n"));
        VERIFY_ARE_EQUAL(L"\U0001F366B\r\n", unicodeCore->ReadBufferTail(1, 4));
    }

    static void _writePrompt(const winrt::com_ptr<MockConnection>& conn, const std::wstring_view& path, const std::optional<int32_t> exitCode = std::nullopt)
    {
        conn->WriteInput(winrt_wstring_to_array_view(exitCode ? fmt::format(L"\x1b]133;D;{}\x7", *exitCode) : L"\x1b]133;D\x7"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;A\x7"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]9;9;"));
        conn->WriteInput(winrt_wstring_to_array_view(path));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x7"));
        conn->WriteInput(winrt_wstring_to_array_view(L"PWSH "));
        conn->WriteInput(winrt_wstring_to_array_view(path));
        conn->WriteInput(winrt_wstring_to_array_view(L"> "));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;B\x7"));
    }

    void ControlCoreTests::TestReadLastPromptBoundedNoOutput()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        auto core = createCore(*settings, *conn);
        _standardInit(core);

        VERIFY_IS_TRUE(core->ReadLastPromptBounded(10, 100).empty());
        _writePrompt(conn, L"");
        conn->WriteInput(winrt_wstring_to_array_view(L"cd\x1b]133;C\x7"));
        VERIFY_IS_TRUE(core->ReadLastPromptBounded(10, 100).empty());
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;D;0\x7"));

        const auto marks = core->_terminal->GetMarkExtents();
        VERIFY_ARE_EQUAL(size_t{ 1 }, marks.size());
        VERIFY_IS_TRUE(marks.back().HasCommand());
        VERIFY_IS_FALSE(marks.back().outputEnd.has_value());
        VERIFY_IS_TRUE(marks.back().data.exitCode.has_value());
        VERIFY_ARE_EQUAL(L"cd", core->ReadLastPromptBounded(10, 100));
        VERIFY_ARE_EQUAL(L"c", core->ReadLastPromptBounded(1, 1));
        VERIFY_ARE_EQUAL(L"cd", core->ReadLastPromptBounded(1, 2));
    }

    void ControlCoreTests::TestReadLastPromptBoundedSkipsUnfinished()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        auto core = createCore(*settings, *conn);
        _standardInit(core);

        _writePrompt(conn, L"");
        conn->WriteInput(winrt_wstring_to_array_view(L"cd\x1b]133;C\x7\x1b]133;D;0\x7\r\n"));
        _writePrompt(conn, L"", 0);
        conn->WriteInput(winrt_wstring_to_array_view(L"sleep\x1b]133;C\x7 streaming"));

        const auto marks = core->_terminal->GetMarkExtents();
        VERIFY_ARE_EQUAL(size_t{ 2 }, marks.size());
        VERIFY_IS_TRUE(marks.back().HasCommand());
        VERIFY_IS_TRUE(marks.back().HasOutput());
        VERIFY_IS_FALSE(marks.back().data.exitCode.has_value());
        VERIFY_IS_TRUE(marks.front().data.exitCode.has_value());
        VERIFY_ARE_EQUAL(std::wstring{ L"cd" }, std::wstring{ core->ReadLastPromptBounded(10, 100) });

        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;D;7\x7"));
        VERIFY_ARE_EQUAL(L"sleep streaming", core->ReadLastPromptBounded(10, 100));
    }

    void ControlCoreTests::TestReadLastPromptBoundedWrapAndLimits()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        auto core = createCore(*settings, *conn);
        _standardInit(core);

        _writePrompt(conn, L"");
        const std::wstring command(25, L'C');
        conn->WriteInput(winrt_wstring_to_array_view(command));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7\r\nout\r\nend\x1b]133;D;0\x7"));

        const auto& buffer = core->_terminal->GetTextBuffer();
        VERIFY_IS_TRUE(buffer.GetRowByOffset(0).WasWrapForced());
        VERIFY_IS_FALSE(buffer.GetRowByOffset(1).WasWrapForced());
        VERIFY_IS_FALSE(buffer.GetRowByOffset(2).WasWrapForced());

        // The seven-column prompt leaves 23 command cells on row 0.
        // Non-final hard-break rows retain their unused cells in this reader.
        const auto firstLine = command + std::wstring(28, L' ');
        const auto secondLine = L"out" + std::wstring(27, L' ');
        VERIFY_ARE_EQUAL(hstring{ firstLine }, core->ReadLastPromptBounded(1, 1000));
        VERIFY_ARE_EQUAL(hstring{ firstLine + L"\n" + secondLine }, core->ReadLastPromptBounded(2, 1000));
        VERIFY_ARE_EQUAL(hstring{ firstLine + L"\n" + secondLine + L"\n" L"end" }, core->ReadLastPromptBounded(3, 1000));

        VERIFY_ARE_EQUAL(hstring{ std::wstring(23, L'C') }, core->ReadLastPromptBounded(3, 23));
        VERIFY_ARE_EQUAL(hstring{ std::wstring(24, L'C') }, core->ReadLastPromptBounded(3, 24));
        const auto firstLineLength = static_cast<int32_t>(firstLine.size());
        VERIFY_ARE_EQUAL(hstring{ firstLine }, core->ReadLastPromptBounded(2, firstLineLength));
        VERIFY_ARE_EQUAL(hstring{ firstLine + L"\n" }, core->ReadLastPromptBounded(2, firstLineLength + 1));
        VERIFY_ARE_EQUAL(hstring{ firstLine + L"\no" }, core->ReadLastPromptBounded(2, firstLineLength + 2));
        VERIFY_ARE_EQUAL(hstring{ firstLine }, core->ReadLastPromptBounded(1, firstLineLength + 1));
    }

    void ControlCoreTests::TestReadLastPromptBoundedUnicode()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        auto core = createCore(*settings, *conn);
        _standardInit(core);

        _writePrompt(conn, L"");
        conn->WriteInput(winrt_wstring_to_array_view(L"A\U0001F366B\x1b]133;C\x7\x1b]133;D;0\x7"));
        VERIFY_ARE_EQUAL(L"A", core->ReadLastPromptBounded(1, 1));
        VERIFY_ARE_EQUAL(L"A\U0001F366", core->ReadLastPromptBounded(1, 2));
        VERIFY_ARE_EQUAL(L"A\U0001F366B", core->ReadLastPromptBounded(1, 3));
        VERIFY_ARE_EQUAL(L"A\U0001F366B", core->ReadLastPromptBounded(1, 4));

        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));
        _writePrompt(conn, L"");
        const std::wstring prefix(22, L'A');
        conn->WriteInput(winrt_wstring_to_array_view(prefix + L"\U0001F366B\x1b]133;C\x7\x1b]133;D;0\x7"));

        const auto& row = core->_terminal->GetTextBuffer().GetRowByOffset(1);
        VERIFY_IS_TRUE(row.WasWrapForced());
        VERIFY_IS_TRUE(row.WasDoubleBytePadded());
        VERIFY_ARE_EQUAL(hstring{ prefix }, core->ReadLastPromptBounded(1, 22));
        VERIFY_ARE_EQUAL(hstring{ prefix + L"\U0001F366" }, core->ReadLastPromptBounded(1, 23));
        VERIFY_ARE_EQUAL(hstring{ prefix + L"\U0001F366B" }, core->ReadLastPromptBounded(1, 24));
    }

    void ControlCoreTests::TestReadLastPromptBoundedInvalidLimits()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        auto core = createCore(*settings, *conn);
        _standardInit(core);

        for (const auto limit : { 0, -1 })
        {
            VERIFY_THROWS_SPECIFIC(
                core->ReadLastPromptBounded(limit, 100),
                wil::ResultException,
                [](const wil::ResultException& e) { return e.GetErrorCode() == E_INVALIDARG; });
            VERIFY_THROWS_SPECIFIC(
                core->ReadLastPromptBounded(10, limit),
                wil::ResultException,
                [](const wil::ResultException& e) { return e.GetErrorCode() == E_INVALIDARG; });
        }
    }

    void ControlCoreTests::TestSelectCommandSimple()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print some text");

        _writePrompt(conn, L"C:\\Windows");
        conn->WriteInput(winrt_wstring_to_array_view(L"Foo-bar"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));

        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"This is some text     \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"with varying amounts  \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"of whitespace         \r\n"));

        _writePrompt(conn, L"C:\\Windows");

        Log::Comment(L"Check the buffer contents");
        const auto& buffer = core->_terminal->GetTextBuffer();
        const auto& cursor = buffer.GetCursor();

        {
            const til::point expectedCursor{ 17, 4 };
            VERIFY_ARE_EQUAL(expectedCursor, cursor.GetPosition());
        }

        VERIFY_IS_FALSE(core->HasSelection());
        core->SelectCommand(true);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 17, 0 };
            const til::point expectedEnd{ 24, 0 };
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }

        core->_terminal->ClearSelection();
        conn->WriteInput(winrt_wstring_to_array_view(L"Boo-far"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));

        VERIFY_IS_FALSE(core->HasSelection());
        {
            const til::point expectedCursor{ 24, 4 };
            VERIFY_ARE_EQUAL(expectedCursor, cursor.GetPosition());
        }
        VERIFY_IS_FALSE(core->HasSelection());
        core->SelectCommand(true);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 17, 4 };
            const til::point expectedEnd{ 24, 4 };
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
        core->SelectCommand(true);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 17, 0 };
            const til::point expectedEnd{ 24, 0 };
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
        core->SelectCommand(false);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 17, 4 };
            const til::point expectedEnd{ 24, 4 };
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
    }
    void ControlCoreTests::TestSelectOutputSimple()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print some text");

        _writePrompt(conn, L"C:\\Windows");
        conn->WriteInput(winrt_wstring_to_array_view(L"Foo-bar"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));

        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"This is some text     \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"with varying amounts  \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"of whitespace         \r\n"));

        _writePrompt(conn, L"C:\\Windows");

        Log::Comment(L"Check the buffer contents");
        const auto& buffer = core->_terminal->GetTextBuffer();
        const auto& cursor = buffer.GetCursor();

        {
            const til::point expectedCursor{ 17, 4 };
            VERIFY_ARE_EQUAL(expectedCursor, cursor.GetPosition());
        }

        VERIFY_IS_FALSE(core->HasSelection());
        core->SelectOutput(true);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 24, 0 }; // The character after the prompt
            const til::point expectedEnd{ 22, 3 }; // x = the end of the text + 1 (exclusive end)
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
    }
    void ControlCoreTests::TestCommandContext()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print some text");

        _writePrompt(conn, L"C:\\Windows");
        conn->WriteInput(winrt_wstring_to_array_view(L"Foo-bar"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));

        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"This is some text     \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"with varying amounts  \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"of whitespace         \r\n"));

        _writePrompt(conn, L"C:\\Windows");

        Log::Comment(L"Check the command context");

        const WEX::TestExecution::DisableVerifyExceptions disableExceptionsScope;
        {
            auto historyContext{ core->CommandHistory() };
            VERIFY_ARE_EQUAL(1u, historyContext.History().Size());
            VERIFY_ARE_EQUAL(L"", historyContext.CurrentCommandline());
        }

        Log::Comment(L"Write 'Bar' to the command...");
        conn->WriteInput(winrt_wstring_to_array_view(L"Bar"));
        {
            auto historyContext{ core->CommandHistory() };
            // Bar shouldn't be in the history, it should be the current command
            VERIFY_ARE_EQUAL(1u, historyContext.History().Size());
            VERIFY_ARE_EQUAL(L"Bar", historyContext.CurrentCommandline());
        }

        Log::Comment(L"then delete it");
        conn->WriteInput(winrt_wstring_to_array_view(L"\b \b"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\b \b"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\b \b"));
        {
            auto historyContext{ core->CommandHistory() };
            VERIFY_ARE_EQUAL(1u, historyContext.History().Size());
            // The current commandline is now empty
            VERIFY_ARE_EQUAL(L"", historyContext.CurrentCommandline());
        }
    }

    void ControlCoreTests::TestCommandContextWithPwshGhostText()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print some text");

        _writePrompt(conn, L"C:\\Windows");
        conn->WriteInput(winrt_wstring_to_array_view(L"Foo-bar"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));

        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"This is some text     \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"with varying amounts  \r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"of whitespace         \r\n"));

        _writePrompt(conn, L"C:\\Windows");

        Log::Comment(L"Check the command context");

        const WEX::TestExecution::DisableVerifyExceptions disableExceptionsScope;
        {
            auto historyContext{ core->CommandHistory() };
            VERIFY_ARE_EQUAL(1u, historyContext.History().Size());
            VERIFY_ARE_EQUAL(L"", historyContext.CurrentCommandline());
        }

        Log::Comment(L"Write 'BarBar' to the command...");
        conn->WriteInput(winrt_wstring_to_array_view(L"BarBar"));
        {
            auto historyContext{ core->CommandHistory() };
            // BarBar shouldn't be in the history, it should be the current command
            VERIFY_ARE_EQUAL(1u, historyContext.History().Size());
            VERIFY_ARE_EQUAL(L"BarBar", historyContext.CurrentCommandline());
        }

        Log::Comment(L"then move the cursor to the left");
        // This emulates the state the buffer is in when pwsh does its "ghost
        // text" thing. We don't want to include all that ghost text in the
        // current commandline.
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b[D"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b[D"));
        {
            auto historyContext{ core->CommandHistory() };
            VERIFY_ARE_EQUAL(1u, historyContext.History().Size());
            // The current commandline is only the text to the left of the cursor
            auto curr{ historyContext.CurrentCommandline() };
            VERIFY_ARE_EQUAL(4u, curr.size());
            VERIFY_ARE_EQUAL(L"BarB", curr);
        }
    }

    void ControlCoreTests::TestSelectOutputScrolling()
    {
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print some text");

        _writePrompt(conn, L"C:\\Windows"); // row 0
        conn->WriteInput(winrt_wstring_to_array_view(L"Foo-bar")); // row 0
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));

        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"This is some text     \r\n")); // row 1
        conn->WriteInput(winrt_wstring_to_array_view(L"with varying amounts  \r\n")); // row 2
        conn->WriteInput(winrt_wstring_to_array_view(L"of whitespace         \r\n")); // row 3

        _writePrompt(conn, L"C:\\Windows"); // row 4
        conn->WriteInput(winrt_wstring_to_array_view(L"gci"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));

        // enough to scroll
        for (auto i = 0; i < 30; i++) // row 5-34
        {
            conn->WriteInput(winrt_wstring_to_array_view(L"-a--- 2/8/2024  9:47 README\r\n"));
        }

        _writePrompt(conn, L"C:\\Windows");

        Log::Comment(L"Check the buffer contents");
        const auto& buffer = core->_terminal->GetTextBuffer();
        const auto& cursor = buffer.GetCursor();

        {
            const til::point expectedCursor{ 17, 35 };
            VERIFY_ARE_EQUAL(expectedCursor, cursor.GetPosition());
        }

        VERIFY_IS_FALSE(core->HasSelection());

        // The second mark is the first one we'll see
        core->SelectOutput(true);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 20, 4 }; // The character after the prompt
            const til::point expectedEnd{ 27, 34 }; // x = the end of the text + 1 (exclusive end)
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
        core->SelectOutput(true);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 24, 0 }; // The character after the prompt
            const til::point expectedEnd{ 22, 3 }; // x = the end of the text + 1 (exclusive end)
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
    }

    void ControlCoreTests::TestSelectOutputExactWrap()
    {
        // Just like the TestSelectOutputScrolling test, but these lines will
        // exactly wrap to the right edge of the buffer, to catch an edge case
        // present in `ControlCore::_selectSpan`
        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        Log::Comment(L"Print some text");

        _writePrompt(conn, L"C:\\Windows"); // row 0
        conn->WriteInput(winrt_wstring_to_array_view(L"Foo-bar")); // row 0
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));

        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));
        conn->WriteInput(winrt_wstring_to_array_view(L"This is some text     \r\n")); // row 1
        conn->WriteInput(winrt_wstring_to_array_view(L"with varying amounts  \r\n")); // row 2
        conn->WriteInput(winrt_wstring_to_array_view(L"of whitespace         \r\n")); // row 3

        _writePrompt(conn, L"C:\\Windows"); // row 4
        conn->WriteInput(winrt_wstring_to_array_view(L"gci"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\x1b]133;C\x7"));
        conn->WriteInput(winrt_wstring_to_array_view(L"\r\n"));

        // enough to scroll
        for (auto i = 0; i < 30; i++) // row 5-35
        {
            conn->WriteInput(winrt_wstring_to_array_view(L"-a--- 2/8/2024  9:47 README.md\r\n"));
        }

        _writePrompt(conn, L"C:\\Windows");

        Log::Comment(L"Check the buffer contents");
        const auto& buffer = core->_terminal->GetTextBuffer();
        const auto& cursor = buffer.GetCursor();

        {
            const til::point expectedCursor{ 17, 35 };
            VERIFY_ARE_EQUAL(expectedCursor, cursor.GetPosition());
        }

        VERIFY_IS_FALSE(core->HasSelection());
        // The second mark is the first one we'll see
        core->SelectOutput(true);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 20, 4 }; // The character after the prompt
            const til::point expectedEnd{ 30, 34 }; // x = the end of the text + 1 (exclusive end)
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
        core->SelectOutput(true);
        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 24, 0 }; // The character after the prompt
            const til::point expectedEnd{ 22, 3 }; // x = the end of the text + 1 (exclusive end)
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
    }

    void ControlCoreTests::TestSimpleClickSelection()
    {
        // Create a simple selection with the mouse, then click somewhere else,
        // and confirm the selection got updated.

        auto [settings, conn] = _createSettingsAndConnection();
        Log::Comment(L"Create ControlCore object");
        auto core = createCore(*settings, *conn);
        VERIFY_IS_NOT_NULL(core);
        _standardInit(core);

        // Here, we're using the UpdateSelectionMarkers as a stand-in to check
        // if the selection got updated with the renderer. Standing up a whole
        // dummy renderer for this test would be not very ergonomic. Instead, we
        // are relying on ControlCore::_updateSelectionUI both
        // TriggerSelection()'ing and also rasing this event
        bool expectedSelectionUpdate = false;
        bool gotSelectionUpdate = false;
        core->UpdateSelectionMarkers([&](auto&& /*sender*/, auto&& /*args*/) {
            VERIFY_IS_TRUE(expectedSelectionUpdate);
            expectedSelectionUpdate = false;
            gotSelectionUpdate = true;
        });

        auto needToCopy = false;
        expectedSelectionUpdate = true;
        core->LeftClickOnTerminal(til::point{ 1, 1 },
                                  1,
                                  false,
                                  true,
                                  false,
                                  needToCopy);

        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 1, 1 };
            const til::point expectedEnd{ 1, 1 };
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
        VERIFY_IS_TRUE(gotSelectionUpdate);

        expectedSelectionUpdate = true;
        core->LeftClickOnTerminal(til::point{ 1, 2 },
                                  1,
                                  false,
                                  true,
                                  false,
                                  needToCopy);

        VERIFY_IS_TRUE(core->HasSelection());
        {
            const auto& start = core->_terminal->GetSelectionAnchor();
            const auto& end = core->_terminal->GetSelectionEnd();
            const til::point expectedStart{ 1, 1 };
            const til::point expectedEnd{ 2, 2 };
            VERIFY_ARE_EQUAL(expectedStart, start);
            VERIFY_ARE_EQUAL(expectedEnd, end);
        }
        VERIFY_IS_TRUE(gotSelectionUpdate);
    }
}
