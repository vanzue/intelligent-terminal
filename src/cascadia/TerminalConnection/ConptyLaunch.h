// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace winrt::Microsoft::Terminal::TerminalConnection
{
    // Private transport evidence, not a registry receipt or an application result.
    // A nonzero PID survives failure of a later step. S_OK requires reader setup.
    struct LaunchEvidence
    {
        guid sessionId{};
        DWORD rootPid{};
        DWORD columns{};
        DWORD rows{};
        HRESULT result{ E_PENDING };
    };

    struct __declspec(uuid("c7a0142c-578c-4e35-a61e-57b7d124e8dc")) IConptyLaunch : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetLaunchEvidence(LaunchEvidence* evidence) noexcept = 0;
        // A caller-owned, wait/query-only duplicate, available until Close.
        virtual HRESULT STDMETHODCALLTYPE DuplicateRootProcess(HANDLE* process) noexcept = 0;
    };
}
