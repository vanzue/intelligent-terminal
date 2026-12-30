# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Run from a native VS developer PowerShell. Never deploy or reuse a window.
# -Reflow implies -Rebind. -Mismatch makes only the final presentation
# one column too narrow, including after an acknowledged 80 x 25 reflow.
# Each lifecycle case owns its own two-window reflow and completion policy.
# -Interaction exercises fixed control events in both views; it never sends
# desktop keystrokes or clicks. Add -Reflow for an 80 x 25 destination.
# -Focus adds XAML focus, selection and TSF checks. Run it serially.
# -Manual launches and keeps one disposable B8 layout. -ManualSmoke drives a
# fresh copy using fixed test input, then removes it like the automated probes.
# -Background and -BackgroundSmoke are the B9 equivalents. Reopen the same
# printed executable to find the original owner, not a second staged layout.
# -PowerShell explicitly opts a fresh layout into real local PowerShell 7 sessions.
# -PowerShellSmoke is separate and runs only the built-in state/exit checks.
# -Workspace is U8: native tab commands, managed panes and live recovery.
# -WorkspaceSmoke drives only a new marked workspace using fixed test actions.
# Add -WorkspaceCycles 6..20 to repeat zero-window recovery on the same owner
# instead of the scenario matrix. 12+ includes two 120 s idle intervals.
# Add -PassiveViews with six cycles for a comparison without intermediate
# UIA enumeration. Each shell still has its original deadline.
# -SplitSmoke mounts one fixed pad beside the real guide and drives pane chrome.
# Add -Mismatch for rollback in a deliberately too-short tab. -StageOnly creates
# a fresh manual layout without opening it; reuse the printed executable.
# -SessionSmoke checks two-window snapshots, commands and per-tab events across
# hide, keep, restore and zero windows using fixed counters. No COM client or agent.
# Add -CloseAtLaunch to retire the independent client without waiting for output.
# -BackgroundSmoke -LifetimeOnly checks process/view identity without requiring
# a visible swap chain or submitting input, for occluded desktops.
[CmdletBinding()]
param(
    [switch] $SkipBuild,
    [switch] $StageOnly,
    [switch] $Mismatch,
    [switch] $Rebind,
    [switch] $Reflow,
    [switch] $Interaction,
    [switch] $Focus,
    [switch] $Manual,
    [switch] $ManualSmoke,
    [switch] $Background,
    [switch] $BackgroundSmoke,
    [switch] $SplitSmoke,
    [switch] $PowerShell,
    [switch] $PowerShellSmoke,
    [switch] $Workspace,
    [switch] $WorkspaceSmoke,
    [ValidateRange(0, 20)][int] $WorkspaceCycles = 0,
    [switch] $PassiveViews,
    [switch] $SessionSmoke,
    [switch] $CloseAtLaunch,
    [switch] $LifetimeOnly,
    [ValidateSet('CloseWindow', 'Exit', 'Retry')][string] $Lifecycle,
    [ValidateRange(1, 24)][int] $Repeat = 1
)

