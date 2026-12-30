// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#if !defined(WT_TEST_COLD_BIND) || !defined(_DEBUG)
#error The PowerShell workload is only available in the instrumented Debug layout.
#endif

#include <shlobj.h>
#include <filesystem>

// The launcher, not a profile, command line or file in the workspace, owns
// the entire argv. The user's manual layout never installs the smoke functions.
namespace ColdBindPowerShell
{
    inline constexpr wchar_t Selector[] = L"coldBindPowerShell";
    inline constexpr uint32_t Columns = 88;
    inline constexpr uint32_t Rows = 24;

    inline std::filesystem::path Image()
    {
        wil::unique_cotaskmem_string programFiles;
        THROW_IF_FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, programFiles.put()));
        return std::filesystem::path{ programFiles.get() } / L"PowerShell" / L"7" / L"pwsh.exe";
    }

    inline winrt::com_array<winrt::hstring> Arguments(bool smoke)
    {
        // Configure only this shell's interactive line editor, before the first
        // prompt. Neither staging nor the smoke run needs user history.
        std::wstring startup = LR"ps(
try {
    # This console belongs to the new ConPTY. PowerShell's .NET writer can
    # otherwise replace Chinese characters with '?' on a legacy code page.
    [Console]::InputEncoding = [Text.UTF8Encoding]::new($false)
    [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
    Import-Module (Join-Path $PSHOME 'Modules\PSReadLine\PSReadLine.psd1') -ErrorAction Stop
    Set-PSReadLineOption -HistorySaveStyle SaveNothing -HistorySavePath (Join-Path $PWD '.u2-history') -PredictionSource None -ErrorAction Stop
} catch { exit 72 }
[Console]::WriteLine(('PowerShell {0}    PID {1}' -f $PSVersionTable.PSVersion, $PID))
)ps";
        if (smoke)
        {
            // Only fixed synchronization events cross the fixture boundary.
            // The held commands finish while hidden and with no hosting HWND.
            startup += LR"ps(
function global:prompt { 'U2> ' }
function global:Wait-U2($phase) {
    $prefix = 'Local\WT.U2.' + ([guid]$env:WT_SESSION).ToString('D') + '.' + $phase
    $resume = [Threading.EventWaitHandle]::OpenExisting($prefix + '.resume')
    $done = [Threading.EventWaitHandle]::OpenExisting($prefix + '.done')
    $probe = [Threading.EventWaitHandle]::OpenExisting($prefix + '.probe')
    try {
        [Console]::WriteLine(('U2-WAIT-{0}-{1}-{2}' -f $phase, $global:u2Count, $global:u2Id))
        $index = 0
        while (($action = [Threading.WaitHandle]::WaitAny([Threading.WaitHandle[]]@($resume, $probe), 30000)) -eq 1) {
            ++$index
            if ($phase -eq 'H' -and $index -eq 1) {
                [Console]::WriteLine(('U3-HISTORY-' + $global:u2Id))
                1..60 | ForEach-Object { [Console]::WriteLine(('row-{0}' -f $_)) }
                [Console]::WriteLine(('U3-LONG-' + ('w' * 90) + '中文-' + $global:u2Id))
            }
            [Console]::WriteLine(('U3-SIZE-{0}-{1}-{2}x{3}' -f $phase, $index, [Console]::WindowWidth, [Console]::WindowHeight))
        }
        if ($action -ne 0) { exit 71 }
        [Console]::WriteLine(('U3-END-{0}-{1}x{2}' -f $phase, [Console]::WindowWidth, [Console]::WindowHeight))
        ++$global:u2Count
        [Console]::WriteLine(('U2-DONE-{0}-{1}-{2}' -f $phase, $global:u2Count, $global:u2Id))
        [void]$done.Set()
    } finally { $resume.Dispose(); $done.Dispose(); $probe.Dispose() }
}
[Console]::WriteLine(('U2-READY-{0}-{1}-{2}-{3}' -f $PID, ([guid]$env:WT_SESSION).ToString('D'), (Split-Path $PWD -Leaf), [Console]::OutputEncoding.CodePage))
$global:u2Ready = [Threading.EventWaitHandle]::new($true, 'ManualReset', ('Local\WT.U2.' + ([guid]$env:WT_SESSION).ToString('D') + '.started'))
)ps";
        }
#ifdef WT_TEST_SCREEN_SHELL
        if (!smoke)
        {
            startup += L"\nfunction global:prompt { 'PS> ' }\n";
        }
#endif
        return { L"-NoLogo", L"-NoProfile", L"-NoExit", L"-Command", winrt::hstring{ startup } };
    }

    inline void Configure(auto& launch)
    {
        const auto host = std::filesystem::path{ wil::GetModuleFileNameW<std::wstring>(nullptr) };
        const auto layout = host.parent_path();
        const auto marker = [&](const wchar_t* name) { return std::filesystem::is_regular_file(layout / name); };
#ifdef WT_TEST_SCREEN_SHELL
        // A distinct Debug DLL for the isolated screen test host. This
        // variant cannot act as a Windows Terminal cold-bind connection.
        THROW_HR_IF(E_ILLEGAL_METHOD_CALL, CompareStringOrdinal(host.filename().c_str(), -1, L"TE.ProcessHost.exe", -1, TRUE) != CSTR_EQUAL);
        THROW_HR_IF(E_ILLEGAL_METHOD_CALL, !marker(L".screen-replica-shell") || !marker(L"AtlasViewer.exe") || marker(L".cold-bind-test") || marker(L".screen-replica-smoke"));
        const auto smoke = marker(L".screen-shell-smoke");
#else
        THROW_HR_IF(E_ILLEGAL_METHOD_CALL, host.filename() != L"WindowsTerminal.exe" || !marker(L".portable") || !marker(L".headless-preview") || !marker(L".cold-bind-test") || !marker(L".cold-bind-background") || !marker(L".cold-bind-powershell"));
        const auto smoke = marker(L".cold-bind-powershell-smoke");
        THROW_HR_IF(E_INVALIDARG, smoke != marker(L".cold-bind-background-smoke") || marker(L".cold-bind-split-smoke"));
#endif
        const auto image = Image();
        const auto workspace = layout / L"Workspace";
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), !std::filesystem::is_regular_file(image));
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND), !std::filesystem::is_directory(workspace));
        launch.executable = image.c_str();
        launch.directory = workspace.c_str();
        launch.arguments = Arguments(smoke);
        launch.columns = Columns;
        launch.rows = Rows;
    }
}
