// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "../TerminalControl/EventArgs.h"
#include "../TerminalControl/ControlCore.h"
#include "MockControlSettings.h"
#include "MockConnection.h"
#include "../../inc/TestUtils.h"
#include "../../renderer/base/renderer.hpp"
#include "../../renderer/inc/RenderEngineBase.hpp"
#include <thread>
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

    // Record every write, even while connecting. The connection must not hide
    // early or reordered replies by buffering, echoing or dropping them itself.
    class RecordingConnection : public winrt::implements<RecordingConnection, TerminalConnection::ITerminalConnection>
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
            size = { gsl::narrow<int>(columns), gsl::narrow<int>(rows) };
        }
        void Close()
        {
            ++closes;
            SetState(TerminalConnection::ConnectionState::Closed);
        }
        winrt::guid SessionId() const { return {}; }
        TerminalConnection::ConnectionState State() const { return _state; }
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
        std::wstring input;
        til::event<TerminalConnection::TerminalOutputHandler> TerminalOutput;
        til::typed_event<TerminalConnection::ITerminalConnection, IInspectable> StateChanged;

    private:
        TerminalConnection::ConnectionState _state;
    };

    namespace
    {
        using namespace ::Microsoft::Console::Render;

        // Record the engine handoff, not the parser's working font buffer.
        class RecordingFontEngine final : public RenderEngineBase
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
        TEST_METHOD(HeadlessGridRejectsInvalidSizes);
        TEST_METHOD(HeadlessAlternateScreenAndScroll);
        TEST_METHOD(HeadlessReplyOrder);
        TEST_METHOD(HeadlessReplyWithStalledObserver);
        TEST_METHOD(HeadlessReplyRetirement);
        TEST_METHOD(HeadlessReplacementDuringReply);
        TEST_METHOD(HeadlessReplyOverflow);
        TEST_METHOD(HeadlessSynchronizedOutputDeadline);
        TEST_METHOD(HeadlessSynchronizedOutputRetirement);
        TEST_METHOD(HeadlessSoftFont);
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
        const auto revoker = core.as<Control::ControlCore>().VtSequenceReceived(winrt::auto_revoke, [&](auto&&, auto&&) {
            seenByObserver = conn->input;
        });
        conn->Emit(L"\x1b]2;example\x07\x1b[6n");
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
        entered.create();
        published.create();
        bool earlyWrite = false;
        std::wstring seenWhileBlocked;
        const auto revoker = core.as<Control::ControlCore>().VtSequenceReceived(winrt::auto_revoke, [&](auto&&, auto&&) {
            earlyWrite = !conn->input.empty();
            entered.SetEvent();
            if (published.wait(3000))
            {
                seenWhileBlocked = conn->input;
            }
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
        VERIFY_IS_FALSE(earlyWrite);
        VERIFY_ARE_EQUAL(std::wstring{ L"\x1b[3;5R\x1b[4;10R" }, seenWhileBlocked);
        VERIFY_ARE_EQUAL(seenWhileBlocked, conn->input);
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
