// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#if !defined(_DEBUG) || !defined(UNIT_TESTING)
#error The interactive screen owner is an isolated Debug test only.
#endif

#include "Transport.h"
#include "../../ut_app/HeadlessContent/ColdBindTrace.h"

namespace ControlUnitTests::ScreenLab
{
    namespace Connection = winrt::Microsoft::Terminal::TerminalConnection;
    using CoreControl = winrt::Microsoft::Terminal::Control::implementation::ControlCore;
    using TerminalGrid = Microsoft::Terminal::Core::Terminal;

    // Both the real connection and the headless control retain this token.
    // Keep the ordinary budget implementation and the connection's counters.
    struct ShellReservation : winrt::implements<ShellReservation, Microsoft::Terminal::IHeadlessBudget, IColdBindObservation>
    {
        explicit ShellReservation(winrt::com_ptr<Microsoft::Terminal::IHeadlessBudget> budget) :
            ledger{ std::move(budget) } {}
        HRESULT STDMETHODCALLTYPE SetCellCharge(uint64_t cells) noexcept override { return ledger->SetCellCharge(cells); }
        HRESULT STDMETHODCALLTYPE AdjustImageBytes(int64_t delta) noexcept override { return ledger->AdjustImageBytes(delta); }
        HRESULT STDMETHODCALLTYPE AdjustRowBytes(int64_t delta) noexcept override { return ledger->AdjustRowBytes(delta); }
        ColdBindTrace* STDMETHODCALLTYPE Observation() noexcept override { return &trace; }
        winrt::com_ptr<Microsoft::Terminal::IHeadlessBudget> ledger;
        ColdBindTrace trace;
    };

    struct ShellStats
    {
        unsigned characters{}, commits{}, keys{}, resizes{}, selections{}, wheels{};
    };

    // One dispatcher for one viewer lifetime. The core, not the viewer,
    // translates navigation keys and application mouse protocols. Shell
    // editing state belongs to PSReadLine; never reconstruct it from text.
    class ShellDispatch final
    {
    public:
        using Kind = Interaction::Kind;
        explicit ShellDispatch(CoreControl& core, TerminalGrid& terminal, ShellStats& stats, std::function<void(bool)> focus) :
            _core{ core }, _terminal{ terminal }, _stats{ stats }, _focus{ std::move(focus) } {}

        ~ShellDispatch()
        {
            if (_focused)
            {
                _focus(false);
            }
        }

        void apply(const Interaction::Event& e)
        {
            const Microsoft::Terminal::Core::ControlKeyStates states{ static_cast<DWORD>(e.modifiers) };
            switch (e.kind)
            {
            case Kind::Focus:
            case Kind::Blur:
                _focused = e.kind == Kind::Focus;
                _dragging = false;
                _remainder = 0;
                _focus(_focused);
                break;
            case Kind::Key:
            {
                const auto vk = static_cast<WORD>(e.code);
                _core.TrySendKeyEvent(vk, e.scan, states, true);
                _core.TrySendKeyEvent(vk, e.scan, states, false);
                ++_stats.keys;
                break;
            }
            case Kind::Character:
            case Kind::Commit:
            {
                {
                    const auto lock = _terminal.LockForWriting();
                    if (_terminal.IsSelectionActive())
                    {
                        _terminal.ClearSelection();
                        if (e.code == 0x1b)
                        {
                            return;
                        }
                    }
                    _terminal.TrySnapOnInput();
                }
                if (e.kind == Kind::Commit || e.code > 0xffff)
                {
                    // Same text path as a committed composition, not a paste.
                    wchar_t units[2]{ static_cast<wchar_t>(e.code), 0 };
                    if (e.code > 0xffff)
                    {
                        units[0] = static_cast<wchar_t>(0xd800 + ((e.code - 0x10000) >> 10));
                        units[1] = static_cast<wchar_t>(0xdc00 + (e.code & 1023));
                    }
                    _core.SendInput({ units, units[1] ? 2u : 1u });
                    ++_stats.commits;
                }
                else
                {
                    if (!_core.SendCharEvent(static_cast<wchar_t>(e.code), e.scan, states))
                    {
                        return; // An untranslated character isn't a reason to close the shell.
                    }
                    // SendCharEvent represents a key-down. Pair it just like
                    // the special keys above: otherwise adjacent equal keys
                    // can be coalesced as one repeating Win32 input record.
                    if (const auto vk = static_cast<WORD>(MapVirtualKeyW(e.scan, MAPVK_VSC_TO_VK)))
                    {
                        _core.TrySendKeyEvent(vk, e.scan, states, false);
                    }
                    ++_stats.characters;
                }
                break;
            }
            case Kind::Resize:
            {
                _dragging = false;
                // This owner has no local renderer. Resize and input share
                // one ordered pump, never a worker per window notification.
                const auto result = _core.ResizeGrid(e.x, e.y);
                THROW_IF_FAILED(result);
                _stats.resizes += result == S_OK;
                break;
            }
            case Kind::Press:
            case Kind::Drag:
            case Kind::Release:
            case Kind::Wheel:
                pointer(e, states);
                break;
            default:
                THROW_HR(E_INVALIDARG);
            }
        }

