# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# TS5 opt-in lab only. No existing Terminal window, package, WT Protocol
# activation or user workload is involved. Use native VS developer PowerShell 7.
# -Atlas builds a separate native Atlas viewer; the default is the GDI control.
# -Atlas -PowerShell requires either -StageOnly (manual) or -DemoSmoke.
# Add -Offscreen to that smoke test for WARP and a hidden test window.
# This opens a real, short-lived PowerShell 7, not a sandbox or a general launcher.
# -Demo shows the fixed counter. -DemoSmoke drives its own two viewers without
# desktop input. -StageOnly creates a new manual layout, never a smoke layout.
[CmdletBinding()]
param(
    [switch] $SkipBuild,
    [switch] $Atlas,
    [switch] $PowerShell,
    [switch] $Offscreen,
    [switch] $StageOnly,
    [switch] $Demo,
    [switch] $DemoSmoke,
    [ValidateRange(1, 20)] [int] $Repeat = 1
)
$ErrorActionPreference = 'Stop'
if (@($Demo, $DemoSmoke, $StageOnly | Where-Object { $_ }).Count -gt 1 -or (($Demo -or $StageOnly) -and $Repeat -ne 1)) {
    throw 'Choose a demo, a staged layout, visual smoke tests or headless tests.'
}
if ($Offscreen -and !($PowerShell -and $DemoSmoke)) { throw '-Offscreen requires -PowerShell -DemoSmoke.' }
if ($PowerShell -and (!$Atlas -or !($StageOnly -or $DemoSmoke))) {
    throw 'Use -PowerShell only with -Atlas and either -StageOnly or -DemoSmoke.'
}
if ($PowerShell -and !(Test-Path -LiteralPath "$env:ProgramFiles\PowerShell\7\pwsh.exe")) { throw 'PowerShell 7 is not installed in Program Files.' }
$arch = $env:VSCMD_ARG_TGT_ARCH
if ($arch -notin 'arm64','x64' -or $arch -ne $env:VSCMD_ARG_HOST_ARCH) { throw 'Use a native ARM64 or x64 VS developer shell.' }
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$build = "$root\bin\$arch\Debug"
if (!$SkipBuild) {
    & MSBuild.exe "$root\OpenConsole.slnx" '/t:Conhost\Host_EXE;Terminal\Control\TerminalControl;Terminal\Tests\Control_UnitTests' `
        /p:Configuration=Debug "/p:Platform=$arch" "/p:PreferredToolArchitecture=$arch" /m:5 /p:CL_MPCount=6 `
        /p:GenerateAppxPackageOnBuild=false /verbosity:minimal /nodeReuse:false | Out-Host
    if ($LASTEXITCODE) { throw 'Failed to build the screen lab dependencies.' }
    if ($Atlas) {
        & MSBuild.exe "$PSScriptRoot\ScreenReplica\AtlasViewer.vcxproj" "/p:SolutionDir=$root\" `
            /p:Configuration=Debug "/p:Platform=$arch" "/p:PreferredToolArchitecture=$arch" `
            /p:BuildProjectReferences=false /verbosity:minimal /nodeReuse:false | Out-Host
        if ($LASTEXITCODE) { throw 'Failed to build the Atlas screen viewer.' }
    }
    if ($PowerShell) {
        & MSBuild.exe "$root\src\cascadia\TerminalConnection\TerminalConnection.vcxproj" "/p:SolutionDir=$root\" `
            /p:Configuration=Debug "/p:Platform=$arch" "/p:PreferredToolArchitecture=$arch" /p:BuildProjectReferences=false `
            "/p:ForceImportAfterCppDefaultProps=$PSScriptRoot\ScreenReplica\ScreenShell.props" /verbosity:minimal /nodeReuse:false | Out-Host
        if ($LASTEXITCODE) { throw 'Failed to build the fixed screen shell connection.' }
    }
}
$folder = (New-Item -ItemType Directory -Path "$build\ScreenReplica-$([guid]::NewGuid().ToString('N'))").FullName
$keep = $false
Push-Location $folder
try {
    Write-Host "TS5 layout: $folder"
    Copy-Item "$build\UnitTests_Control\*.exe", "$build\UnitTests_Control\*.dll", "$build\OpenConsole.exe" .
    $connection = if ($PowerShell) { 'ScreenShellConnection' } else { 'TerminalConnection' }
    Copy-Item "$build\$connection\TerminalConnection.dll" Microsoft.Terminal.TerminalConnection.dll
    Copy-Item "$build\Microsoft.Terminal.Control\Microsoft.Terminal.Control.dll" .
    if ($Atlas) {
        Copy-Item "$build\ScreenReplicaAtlas\AtlasViewer.exe" .
    } else {
        & cl.exe /nologo /utf-8 /W4 /WX /std:c++20 /EHsc /MT /O2 /DUNICODE /D_UNICODE "$PSScriptRoot\ScreenReplica\Viewer.cpp" /Fe:ScreenViewer.exe user32.lib gdi32.lib | Out-Host
        if ($LASTEXITCODE) { throw 'Failed to build the independent screen viewer.' }
        Remove-Item .\Viewer.obj
    }
    if (!$PowerShell -or $DemoSmoke) {
        & cl.exe /nologo /utf-8 /W4 /WX /std:c++20 /EHsc /MT "$PSScriptRoot\HeadlessConptyClient.cpp" /Fe:HeadlessConptyClient.exe | Out-Host
        if ($LASTEXITCODE) { throw 'Failed to build the fixed ConPTY workload.' }
        Remove-Item .\HeadlessConptyClient.obj
    }
    if ($PowerShell) {
        New-Item -ItemType Directory .\Workspace | Out-Null
        New-Item -ItemType File .\.screen-replica-shell | Out-Null
        if ($StageOnly) {
            $launcher = Join-Path $folder 'ScreenPowerShell.cmd'
            @'
@echo off
setlocal
pushd "%~dp0" || exit /b 1
if exist .screen-shell-smoke exit /b 1
if exist .screen-shell-offscreen exit /b 1
if not exist .screen-replica-shell exit /b 1
powershell.exe -NoLogo -NoProfile -NonInteractive -Command "Start-Process -FilePath (Join-Path $pwd 'te.exe') -WorkingDirectory $pwd -WindowStyle Hidden -ArgumentList 'Control.Unit.Tests.dll /name:*ControlCoreTests::ShowScreenPowerShell /runIgnoredTests'"
set "result=%errorlevel%"
popd
exit /b %result%
'@ | Set-Content -Encoding ascii $launcher
            $keep = $true
            return $launcher
        }
        New-Item -ItemType Directory .\Workspace\nested | Out-Null
        New-Item -ItemType File .\.screen-shell-smoke | Out-Null
        if ($Offscreen) { New-Item -ItemType File .\.screen-shell-offscreen | Out-Null }
        $target = if ($Offscreen) { 'WARP' } else { 'HWND' }
        $label = 'Local\WT.TS5c.' + (Split-Path $folder -Leaf) + '.parked'
        $arguments = 'Control.Unit.Tests.dll /name:*ControlCoreTests::ShowScreenPowerShell /runIgnoredTests /logOutput:High'
        for ($i = 0; $i -lt $Repeat; ++$i) {
            $native = & .\te.exe .\Control.Unit.Tests.dll '/name:*ControlCoreTests::ScreenInputConpty' /runIgnoredTests /logOutput:High
            $nativeCode = $LASTEXITCODE
            $native
            if ($nativeCode -or !($native -match 'TS5c native .* ACK-A ACK-B .* stale=refused exit=0') -or !($native -match 'ScreenInputConpty \[Passed\]')) {
                if (Test-Path .\client-error.txt) { Write-Warning (Get-Content -Raw .\client-error.txt) }
                throw "Native input replica run $i failed ($nativeCode)."
            }
            $stop = & .\te.exe .\Control.Unit.Tests.dll '/name:*ControlCoreTests::StopScreenPowerShell' /runIgnoredTests /logOutput:High
            $stopCode = $LASTEXITCODE
            $stop
            if ($stopCode -or !($stop -match 'TS5c stopped .* confirmations=2 root=exited') -or !($stop -match 'StopScreenPowerShell \[Passed\]')) {
                throw "PowerShell replica stop run $i failed ($stopCode)."
            }
            $parked = [Threading.EventWaitHandle]::new($false, 'AutoReset', $label)
            $owner = $null
            try {
                $owner = Start-Process "$folder\te.exe" -WorkingDirectory $folder -WindowStyle Hidden -PassThru -ArgumentList $arguments `
                    -RedirectStandardOutput "$folder\owner.log" -RedirectStandardError "$folder\owner.err"
                $end = [Diagnostics.Stopwatch]::StartNew()
                $ready = $false
                while (!$owner.HasExited -and $end.Elapsed.TotalSeconds -lt 55) {
                    if ($parked.WaitOne(200)) { $ready = $true; break }
                }
                if ($ready) {
                    $reopen = & .\te.exe .\Control.Unit.Tests.dll '/name:*ControlCoreTests::ShowScreenPowerShell' /runIgnoredTests /logOutput:High
                    $reopenCode = $LASTEXITCODE
                    $reopen
                    if ($reopenCode -or !($reopen -match 'TS5c existing owner signalled; no launch')) { throw 'The same layout did not signal the original owner.' }
                }
                if (!$owner.WaitForExit(20000)) { throw 'The shell test owner did not finish.' }
                $report = (Get-Content -Raw .\owner.log).Replace("`0", '')
                $report
                if ((Get-Item .\owner.err).Length) { Write-Warning (Get-Content -Raw .\owner.err) }
                if (!$ready -or $owner.ExitCode -or $report -notmatch 'TS5c complete .*windowless=42 exit=37' -or $report -notmatch 'ShowScreenPowerShell \[Passed\]') {
                    throw "PowerShell replica run $i failed ($($owner.ExitCode))."
                }
                $views = [regex]::Matches($report, 'TS5c view owner=(\d+) app=(\d+) viewer=(\d+) generation=(\d+) screen=104x28 .*action=(\w+)')
                if ($views.Count -ne 3 -or ($views.ForEach({ $_.Groups[4].Value }) -join ',') -ne '2,4,6' -or
                    ($views.ForEach({ $_.Groups[5].Value }) -join ',') -ne 'replace,detach,eof' -or
                    ($views.ForEach({ $_.Groups[1].Value }) | Select-Object -Unique).Count -ne 1 -or
                    ($views.ForEach({ $_.Groups[2].Value }) | Select-Object -Unique).Count -ne 1 -or
                    ($views.ForEach({ $_.Groups[3].Value }) | Select-Object -Unique).Count -ne 3) {
                    throw 'Expected one owner and shell with three successive viewers.'
                }
                $all = ($native + $stop + $report) -join "`n"
                if ([regex]::Matches($all, "TS5c (input viewer|view owner)=.* target=$target ").Count -ne 6) {
                    throw "The named presentation target ($target) was not exercised in all six viewers."
                }
            } finally {
                $parked.Dispose()
                if ($owner) { $owner.Dispose() }
            }
        }
        return
    }
    if ($StageOnly) {
        $launcher = Join-Path $folder 'ScreenReplica.cmd'
        @'
@echo off
setlocal
pushd "%~dp0" || exit /b 1
if exist .screen-replica-smoke exit /b 1
.\te.exe Control.Unit.Tests.dll /name:*ControlCoreTests::ShowScreenReplica /runIgnoredTests /logOutput:High
set "result=%errorlevel%"
popd
exit /b %result%
'@ | Set-Content -Encoding ascii $launcher
        $keep = $true
        return $launcher
    }
    if ($DemoSmoke) { New-Item -ItemType File .\.screen-replica-smoke | Out-Null }
    $filter = if ($Demo -or $DemoSmoke) { '*ControlCoreTests::ShowScreenReplica' } else { '*::ScreenStream*' }
    $expected = if ($Demo -or $DemoSmoke) { 'ShowScreenReplica' } else { 'ScreenStreamTransport','ScreenStreamConpty','ScreenStreamCost' }
    for ($i = 0; $i -lt $Repeat; $i++) {
        $cases = @(@{ Filter = $filter; Expected = $expected })
        if ($Atlas -and !$Demo -and !$DemoSmoke) {
            $cases += @{ Filter = '*ScreenReplicaTests::AtlasPixelParity'; Expected = 'AtlasPixelParity' }
        }
        foreach ($case in $cases) {
            $report = & .\te.exe .\Control.Unit.Tests.dll "/name:$($case.Filter)" /runIgnoredTests /logOutput:High
            $code = $LASTEXITCODE
            $report
            $missing = $case.Expected | Where-Object { @($report -match "EndGroup: .*::$_ \[Passed\]").Count -ne 1 }
            if ($code -or $missing) {
                if (Test-Path .\client-error.txt) { Write-Warning (Get-Content -Raw .\client-error.txt) }
                throw "Screen run $i failed ($code) or missing: $($missing -join ', ')"
            }
            if ($Atlas -and !($report -match 'TS5b (Atlas|parity)')) { throw 'Missing Atlas evidence: rebuild the Debug test host and viewer.' }
        }
    }
} finally {
    Pop-Location
    if (!$keep) {
        $owned = { Get-Process -Name ScreenViewer,AtlasViewer,HeadlessConptyClient,OpenConsole,te,te.processhost -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -and (Split-Path $_.Path) -eq $folder } }
        foreach ($p in (& $owned)) { $null = $p.WaitForExit(5000) }
        if (& $owned) { throw "Leaving active TS5 test layout: $folder" }
        Remove-Item -LiteralPath $folder -Recurse -Force
    }
}
