# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# TS5 opt-in lab only. No existing Terminal window, package, WT Protocol
# activation or user workload is involved. Use native VS developer PowerShell 7.
# -Demo shows the fixed counter. -DemoSmoke drives its own two viewers without
# desktop input. -StageOnly creates a new manual layout, never a smoke layout.
[CmdletBinding()]
param(
    [switch] $SkipBuild,
    [switch] $StageOnly,
    [switch] $Demo,
    [switch] $DemoSmoke,
    [ValidateRange(1, 20)] [int] $Repeat = 1
)
$ErrorActionPreference = 'Stop'
if (@($Demo, $DemoSmoke, $StageOnly | Where-Object { $_ }).Count -gt 1 -or (($Demo -or $StageOnly) -and $Repeat -ne 1)) {
    throw 'Choose a demo, a staged layout, visual smoke tests or headless tests.'
}
$arch = $env:VSCMD_ARG_TGT_ARCH
if ($arch -notin 'arm64','x64' -or $arch -ne $env:VSCMD_ARG_HOST_ARCH) { throw 'Use a native ARM64 or x64 VS developer shell.' }
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$build = "$root\bin\$arch\Debug"
if (!$SkipBuild) {
    & MSBuild.exe "$root\OpenConsole.slnx" '/t:Conhost\Host_EXE;Terminal\Control\TerminalControl;Terminal\Tests\Control_UnitTests' `
        /p:Configuration=Debug "/p:Platform=$arch" "/p:PreferredToolArchitecture=$arch" /m:5 /p:CL_MPCount=6 `
        /p:GenerateAppxPackageOnBuild=false /verbosity:minimal /nodeReuse:false
    if ($LASTEXITCODE) { throw 'Failed to build the screen lab dependencies.' }
}
$folder = (New-Item -ItemType Directory -Path "$build\ScreenReplica-$([guid]::NewGuid().ToString('N'))").FullName
$keep = $false
Push-Location $folder
try {
    Write-Host "TS5 layout: $folder"
    Copy-Item "$build\UnitTests_Control\*.exe", "$build\UnitTests_Control\*.dll", "$build\OpenConsole.exe" .
    Copy-Item "$build\TerminalConnection\TerminalConnection.dll" Microsoft.Terminal.TerminalConnection.dll
    Copy-Item "$build\Microsoft.Terminal.Control\Microsoft.Terminal.Control.dll" .
    & cl.exe /nologo /utf-8 /W4 /WX /std:c++20 /EHsc /MT /O2 /DUNICODE /D_UNICODE "$PSScriptRoot\ScreenReplica\Viewer.cpp" /Fe:ScreenViewer.exe user32.lib gdi32.lib | Out-Host
    if ($LASTEXITCODE) { throw 'Failed to build the independent screen viewer.' }
    & cl.exe /nologo /utf-8 /W4 /WX /std:c++20 /EHsc /MT "$PSScriptRoot\HeadlessConptyClient.cpp" /Fe:HeadlessConptyClient.exe | Out-Host
    if ($LASTEXITCODE) { throw 'Failed to build the fixed ConPTY workload.' }
    Remove-Item .\Viewer.obj, .\HeadlessConptyClient.obj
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
        $report = & .\te.exe .\Control.Unit.Tests.dll "/name:$filter" /runIgnoredTests /logOutput:High
        $code = $LASTEXITCODE
        $report
        $missing = $expected | Where-Object { @($report -match "EndGroup: .*::$_ \[Passed\]").Count -ne 1 }
        if ($code -or $missing) {
            if (Test-Path .\client-error.txt) { Write-Warning (Get-Content -Raw .\client-error.txt) }
            throw "Screen run $i failed ($code) or missing: $($missing -join ', ')"
        }
    }
} finally {
    Pop-Location
    if (!$keep) {
        $owned = { Get-Process -Name ScreenViewer,HeadlessConptyClient,OpenConsole,te,te.processhost -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -and (Split-Path $_.Path) -eq $folder } }
        foreach ($p in (& $owned)) { $null = $p.WaitForExit(5000) }
        if (& $owned) { throw "Leaving active TS5 test layout: $folder" }
        Remove-Item -LiteralPath $folder -Recurse -Force
    }
}