    private:
        void pointer(const Interaction::Event& e, Microsoft::Terminal::Core::ControlKeyStates states)
        {
            const til::point point{ e.x, e.y };
            const auto wheel = e.kind == Kind::Wheel;
            const auto press = e.kind == Kind::Press;
            const auto release = e.kind == Kind::Release;
            const auto message = wheel ? WM_MOUSEWHEEL : (press ? WM_LBUTTONDOWN : (release ? WM_LBUTTONUP : WM_MOUSEMOVE));
            {
                const auto lock = _terminal.LockForWriting();
                const auto viewport = _terminal.GetViewport();
                if (viewport.Width() != e.frame.grid.columns || viewport.Height() != e.frame.grid.rows || _terminal.IsAlternateBuffer() != e.frame.alternate || (!wheel && viewport.Top() != e.frame.top))
                {
                    _dragging = false;
                    return; // Never reinterpret old coordinates after a reflow or scroll.
                }
                if (states.IsShiftPressed() || (!_terminal.IsTrackingMouseInput() && !(wheel && _terminal.ShouldSendAlternateScroll(message, e.delta))))
                {
                    if (wheel)
                    {
                        _remainder += e.delta;
                        const auto lines = (_remainder / WHEEL_DELTA) * 3;
                        _remainder %= WHEEL_DELTA;
                        _terminal.UserScrollViewport(viewport.Top() - lines);
                        ++_stats.wheels;
                    }
                    else if (press)
                    {
                        _terminal.ClearSelection();
                        _terminal.SetSelectionAnchor(point);
                        _dragging = true;
                        ++_stats.selections;
                    }
                    else if (_dragging)
                    {
                        _terminal.SetSelectionEnd(point);
                        _dragging = !release;
                    }
                    return;
                }
            }
            _core.SendMouseEvent(point, message, states, e.delta, { !wheel && !release, false, false });
        }

        CoreControl& _core;
        TerminalGrid& _terminal;
        ShellStats& _stats;
        std::function<void(bool)> _focus;
        int _remainder{};
        bool _focused{}, _dragging{};
    };

    class ShellOwner final
    {
    public:
        using Kind = Interaction::Kind;
        using Clock = std::chrono::steady_clock;

        explicit ShellOwner(const std::filesystem::path& directory, bool stopOnly) :
            _directory{ directory },
            _smoke{ std::filesystem::is_regular_file(directory / L".screen-shell-smoke") },
            _stopOnly{ stopOnly }
        {
            const auto name = directory.filename().wstring();
            const auto has = [&](const wchar_t* file) { return std::filesystem::is_regular_file(directory / file); };
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, (_stopOnly && !_smoke) || !name.starts_with(L"ScreenReplica-") || !has(L".screen-replica-shell") || !has(L"AtlasViewer.exe") || has(L".screen-replica-smoke"));
            _prefix = L"Local\\WT.TS5c." + name;
        }

