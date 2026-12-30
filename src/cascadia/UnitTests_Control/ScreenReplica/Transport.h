// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "Channel.h"
#include <filesystem>
#include <wil/resource.h>

namespace ControlUnitTests::ScreenLab
{
    // The owner is the only sender. Waits are bounded, always outside the
    // terminal lock, and observe the exact child process as well as the ack.
    class Transport final
    {
    public:
        explicit Transport(const std::filesystem::path& directory, const Sync::Stream stream, const Presentation presentation = Presentation::None, const Interaction::Grid initial = {}, const DWORD applicationPid = 0)
        {
            SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
            const wil::unique_handle mapping{ CreateFileMappingW(INVALID_HANDLE_VALUE, &inherit, PAGE_READWRITE, 0, sizeof(Slot), nullptr) };
            THROW_LAST_ERROR_IF(!mapping);
            _slot.reset(static_cast<Slot*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(Slot))));
            THROW_LAST_ERROR_IF(!_slot);
            _slot->stream = stream;
            _slot->ownerPid = GetCurrentProcessId();
            _slot->presentation = presentation;
            _slot->initial = initial;
            _slot->applicationPid = applicationPid;
            // Explicit, separate automation mode. Never switch a visible or
            // manual run to an offscreen renderer on presentation failure.
            _offscreen = simulatedInput(presentation) && std::filesystem::is_regular_file(directory / L".screen-shell-offscreen");
            _slot->offscreen = _offscreen;
            _request.reset(CreateEventW(&inherit, FALSE, FALSE, nullptr));
            _response.reset(CreateEventW(&inherit, FALSE, FALSE, nullptr));
            _stop.reset(CreateEventW(&inherit, TRUE, FALSE, nullptr));
            THROW_LAST_ERROR_IF(!_request || !_response || !_stop);
            wil::unique_handle parent;
            THROW_IF_WIN32_BOOL_FALSE(DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), parent.put(), SYNCHRONIZE, TRUE, 0));
            HANDLE handles[]{ mapping.get(), _request.get(), _response.get(), _stop.get(), parent.get() };
            const auto atlas = std::filesystem::is_regular_file(directory / L"AtlasViewer.exe");
            THROW_HR_IF(E_INVALIDARG, interactive(presentation) && (!atlas || !initial.valid()));
            const auto executable = directory / (atlas ? L"AtlasViewer.exe" : L"ScreenViewer.exe");
            std::wstring command = L"\"" + executable.wstring() + L"\"";
            for (const auto handle : handles)
            {
                command += L" " + std::to_wstring(reinterpret_cast<uintptr_t>(handle));
            }
            SIZE_T size{};
            InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
            std::vector<std::byte> storage(size);
            STARTUPINFOEXW startup{};
            startup.StartupInfo.cb = sizeof(startup);
            startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
            THROW_IF_WIN32_BOOL_FALSE(InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size));
            auto release = wil::scope_exit([&]() noexcept { DeleteProcThreadAttributeList(startup.lpAttributeList); });
            THROW_IF_WIN32_BOOL_FALSE(UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr));
            PROCESS_INFORMATION info{};
            THROW_IF_WIN32_BOOL_FALSE(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, directory.c_str(), &startup.StartupInfo, &info));
            const wil::unique_handle thread{ info.hThread };
            _child.reset(info.hProcess);
            auto cancel = wil::scope_exit([&]() noexcept { (void)stop(); });
            wait();
            THROW_HR_IF(E_UNEXPECTED, _slot->viewerPid != info.dwProcessId || info.dwProcessId == GetCurrentProcessId() || atlas != (_slot->atlas.enabled != 0));
            cancel.release();
        }

        ~Transport() { (void)stop(); }
        HANDLE process() const noexcept { return _child.get(); }
        DWORD pid() const noexcept { return GetProcessId(process()); }
        uint64_t revision() const noexcept { return _slot->revision; }
        uint64_t applyNs() const noexcept { return _slot->applyNs; }
        AtlasReceipt atlas() const noexcept { return _slot->atlas; }
        const wchar_t* target() const noexcept { return _offscreen ? L"WARP" : L"HWND"; }
        uint32_t promptGlyphs() const noexcept { return _slot->promptGlyphs; }

        bool offscreen() const noexcept { return _offscreen; }
        bool ready() const noexcept { return inputReady(_slot->atlas, _offscreen); }

        std::vector<uint32_t> pixels()
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, !_slot->atlas.enabled);
            THROW_HR_IF(E_FAIL, send({}, Request::ReadPixels) != Sync::Result::Applied);
            const auto count = static_cast<uint64_t>(_slot->atlas.width) * _slot->atlas.height;
            THROW_HR_IF(E_BOUNDS, !count || count > Sync::MaxBytes / sizeof(uint32_t) || count * sizeof(uint32_t) != _slot->size);
            std::vector<uint32_t> result(static_cast<size_t>(count));
            std::memcpy(result.data(), _slot->data, _slot->size);
            return result;
        }

        // Copy the event records while the owner has the slot. Never call
        // terminal code with a reference into the interprocess mapping.
        void exchangeInput(const Sync::Packet& frame, const uint64_t accepted, Interaction::Batch& result)
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, !interactive(_slot->presentation));
            _slot->accepted = accepted;
            submit(frame.bytes, frame.bytes.empty() ? Request::Poll : Request::Present);
            THROW_HR_IF(E_UNEXPECTED, _slot->result != Sync::Result::Applied || (!frame.bytes.empty() && _slot->revision != frame.revision));
            THROW_HR_IF(E_BOUNDS, _slot->input.count > result.events.size());
            result.stream = _slot->input.stream;
            result.first = _slot->input.first;
            result.count = _slot->input.count;
            std::copy_n(_slot->input.events.begin(), result.count, result.events.begin());
        }

        bool replacementRequested() const noexcept
        {
            DWORD code{};
            return WaitForSingleObject(process(), 0) == WAIT_OBJECT_0 && GetExitCodeProcess(process(), &code) && code == ReplaceViewer;
        }

        [[nodiscard]] bool stop() noexcept
        {
            SetEvent(_stop.get());
            DWORD code{};
            return WaitForSingleObject(process(), 5000) == WAIT_OBJECT_0 && GetExitCodeProcess(process(), &code) && code == 0;
        }

        // An intentionally stopped consumer cannot free its slot. New
        // samples go to Latest, not into this memory until release().
        void park(const Sync::Packet& packet)
        {
            submit(packet.bytes, Request::Park);
            _parked = true;
        }
        [[nodiscard]] Sync::Result release()
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, !_parked);
            THROW_IF_WIN32_BOOL_FALSE(SetEvent(_request.get()));
            wait();
            _parked = false;
            return _slot->result;
        }
        [[nodiscard]] Sync::Result send(const std::span<const uint8_t> bytes, const Request request = Request::Verify)
        {
            THROW_HR_IF(E_INVALIDARG, request == Request::Park);
            submit(bytes, request);
            return _slot->result;
        }
        [[nodiscard]] bool equals(const Sync::Replica& reference) const
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, _parked);
            const auto canonical = reference.snapshot();
            return revision() == reference.revision() && _slot->size == canonical.size() &&
                   std::equal(canonical.begin(), canonical.end(), _slot->data);
        }

    private:
        void wait() const
        {
            HANDLE handles[]{ _response.get(), process() };
            const auto result = WaitForMultipleObjects(ARRAYSIZE(handles), handles, FALSE, interactive(_slot->presentation) ? 30000 : 8000);
            THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_TIMEOUT), result == WAIT_TIMEOUT);
            if (result != WAIT_OBJECT_0)
            {
                THROW_IF_FAILED(static_cast<HRESULT>(_slot->atlas.failure));
                THROW_HR(RO_E_CLOSED);
            }
        }
        void submit(std::span<const uint8_t> bytes, Request request)
        {
            THROW_HR_IF(E_ILLEGAL_METHOD_CALL, _parked);
            THROW_HR_IF(E_BOUNDS, bytes.size() > Sync::MaxBytes);
            _slot->request = request;
            _slot->size = static_cast<uint32_t>(bytes.size());
            std::ranges::copy(bytes, _slot->data);
            THROW_IF_WIN32_BOOL_FALSE(SetEvent(_request.get()));
            wait();
        }

        wil::unique_handle _request, _response, _stop, _child;
        wil::unique_mapview_ptr<Slot> _slot;
        bool _parked{}, _offscreen{};
    };
}