$ErrorActionPreference = 'Stop'
if ($CloseAtLaunch -and !$SessionSmoke) { throw 'Use -CloseAtLaunch only with -SessionSmoke.' }
if ($LifetimeOnly -and !$BackgroundSmoke) { throw 'Use -LifetimeOnly only with -BackgroundSmoke.' }
if ($PassiveViews -and $WorkspaceCycles -ne 6) { throw 'Use -PassiveViews only with -WorkspaceSmoke -WorkspaceCycles 6.' }
if ($WorkspaceCycles -and (!$WorkspaceSmoke -or $WorkspaceCycles -lt 6 -or $Repeat -ne 1)) {
    throw 'Use -WorkspaceCycles 6..20 only with -WorkspaceSmoke and a single owner.'
}
$workspaceLab = $Workspace -or $WorkspaceSmoke
$shellLab = $PowerShell -or $PowerShellSmoke -or $workspaceLab
$shelf = $Background -or $BackgroundSmoke -or $SplitSmoke -or $shellLab
$pad = $Manual -or $ManualSmoke -or $shelf
$handsOn = $Manual -or $Background -or $PowerShell -or $Workspace
if ($StageOnly -and !$handsOn) { throw 'Use -StageOnly with -Manual, -Background, -PowerShell or -Workspace.' }
if ($SessionSmoke -and ($pad -or $Focus -or $Interaction -or $Lifecycle -or $Reflow -or $Rebind -or $Mismatch)) {
    throw 'Run -SessionSmoke on its own portable layout.'
}
if ($pad -and ((@($Manual, $ManualSmoke, $Background, $BackgroundSmoke, $SplitSmoke, $PowerShell, $PowerShellSmoke, $Workspace, $WorkspaceSmoke | Where-Object { $_ }).Count -ne 1) -or
    $Focus -or $Interaction -or $Lifecycle -or $Reflow -or $Rebind -or ($Mismatch -and !$SplitSmoke) -or ($handsOn -and $Repeat -ne 1))) {
    throw 'Choose one manual or smoke workload. Only smoke modes support -Repeat.'
}
if ($shellLab) {
    $psHome7 = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'PowerShell\7'
    foreach ($required in 'pwsh.exe', 'Modules\PSReadLine\PSReadLine.psd1') {
        if (!(Test-Path -LiteralPath (Join-Path $psHome7 $required) -PathType Leaf)) { throw "Requires $psHome7\$required. No fallback shell." }
    }
}
if ($Focus) { $Interaction = $true }
if ($Interaction) {
    if ($Mismatch -or $Lifecycle) { throw '-Interaction needs two successful presentations; use it alone or with -Reflow.' }
    $Rebind = $true
}
if ($Lifecycle) {
    if ($Mismatch -or $Rebind -or $Reflow) { throw 'Run -Lifecycle separately from -Mismatch, -Rebind and -Reflow.' }
    $Reflow = $true
}
$platform = $env:VSCMD_ARG_TGT_ARCH
if ($platform -notin 'arm64', 'x64') { throw 'Use a native ARM64 or x64 Visual Studio developer shell.' }
$root = (Resolve-Path "$PSScriptRoot\..\..\..\..").Path
$bin = "$root\bin\$platform\Debug"
if (!$SkipBuild) {
    $options = @('/m:6', '/p:Configuration=Debug', "/p:Platform=$platform", "/p:PreferredToolArchitecture=$platform",
        '/p:GenerateAppxPackageOnBuild=false', '/verbosity:minimal', '/nodeReuse:false')
    & MSBuild.exe "$root\OpenConsole.slnx" '/t:Conhost\Host_EXE;Terminal\Window\WindowsTerminal' @options
    if ($LASTEXITCODE) { throw 'Base preview build failed.' }
    & MSBuild.exe "$root\OpenConsole.slnx" '/t:Terminal\TerminalApp' @options "/p:ForceImportAfterCppDefaultProps=$PSScriptRoot\ColdBind.props"
    if ($LASTEXITCODE) { throw 'Instrumented test build failed.' }
}

$exports = & dumpbin.exe /nologo /exports "$bin\ColdBind\TerminalApp\TerminalApp.dll"
if ($LASTEXITCODE -or !($exports -match '\bColdBindObservations\b')) { throw 'Missing observation block in the test host.' }