        // Reopening the same layout is a payload-free wakeup, not a second
        // shell. The event lives for exactly as long as the original owner.
        bool claim()
        {
            bool exists{};
            _wake.create(wil::EventOptions::None, _prefix.c_str(), nullptr, &exists);
            if (exists)
            {
                _wake.SetEvent();
                WEX::Logging::Log::Comment(L"TS5c existing owner signalled; no launch");
            }
            return !exists;
        }

        void run(CoreControl& core, TerminalGrid& terminal, const Connection::ConptyConnection& connection, const ColdBindTrace& trace, const std::function<void(bool)>& focus)
        {
            const auto session = connection.SessionId();
            if (_smoke)
            {
                auto id = Microsoft::Console::Utils::GuidToPlainString(session);
                std::ranges::transform(id, id.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
                _session = id;
                const auto prefix = L"Local\\WT.U2." + id + L".Z";
                _resume.create(wil::EventOptions::None, (prefix + L".resume").c_str());
                _done.create(wil::EventOptions::None, (prefix + L".done").c_str());
                _probe.create(wil::EventOptions::None, (prefix + L".probe").c_str());
            }
            wil::shared_event ended;
            ended.create(wil::EventOptions::ManualReset);
            const auto state = connection.StateChanged(winrt::auto_revoke, [ended](const auto& sender, auto&&) {
                if (sender.State() >= Connection::ConnectionState::Closed)
                {
                    ended.SetEvent();
                }
            });
            auto cleanup = wil::scope_exit([&]() noexcept {
                if (_resume)
                {
                    _resume.SetEvent();
                }
                core.Close();
            });
            connection.Start();
            wil::unique_handle root;
            THROW_IF_FAILED(connection.as<Connection::IConptyLaunch>()->DuplicateRootProcess(root.addressof()));
            _pid = GetProcessId(root.get());
            const auto initialResizes = trace.resizes.load();
            const auto deadline = Clock::now() + std::chrono::seconds{ _smoke ? 60 : 900 };
            Interaction::Grid grid{ 88, 24 };
            uint64_t generation = 2;
            for (; Clock::now() < deadline && !ended.wait(0); generation += 2)
            {
                THROW_HR_IF(E_UNEXPECTED, trace.starts != 1 || !_pid || connection.SessionId() != session || Connection::SessionProcess::Read(connection).root.pid != _pid);
                const Sync::Stream stream{ std::bit_cast<std::array<uint8_t, 16>>(session), generation };
                const auto action = view(stream, grid, core, terminal, ended, focus, deadline);
                if (_stopOnly)
                {
                    THROW_HR_IF(E_FAIL, action != Kind::Stop || ended.wait(0) || _stats.resizes != 2 || trace.resizes != initialResizes + 2);
                }
                if (!action || action == Kind::Stop || ended.wait(0))
                {
                    break;
                }
                if (action == Kind::Detach)
                {
                    if (_smoke)
                    {
                        // The previous process has exited. Let PowerShell finish
                        // work with no viewer and only then invite a new launch.
                        THROW_HR_IF(E_FAIL, generation != 4 || _nonce.empty());
                        _resume.SetEvent();
                        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), !_done.wait(8000));
                        const auto until = Clock::now() + std::chrono::seconds{ 5 };
                        for (;;)
                        {
                            Sync::Image sample;
                            if (Sync::Capture(terminal, sample) == S_OK && contains(sample, L"U2-DONE-Z-42-" + _nonce))
                            {
                                break;
                            }
                            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), Clock::now() >= until || ended.wait(10));
                        }
                        const wil::unique_handle parked{ OpenEventW(EVENT_MODIFY_STATE, FALSE, (_prefix + L".parked").c_str()) };
                        THROW_LAST_ERROR_IF(!parked);
                        THROW_IF_WIN32_BOOL_FALSE(SetEvent(parked.get()));
                    }
                    HANDLE signals[]{ ended.get(), _wake.get() };
                    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
                    if (remaining <= 0 || WaitForMultipleObjects(ARRAYSIZE(signals), signals, FALSE, static_cast<DWORD>(remaining)) != WAIT_OBJECT_0 + 1)
                    {
                        break;
                    }
                }
            }
            if (_smoke && !_stopOnly)
            {
                THROW_HR_IF(E_FAIL, generation != 6 || !ended.wait(0) || trace.starts != 1 || !_matchedSession || !_contrast);
                THROW_HR_IF(E_FAIL, _stats.resizes != 1 || trace.resizes != initialResizes + 1 || _stats.commits != 2 || _stats.keys != 2 || _stats.selections != 1 || _stats.wheels != 2);
                THROW_HR_IF(E_FAIL, core.HeadlessDrainStatus() != Connection::DrainStatus::Complete || !core.FinalizedAtMs());
                Sync::Image result;
                THROW_HR_IF(E_FAIL, Sync::Capture(terminal, result) != S_OK || !contains(result, L"END:" + std::to_wstring(_pid) + L":\u4e2d\u6587:42:" + _nonce + L":nested"));
                DWORD code{};
                THROW_HR_IF(E_FAIL, WaitForSingleObject(root.get(), 5000) != WAIT_OBJECT_0 || !GetExitCodeProcess(root.get(), &code) || code != 37);
                WEX::Logging::Log::Comment(fmt::format(L"TS5c complete owner={} app={} session={} starts=1 resize=104x28 selection=1 wheels=2 commits=2 windowless=42 exit={}", GetCurrentProcessId(), _pid, winrt::to_hstring(session).c_str(), code).c_str());
            }
            if (!ended.wait(0))
            {
                // Confirmed stop or deadline, including while windowless.
                THROW_IF_FAILED(connection.as<Connection::IConptyDrain>()->CancelAndWait(5000));
            }
            core.Close();
            cleanup.release();
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), WaitForSingleObject(root.get(), 6000) != WAIT_OBJECT_0);
            if (_stopOnly)
            {
                THROW_HR_IF(E_FAIL, generation != 2 || trace.starts != 1 || !_scaled || !_matchedSession);
                WEX::Logging::Log::Comment(fmt::format(L"TS5c stopped owner={} app={} dpi=96->144->96 grid=88x24->{}x{}->88x24 confirmations=2 root=exited", GetCurrentProcessId(), _pid, _scaled->columns, _scaled->rows).c_str());
            }
        }

    private:
        static bool contains(const Sync::Image& image, std::wstring_view marker)
        {
            return std::ranges::any_of(image.lines, [&](const auto& line) { return line.text.find(marker) != std::wstring::npos; });
        }

        void inspect(const Sync::Image& image, const AtlasReceipt& receipt)
        {
            const auto& v = image.view;
            THROW_HR_IF(E_FAIL, receipt.width != receipt.cellWidth * v.columns || receipt.height != receipt.cellHeight * v.rows);
            // This is a fixed PSReadLine sample, not an arbitrary application:
            // both the prompt and the indexed syntax highlighting must be legible.
            if (!_contrast)
            {
                for (const auto& line : image.lines)
                {
                    if (line.text.starts_with(L"U2> $word='\u4e2d\u6587'") && v.cursor.x == 16)
                    {
                        size_t run{};
                        for (uint16_t x = 0; x < 16; ++x)
                        {
                            if (x >= line.runs[run].end)
                            {
                                ++run;
                            }
                            const auto& style = line.runs[run];
                            const auto fg = style.foreground;
                            const auto bg = style.background;
                            const auto contrast = std::max({ std::abs(GetRValue(fg) - GetRValue(bg)), std::abs(GetGValue(fg) - GetGValue(bg)), std::abs(GetBValue(fg) - GetBValue(bg)) });
                            if (line.glyph(x) != L" " && !line.glyph(x).empty() && contrast < 64)
                            {
                                WEX::Logging::Log::Comment(fmt::format(L"TS5c invisible PSReadLine cell={} fg={:08X} bg={:08X}", x, style.foreground, style.background).c_str());
                                THROW_HR(E_FAIL);
                            }
                        }
                        _contrast = true;
                    }
                }
            }
            if (!_matchedSession)
            {
                _matchedSession = contains(image, L"U2-READY-" + std::to_wstring(_pid) + L"-" + _session + L"-Workspace-65001");
            }
            if (_stopOnly)
            {
                if (receipt.dpi == 144 && v.columns < 88 && v.rows < 24)
                {
                    _scaled = Interaction::Grid{ v.columns, v.rows };
                }
            }
            else if (_nonce.empty())
            {
                for (const auto& row : image.lines)
                {
                    if (row.text.starts_with(L"SEED:40:") && row.text.size() >= 40 && row.text.find_first_not_of(L"0123456789abcdef", 8) >= 40)
                    {
                        _nonce = row.text.substr(8, 32);
                    }
                }
            }
        }

        std::optional<Kind> view(Sync::Stream stream, Interaction::Grid& grid, CoreControl& core, TerminalGrid& terminal, const wil::shared_event& ended, const std::function<void(bool)>& focus, Clock::time_point deadline)
        {
            Interaction::Gate gate{ stream };
            Sync::Publisher publisher{ stream };
            ShellDispatch input{ core, terminal, _stats, focus };
            const auto mode = _stopOnly ? Presentation::StopSmoke : (_smoke ? Presentation::ShellSmoke : Presentation::Shell);
            Transport viewer{ _directory, stream, mode, grid, _pid };
            Interaction::Batch batch;
            Interaction::Frame shown;
            std::optional<Kind> result;
            uint32_t frames{};
            bool refresh{}, idleEdit{};
            auto progress = Clock::now();
            _wake.ResetEvent();
            while (!gate.closed() && Clock::now() < deadline && !ended.wait(0))
            {
                Sync::Image image;
                const auto hr = Sync::Capture(terminal, image);
                THROW_IF_FAILED(hr);
                const auto packet = hr == S_OK ? publisher.next(std::move(image), refresh) : Sync::Packet{};
                try
                {
                    viewer.exchangeInput(packet, gate.accepted(), batch);
                }
                catch (...)
                {
                    if (!_smoke && WaitForSingleObject(viewer.process(), 0) == WAIT_OBJECT_0)
                    {
                        return Kind::Detach; // Never replay ambiguous input to a replacement.
                    }
                    throw;
                }
                const auto receipt = viewer.atlas();
                if (packet.revision || receipt.frames != frames)
                {
                    // A local DPI redraw can advance the submission count
                    // while the shared model revision remains unchanged.
                    THROW_HR_IF(E_UNEXPECTED, receipt.revision != publisher.revision());
                    frames = receipt.frames;
                    refresh = !viewer.ready();
                    THROW_HR_IF(E_FAIL, _smoke && !viewer.offscreen() && receipt.occluded >= 10);
                    if (!refresh)
                    {
                        const auto& v = publisher.current().view;
                        shown = { receipt.revision, { v.columns, v.rows }, v.top, v.alternate };
                    }
                    if (_smoke && !refresh)
                    {
                        inspect(publisher.current(), receipt);
                    }
                }
                if (!gate.accept(batch, shown))
                {
                    // Retire an inconsistent input stream, not the application.
                    THROW_HR_IF(E_UNEXPECTED, _smoke);
                    result = Kind::Detach;
                    break;
                }
                if (_smoke)
                {
                    if (batch.count)
                    {
                        progress = Clock::now();
                        WEX::Logging::Log::Comment(fmt::format(L"TS5c input generation={} revision={} batch={} events={} accepted={} grid={}x{} top={} cursor={}", stream.generation, shown.revision, batch.first, batch.count, gate.accepted(), shown.grid.columns, shown.grid.rows, shown.top, publisher.current().view.cursor.x).c_str());
                    }
                    if (Clock::now() - progress > std::chrono::seconds{ 12 })
                    {
                        const auto& v = publisher.current().view;
                        WEX::Logging::Log::Comment(fmt::format(L"TS5c stalled generation={} shown={} accepted={} top={} height={} cursor={},{}", stream.generation, shown.revision, gate.accepted(), v.top, v.bufferHeight, v.cursor.x, v.cursor.y).c_str());
                        THROW_HR(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                    }
                }
                for (uint32_t i = 0; i < batch.count && !ended.wait(0); ++i)
                {
                    const auto& event = batch.events[i];
                    if (Interaction::terminalAction(event.kind))
                    {
                        result = event.kind;
                    }
                    else
                    {
                        input.apply(event);
                        idleEdit |= !packet.revision && event.kind == Kind::Character;
                        if (event.kind == Kind::Resize)
                        {
                            grid = { event.x, event.y };
                        }
                    }
                }
                if (!gate.closed())
                {
                    ended.wait(refresh ? 100 : 16);
                }
            }
            if (_smoke && stream.generation == 6)
            {
                // After EOF, present the sealed output once, with no further
                // input dispatch. Never infer the last frame from root exit.
                Sync::Image final;
                THROW_HR_IF(E_FAIL, !ended.wait(0) || core.HeadlessDrainStatus() != Connection::DrainStatus::Complete || Sync::Capture(terminal, final) != S_OK);
                viewer.exchangeInput(publisher.next(std::move(final), true), gate.accepted(), batch);
                THROW_HR_IF(E_FAIL, batch.count || !viewer.ready() || viewer.atlas().revision != publisher.revision());
            }
            // A second launcher while a viewer was already bound must not
            // reopen it automatically after the user clicks X. Clear that
            // stale wake before the old HWND disappears, never after it.
            _wake.ResetEvent();
            THROW_HR_IF(E_FAIL, !viewer.stop());
            if (_smoke)
            {
                const auto action = !result ? L"eof" : result == Kind::Replace ? L"replace" :
                                                   result == Kind::Detach      ? L"detach" :
                                                                                 L"stop";
                const auto receipt = viewer.atlas();
                WEX::Logging::Log::Comment(fmt::format(L"TS5c view owner={} app={} viewer={} generation={} screen={}x{} accepted={} target={} frames={} visible={} readbacks={} occluded={} action={}", GetCurrentProcessId(), _pid, viewer.pid(), stream.generation, grid.columns, grid.rows, gate.accepted(), viewer.target(), receipt.frames, receipt.visible, receipt.readbacks, receipt.occluded, action).c_str());
                THROW_HR_IF(E_FAIL, !gate.accepted() || !viewer.ready() || receipt.dpi != 96);
                if (_stopOnly)
                {
                    THROW_HR_IF(E_FAIL, grid.columns != 88 || grid.rows != 24);
                    return result;
                }
                THROW_HR_IF(E_FAIL, _nonce.empty());
                if (stream.generation == 2)
                {
                    THROW_HR_IF(E_FAIL, result != Kind::Replace || !contains(publisher.current(), L"U2> $word='\u4e2d\u6587'"));
                }
                if (stream.generation == 4)
                {
                    THROW_HR_IF(E_FAIL, result != Kind::Detach || !idleEdit || !contains(publisher.current(), L"BACK:\u4e2d\u6587:41:" + std::to_wstring(_pid) + L":" + _nonce));
                    WEX::Logging::Log::Comment(fmt::format(L"TS5c idle edit delivered without a new frame; PSReadLine glyphs with ink={}/13", viewer.promptGlyphs()).c_str());
                    THROW_HR_IF(E_FAIL, viewer.promptGlyphs() != 13);
                }
            }
            return result;
        }

        std::filesystem::path _directory;
        bool _smoke{}, _stopOnly{}, _matchedSession{}, _contrast{};
        std::optional<Interaction::Grid> _scaled;
        DWORD _pid{};
        std::wstring _prefix, _session, _nonce;
        wil::unique_event _wake, _resume, _done, _probe;
        ShellStats _stats;
    };
}
