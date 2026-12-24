// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

namespace winrt::Microsoft::Terminal::TerminalConnection
{
    enum class LaunchStage : uint32_t
    {
        BeforeCreation,
        ProcessCreated,
        StartingReader,
        Ready,
    };

    // Private transport evidence, not a registry receipt or an application result.
    // A nonzero PID survives failure of a later step. S_OK requires reader setup.
    struct LaunchEvidence
    {
        guid sessionId{};
        DWORD rootPid{};
        DWORD columns{};
        DWORD rows{};
        HRESULT result{ E_PENDING };
        LaunchStage stage{ LaunchStage::BeforeCreation };
    };

    // New IID for the larger output structure: old callers have a smaller buffer.
    struct __declspec(uuid("24294336-a37c-4898-a157-3c0ae9aa600f")) IConptyLaunch : ::IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetLaunchEvidence(LaunchEvidence* evidence) noexcept = 0;
        // A caller-owned, wait/query-only duplicate, available until Close.
        virtual HRESULT STDMETHODCALLTYPE DuplicateRootProcess(HANDLE* process) noexcept = 0;
    };
}