for ($i = 0; $i -lt $Repeat; ++$i) {
    $exe = & "$PSScriptRoot\New-HeadlessPreview.ps1" -SkipBuild
    $layout = Split-Path $exe
    if ($exe -notmatch '\\HeadlessPreview-[0-9a-f]{12}\\WindowsTerminal\.exe$' -or (Split-Path $layout) -ne $bin -or
        !(Test-Path "$layout\.headless-preview") -or !(Test-Path "$layout\.portable") -or (Test-Path "$layout\settings\state.json")) {
        throw 'Expected a newly created disposable layout.'
    }
    Write-Host "Cold bind $($i + 1): $layout"
    New-Item -ItemType File "$layout\.cold-bind-test" | Out-Null
    $keep = $false
    $verified = $false
    try {
        if ($SessionSmoke) { New-Item -ItemType File "$layout\.cold-bind-session-smoke" | Out-Null }
        if ($CloseAtLaunch) { New-Item -ItemType File "$layout\.cold-bind-startup-close" | Out-Null }
        if ($shelf) { New-Item -ItemType File "$layout\.cold-bind-background" | Out-Null }
        if ($BackgroundSmoke -or $SplitSmoke -or $PowerShellSmoke -or $WorkspaceSmoke) { New-Item -ItemType File "$layout\.cold-bind-background-smoke" | Out-Null }
        if ($workspaceLab) { New-Item -ItemType File "$layout\.cold-bind-workspace" | Out-Null }
        if ($shellLab) {
            New-Item -ItemType Directory "$layout\Workspace" | Out-Null
            New-Item -ItemType File "$layout\.cold-bind-powershell" | Out-Null
            if ($PowerShellSmoke -or $WorkspaceSmoke) {
                New-Item -ItemType Directory "$layout\Workspace\nested" | Out-Null
                New-Item -ItemType File "$layout\.cold-bind-powershell-smoke" | Out-Null
            }
        }
        if ($SplitSmoke) { New-Item -ItemType File "$layout\.cold-bind-split-smoke" | Out-Null }
        if ($Manual -or $ManualSmoke) { New-Item -ItemType File "$layout\.cold-bind-manual" | Out-Null }
        if ($ManualSmoke) { New-Item -ItemType File "$layout\.cold-bind-manual-smoke" | Out-Null }
        if ($Mismatch) { New-Item -ItemType File "$layout\.cold-bind-mismatch" | Out-Null }
        if ($Rebind -or $Reflow) { New-Item -ItemType File "$layout\.cold-bind-rebind" | Out-Null }
        if ($Reflow) { New-Item -ItemType File "$layout\.cold-bind-reflow" | Out-Null }
        if ($Lifecycle) { New-Item -ItemType File "$layout\.cold-bind-$($Lifecycle.ToLowerInvariant())" | Out-Null }
        if ($Interaction) { New-Item -ItemType File "$layout\.cold-bind-interaction" | Out-Null }
        if ($Focus) { New-Item -ItemType File "$layout\.cold-bind-focus" | Out-Null }
        foreach ($module in 'TerminalApp', 'Microsoft.Terminal.Control', 'TerminalConnection') {
            $source = "$bin\ColdBind\$module\$module.dll"
            $target = "$layout\$module.dll"
            if ((Get-FileHash $target).Hash -eq (Get-FileHash $source).Hash) { throw "Expected a distinct test DLL: $module" }
            Copy-Item $source $target -Force
        }
        Push-Location $layout
        try {
            if ($pad) {
                & cl.exe /nologo /utf-8 /EHsc /std:c++20 /W4 /WX /MT "$PSScriptRoot\ColdBindPad.cpp" /Fe:ColdBindPad.exe | Out-Host
                if ($LASTEXITCODE) { throw 'Failed to build the manual input pad.' }
                Remove-Item .\ColdBindPad.obj
            } elseif (!$SessionSmoke) {
                & cl.exe /nologo /EHsc /std:c++20 /W4 /WX /MT "$root\src\cascadia\UnitTests_Control\HeadlessConptyClient.cpp" /Fe:HeadlessConptyClient.exe
                if ($LASTEXITCODE) { throw 'Failed to build the fixed client.' }
            }
        } finally { Pop-Location }
        $settingsPath = "$layout\settings\settings.json"
        $config = Get-Content $settingsPath -Raw | ConvertFrom-Json -AsHashtable
        $config.initialCols = 130
        $config.initialRows = 45
        $config.profiles.list[0].padding = '0'
        $config.profiles.list[0].scrollbarState = 'hidden'
        $config.profiles.list[0].font = @{ face = 'Consolas'; size = 10 }
        if ($Interaction) { $config.profiles.list[0]['compatibility.input.forceVT'] = $true }
        if ($Focus -or $pad -or $SessionSmoke) { $config.copyOnSelect = $false }
        if ($SessionSmoke) {
            $null = $config.Remove('firstWindowPreference')
            $config.profiles.list[0].commandline = '"{0}\HeadlessCounter.exe" session' -f $layout
            $config.profiles.list[0].startingDirectory = $layout
            $config.profiles.list[0].shellIntegrationEnabled = $false
            $config.agentPanePrewarmEnabled = $false
            $config.sidebarSessionAutoDiscoveryEnabled = $false
        }
        if ($pad) {
            # Keep the ordinary profile a fixed, non-shell guide. A plain
            # workspace window uses a process-free landing surface instead.
            $null = $config.Remove('firstWindowPreference')
            $config.initialCols = if ($shelf) { 160 } else { 106 }
            $config.initialRows = if ($SplitSmoke -and $Mismatch) { 22 } elseif ($shelf) { 48 } else { 34 }
            if ($shelf) {
                # Leave room for both real pane headers, the guide and the 88x24 pad.
                $config.tabLayout = 'horizontal'
                $config.sidebarCollapsed = $true
            }
            if ($shellLab) {
                $config.agentPanePrewarmEnabled = $false
                $config.sidebarSessionAutoDiscoveryEnabled = $false
                $config.profiles.list[0].shellIntegrationEnabled = $false
                $config.profiles.list[0].historySize = 1024
            }
            if ($workspaceLab) {
                # A unique, layout-local presentation profile. No ordinary
                # command prompt GUID is repurposed as a managed shell.
                $config.defaultProfile = '{98f7b61c-3872-4ef1-9266-78748d4f0b68}'
                $config.profiles.list[0].guid = $config.defaultProfile
                $config.windowingBehavior = 'useNew'
                $config.newTabMenu = @(
                    @{ type = 'profile'; profile = $config.defaultProfile }
                    @{ type = 'separator' }
                    @{ type = 'action'; id = 'Terminal.SplitProfileRight' }
                    @{ type = 'action'; id = 'Terminal.SplitProfileDown' }
                    @{ type = 'action'; id = 'Terminal.SplitPaneLeft' }
                    @{ type = 'action'; id = 'Terminal.SplitPaneUp' }
                )
                if ($WorkspaceSmoke) {
                    $config.actions = @(@{ id='Workspace.TestLeft'; name='Left 35%'; command=@{action='splitPane'; split='left'; size=0.35} })
                    $config.newTabMenu += @{ type='action'; id='Workspace.TestLeft' }
                }
            }
            $config.profiles.list[0].name = if ($workspaceLab) { 'PowerShell 7 · 工作区 (15 分钟)' } elseif ($shellLab) { 'U5 · PowerShell 使用说明' } elseif ($shelf) { 'B9 · 后台终端' } else { 'B8 · 使用说明' }
            $guide = if ($shellLab) { 'powershell-guide' } elseif ($shelf) { 'background-guide' } else { 'guide' }
            $config.profiles.list[0].commandline = '"{0}\ColdBindPad.exe" {1}' -f $layout, $guide
            $config.profiles.list[0].startingDirectory = $layout
            $config.profiles.list[0].font.size = if ($shelf) { 9 } else { 11 }
        }
        $config | ConvertTo-Json -Depth 6 | Set-Content -Encoding utf8NoBOM $settingsPath
        if ($handsOn) {
            if (!$StageOnly) { Start-Process -FilePath $exe -WorkingDirectory $layout }
            $keep = $true
            if ($PowerShell -or $Workspace) {
                Write-Host "$(if ($Workspace) { 'U8 workspace' } else { 'U5' }): $exe"
                Write-Host 'This is a real local PowerShell. Reopen this exact executable to resume. Sessions have a 15-minute limit.'
            } elseif ($Background) {
                Write-Host "B9: $exe"
                Write-Host 'Reopen this exact file to resume. Stop all pads and close the windows before deleting this directory.'
            } else {
                Write-Host "B8: $exe"
                Write-Host 'Close all test windows before relaunching or deleting this portable directory.'
            }
            return $exe
        }
        & "$PSScriptRoot\Test-HeadlessPreview.ps1" -Executable $exe -ColdBind -LifetimeOnly:$LifetimeOnly -WorkspaceCycles $WorkspaceCycles -PassiveViews:$PassiveViews
        $verified = $true
    } catch {
        if (Test-Path "$layout\client-error.txt") { Write-Warning (Get-Content -Raw "$layout\client-error.txt") }
        throw
    } finally {
        if (!$keep -and (Test-Path "$layout\.cold-bind-test")) {
            # OpenConsole can finish just after the UI host. Wait only on
            # children of this disposable layout; never terminate them by name.
            $inUse = { Get-Process -Name WindowsTerminal, HeadlessConptyClient, HeadlessCounter, ColdBindPad, OpenConsole -ErrorAction SilentlyContinue |
                Where-Object { $_.Path -and (Split-Path -LiteralPath $_.Path) -eq $layout } }
            $cleanup = [Diagnostics.Stopwatch]::StartNew()
            foreach ($process in (& $inUse)) {
                $null = $process.WaitForExit([Math]::Max(0, 8000 - [int]$cleanup.ElapsedMilliseconds))
            }
            $remaining = @(& $inUse)
            if ($remaining.Count) {
                $message = "Leaving active test layout: $layout (PIDs: $($remaining.Id -join ', '))"
                if ($verified) { throw $message }
                Write-Warning $message
            } else {
                Remove-Item -LiteralPath $layout -Recurse -Force
            }
        }
    }
}
