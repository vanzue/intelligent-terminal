// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include "../inc/IndependentHost.h"

// In-process probe for the opt-in, unpackaged Debug host. The launcher must
// still be able to open this image at its original path and discover this
// exact handoff HWND. A notification icon is neither required nor sufficient.
struct PreviewRoute : winrt::implements<PreviewRoute, Microsoft::Terminal::IIndependentRoute>
{
    explicit PreviewRoute(HWND handoff) :
        _handoff{ handoff },
        _image{ wil::QueryFullProcessImageNameW<std::wstring>() },
        _portable{ _image.parent_path() / L".portable" },
        _preview{ _image.parent_path() / L".headless-preview" }
    {
        _qualified = GetClassNameW(_handoff, _className, ARRAYSIZE(_className)) &&
                     GetDriveTypeW(_image.root_path().c_str()) == DRIVE_FIXED && _readIdentity(_original);
    }

    HRESULT STDMETHODCALLTYPE CheckRoute() noexcept override
    {
        DWORD pid{};
        FILE_ID_INFO current{};
        if (!_qualified || GetWindowThreadProcessId(_handoff, &pid) != GetCurrentThreadId() || pid != GetCurrentProcessId() ||
            FindWindowW(_className, nullptr) != _handoff || !_isMarker(_portable) || !_isMarker(_preview) || !_readIdentity(current) ||
            current.VolumeSerialNumber != _original.VolumeSerialNumber || memcmp(&current.FileId, &_original.FileId, sizeof(current.FileId)) != 0)
        {
            return S_FALSE;
        }
        return S_OK;
    }

private:
    static bool _isMarker(const std::filesystem::path& path) noexcept
    {
        const auto attrs = GetFileAttributesW(path.c_str());
        return attrs != INVALID_FILE_ATTRIBUTES && WI_IsFlagClear(attrs, FILE_ATTRIBUTE_DIRECTORY);
    }

    bool _readIdentity(FILE_ID_INFO& info) const noexcept
    {
        const wil::unique_hfile file{ CreateFileW(_image.c_str(), GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) };
        return file && GetFileInformationByHandleEx(file.get(), FileIdInfo, &info, sizeof(info));
    }

    HWND _handoff;
    std::filesystem::path _image;
    std::filesystem::path _portable;
    std::filesystem::path _preview;
    wchar_t _className[256]{};
    FILE_ID_INFO _original{};
    bool _qualified{};
};
