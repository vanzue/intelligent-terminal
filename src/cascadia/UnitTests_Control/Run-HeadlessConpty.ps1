# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Run from a native x64 or ARM64 Visual Studio developer shell after restore.
# This is an opt-in integration test, not an app deployment or a unit-test dependency.
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Debug',
    [ValidateRange(1, 100)]
    [int] $Repeat = 1,
    [switch] $SkipBuild
)

$ErrorActionPreference = 'Stop'
$platform = $env:VSCMD_ARG_TGT_ARCH
if ($platform -notin 'arm64', 'x64') {
    throw 'Use an ARM64 or x64 Visual Studio developer shell with cl.exe and MSBuild.exe.'
}
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$build = Join-Path $root "bin\$platform\$Configuration"
if (-not $SkipBuild) {
    & MSBuild.exe "$root\OpenConsole.slnx" '/t:Conhost\Host_EXE;Terminal\Tests\Control_UnitTests' /m `
        "/p:Configuration=$Configuration" "/p:Platform=$platform" /p:GenerateAppxPackageOnBuild=false /verbosity:minimal /nodeReuse:false
    if ($LASTEXITCODE) { throw 'Failed to build the terminal, host or test library.' }
}

# C++/WinRT resolves the namespace DLL beside the unpackaged test host.
# winconpty, in turn, selects the OpenConsole.exe beside that DLL.
$stage = New-Item -ItemType Directory -Path "$build\HeadlessConpty-$([guid]::NewGuid()) with spaces"
Push-Location $stage.FullName
try {
    Copy-Item "$build\UnitTests_Control\*.dll", "$build\UnitTests_Control\*.exe", "$build\OpenConsole.exe" .
    Copy-Item "$build\TerminalConnection\TerminalConnection.dll" Microsoft.Terminal.TerminalConnection.dll
    & cl.exe /nologo /EHsc /std:c++20 /W4 /WX /MT "$PSScriptRoot\HeadlessConptyClient.cpp" /Fe:HeadlessConptyClient.exe
    if ($LASTEXITCODE) { throw 'Failed to build the native client.' }
    for ($i = 1; $i -le $Repeat; $i++) {
        $report = & .\te.exe .\Control.Unit.Tests.dll '/name:*ControlCoreTests::NativeConpty*' /runIgnoredTests /logOutput:High
        $report
        $exitCode = $LASTEXITCODE
        $expected = 'RoundTrip', 'LaunchFailure', 'InvalidLaunch', 'FastExit', 'RootExit', 'StalledObserver', 'Cancel', 'DrainDeadline'
        $missing = $expected | Where-Object { -not ($report -match "NativeConpty$_ \[Passed\]") }
        if ($exitCode -or $missing) {
            if (Test-Path .\client-error.txt) { Write-Warning (Get-Content -Raw .\client-error.txt) }
            throw "Native ConPTY round trip $i failed or did not execute."
        }
    }
}
finally {
    Pop-Location
    Remove-Item -LiteralPath $stage.FullName -Recurse -Force
}
