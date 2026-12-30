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
    [switch] $Owner,
    [switch] $ReaderFailure,
    [switch] $Soak,
    [switch] $ReflowSoak,
    [switch] $ImageSoak,
    [switch] $SkipBuild
)

$ErrorActionPreference = 'Stop'
$platform = $env:VSCMD_ARG_TGT_ARCH
if ($platform -notin 'arm64', 'x64') {
    throw 'Use an ARM64 or x64 Visual Studio developer shell with cl.exe and MSBuild.exe.'
}
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$build = Join-Path $root "bin\$platform\$Configuration"
$modes = @($ReaderFailure, $Soak, $ReflowSoak, $ImageSoak | Where-Object { $_ })
if ($modes.Count -gt 1 -or ($modes.Count -and -not $Owner)) {
    throw 'Use -Owner with at most one of -ReaderFailure, -Soak, -ReflowSoak and -ImageSoak.'
}
$connection = 'TerminalConnection'
$testOptions = @('/runIgnoredTests')
$passes = 1
if ($Owner) {
    $target = 'Terminal\TerminalAppLib'
    $tests = 'HeadlessContentTests'
    $library = 'HeadlessContent.Tests.dll'
    $filter = '*HeadlessContentTests::*'
    $expected = 'OrdinaryContent', 'SessionSnapshotIdentity', 'OwnerRetainsFastExit', 'OwnerRejectsBeforeLaunch', 'OwnerClosesDuringOutput', 'OwnerRecordLimit',
        'OwnerAutomaticExpiry', 'OwnerPressureOrder', 'OwnerClosesDuringObserver', 'OwnerResourceStress', 'OwnerQuitBarrier', 'OwnerResizeReservations',
        'OwnerRecoveryAdmission', 'IconRegistrationFailure', 'OwnerSequenceBudget', 'OwnerPageBudget', 'OwnerImageBudget', 'OwnerRowBudget',
        'OwnerClaimCompetition', 'OwnerClaimRetention', 'OwnerClaimInvalidation', 'OwnerClaimLayout', 'OwnerSplitAnchorAndStaleClose',
        'WorkspaceSplitAdmission', 'WorkspaceLayoutValues', 'OwnerWorkspaceCommit', 'OwnerBoundPeerSplit', 'OwnerBoundExit', 'OwnerBoundResize'
    if ($ReaderFailure) {
        $connection = 'HeadlessReaderFailure'
        $expected = 'OwnerReaderFailure'
        $filter = "*HeadlessContentTests::$expected"
    } elseif ($Soak) {
        $expected = 'OwnerResourceSoak'
        $filter = "*HeadlessContentTests::$expected"
    } elseif ($ReflowSoak -or $ImageSoak) {
        # Unlike -Repeat, loop inside one test host so growth remains visible.
        $expected = if ($ImageSoak) { 'OwnerImageBudget' } else { 'OwnerResizeReservations' }
        $filter = "*HeadlessContentTests::$expected"
        $passes = 12
        $testOptions = @('/testMode:Loop', "/loopTest:$passes")
    } else {
        $testOptions = @()
    }
} else {
    $target = 'Terminal\Tests\Control_UnitTests'
    $tests = 'UnitTests_Control'
    $library = 'Control.Unit.Tests.dll'
    $filter = '*ControlCoreTests::NativeConpty*'
    $expected = 'ProjectedGrid', 'RoundTrip', 'LaunchFailure', 'InvalidLaunch', 'FastExit', 'StartupClose', 'RootExit', 'StalledObserver', 'Cancel', 'DrainDeadline' |
        ForEach-Object { "NativeConpty$_" }
}
if (-not $SkipBuild) {
    $options = @("/p:Configuration=$Configuration", "/p:Platform=$platform", "/p:PreferredToolArchitecture=$platform",
        '/p:GenerateAppxPackageOnBuild=false', '/verbosity:minimal', '/nodeReuse:false')
    & MSBuild.exe "$root\OpenConsole.slnx" "/t:Conhost\Host_EXE;Terminal\Control\TerminalControl;$target" /m @options
    if ($LASTEXITCODE) { throw 'Failed to build the terminal, host or test library.' }
    if ($Owner) {
        & MSBuild.exe "$root\src\cascadia\ut_app\HeadlessContent\HeadlessContent.Tests.vcxproj" "/p:SolutionDir=$root/" @options
        if ($LASTEXITCODE) { throw 'Failed to build the isolated ContentManager tests.' }
    }
    if ($ReaderFailure) {
        $props = "$root\src\cascadia\ut_app\HeadlessContent\ReaderFailure.props"
        & MSBuild.exe "$root\src\cascadia\TerminalConnection\TerminalConnection.vcxproj" @options `
            "/p:SolutionDir=$root/" /p:BuildProjectReferences=false "/p:ForceImportAfterCppDefaultProps=$props"
        if ($LASTEXITCODE) { throw 'Failed to build the isolated reader fault DLL.' }
    }
}

# C++/WinRT resolves the namespace DLL beside the unpackaged test host.
# winconpty, in turn, selects the OpenConsole.exe beside that DLL.
$stage = New-Item -ItemType Directory -Path "$build\HeadlessConpty-$([guid]::NewGuid()) with spaces"
Push-Location $stage.FullName
try {
    Copy-Item "$build\$tests\*.dll", "$build\$tests\*.exe", "$build\OpenConsole.exe" .
    Copy-Item "$build\$connection\TerminalConnection.dll" Microsoft.Terminal.TerminalConnection.dll
    Copy-Item "$build\Microsoft.Terminal.Control\Microsoft.Terminal.Control.dll" .
    & cl.exe /nologo /EHsc /std:c++20 /W4 /WX /MT "$PSScriptRoot\HeadlessConptyClient.cpp" /Fe:HeadlessConptyClient.exe
    if ($LASTEXITCODE) { throw 'Failed to build the native client.' }
    for ($i = 1; $i -le $Repeat; $i++) {
        $report = & .\te.exe ".\$library" "/name:$filter" @testOptions /logOutput:High
        $report
        $exitCode = $LASTEXITCODE
        $missing = $expected | Where-Object { @($report -match "EndGroup: .*::$_ \[Passed\]").Count -ne $passes }
        if ($exitCode -or $missing) {
            if (Test-Path .\client-error.txt) { Write-Warning (Get-Content -Raw .\client-error.txt) }
            throw "Native ConPTY run $i failed or did not execute. Missing passes: $($missing -join ', ')"
        }
    }
}
finally {
    Pop-Location
    Remove-Item -LiteralPath $stage.FullName -Recurse -Force
}
