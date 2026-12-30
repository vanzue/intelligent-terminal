# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# UIA and fixture-local barriers only. Use a fresh New-HeadlessPreview.ps1 layout; never drive an existing
# Terminal, inject global keystrokes or interact with the notification area.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Executable,
    [switch] $WaitForExpiry,
    [switch] $Recovery,
    [switch] $RecoverySoak,
    [switch] $Capacity,
    [switch] $LifetimeOnly,
    [ValidateRange(0, 20)][int] $WorkspaceCycles = 0,
    [switch] $PassiveViews,
    [switch] $ColdBind
)
$ErrorActionPreference = 'Stop'
if (($RecoverySoak -or $Capacity) -and ($Recovery -or $WaitForExpiry -or ($RecoverySoak -and $Capacity))) {
    throw 'Run -Capacity and -RecoverySoak separately on their own layouts.'
}
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$layout = Split-Path $Executable
if ($Executable -notmatch '\\HeadlessPreview-[0-9a-f]{12}\\WindowsTerminal\.exe$' -or
    !(Test-Path "$layout\.portable") -or !(Test-Path "$layout\.headless-preview") -or
    !(Test-Path "$layout\HeadlessCounter.exe")) { throw 'Expected a disposable portable preview layout.' }
if ($ColdBind -and ($Recovery -or $RecoverySoak -or $Capacity -or $WaitForExpiry -or !(Test-Path "$layout\.cold-bind-test"))) {
    throw 'Use Test-ColdBind.ps1 to stage a dedicated instrumented host.'
}
if ($LifetimeOnly -and (!$ColdBind -or !(Test-Path "$layout\.cold-bind-background-smoke"))) {
    throw 'Lifetime-only checks require the isolated B9 smoke layout.'
}
$shellLab = Test-Path -LiteralPath "$layout\.cold-bind-powershell"
$workspaceLab = Test-Path -LiteralPath "$layout\.cold-bind-workspace"
if ($workspaceLab -and !$shellLab) { throw 'A workspace requires the fixed PowerShell workload.' }
if ($PassiveViews -and $WorkspaceCycles -ne 6) { throw 'Passive sampling requires exactly six workspace cycles.' }
if ($WorkspaceCycles -and (!$workspaceLab -or $WorkspaceCycles -lt 6)) { throw 'Cycles require an isolated workspace smoke and 6..20 iterations.' }
if ($shellLab) {
    if (!$ColdBind -or $LifetimeOnly -or $WaitForExpiry -or !(Test-Path "$layout\.cold-bind-powershell-smoke") -or
        !(Test-Path "$layout\.cold-bind-background-smoke") -or !(Test-Path "$layout\.cold-bind-background") -or
        (Test-Path "$layout\.cold-bind-split-smoke") -or (Test-Path "$layout\settings\state.json")) {
        throw 'Only a fresh, dedicated PowerShell smoke layout can be driven.'
    }
    . "$PSScriptRoot\ColdBindShellSmoke.ps1"
    . "$PSScriptRoot\ColdBindConcurrentSmoke.ps1"
    if ($workspaceLab) {
        . "$PSScriptRoot\ColdBindWorkspaceSmoke.ps1"
        . "$PSScriptRoot\ColdBindActionsSmoke.ps1"
        if ($WorkspaceCycles) { . "$PSScriptRoot\ColdBindCycles.ps1" }
    }
}
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
if (!('PreviewWindows' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class PreviewWindows {
    private delegate bool Callback(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] private static extern bool EnumWindows(Callback callback, IntPtr p);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern int GetClassName(IntPtr h, StringBuilder name, int length);
    [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr process, uint flags);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern uint RegisterWindowMessage(string name);
    [DllImport("user32.dll")] private static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr wp, IntPtr lp, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] private static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [StructLayout(LayoutKind.Sequential)] private struct Rect { public int left, top, right, bottom; }
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr h, out Rect rect);
    [DllImport("user32.dll")] private static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int width, int height, uint flags);
    public static int Height(int owner, IntPtr h) {
        int pid;
        Rect r;
        if (Array.IndexOf(Hosts(owner), h) < 0 || IsIconic(h) || !GetWindowRect(h, out r) ||
            GetWindowThreadProcessId(h, out pid) == 0 || pid != owner) return 0;
        return r.bottom - r.top;
    }
    public static bool ResizeHost(int owner, IntPtr h, int dw, int dh) {
        int pid;
        Rect r;
        if (Array.IndexOf(Hosts(owner), h) < 0 || IsIconic(h) || !GetWindowRect(h, out r) ||
            GetWindowThreadProcessId(h, out pid) == 0 || pid != owner) return false;
        // No move, z-order change, activation or input. Only the owned test HWND.
        return SetWindowPos(h, IntPtr.Zero, 0, 0, r.right - r.left + dw, r.bottom - r.top + dh, 0x216);
    }
    public static bool CloseHost(int owner, IntPtr h) {
        int pid;
        return Array.IndexOf(Hosts(owner), h) >= 0 && GetWindowThreadProcessId(h, out pid) != 0 && pid == owner &&
               PostMessageW(h, 0x0010, IntPtr.Zero, IntPtr.Zero); // WM_CLOSE, never broadcast
    }
    [DllImport("user32.dll")] private static extern bool ShowWindowAsync(IntPtr h, int command);
    public static bool Restore(int owner) {
        var hosts = Hosts(owner);
        return hosts.Length == 1 && IsIconic(hosts[0]) && ShowWindowAsync(hosts[0], 4); // SW_SHOWNOACTIVATE
    }
    public static bool IsForeground(int owner) {
        int pid;
        return GetWindowThreadProcessId(GetForegroundWindow(), out pid) != 0 && pid == owner;
    }
    public static bool TaskbarCreated(int owner) {
        var msg = RegisterWindowMessage("TaskbarCreated");
        if (msg == 0) return false;
        bool sent = false;
        EnumWindows((h, unused) => {
            int pid;
            GetWindowThreadProcessId(h, out pid);
            if (pid != owner) return true;
            var name = new StringBuilder(128);
            GetClassName(h, name, name.Capacity);
            if (!name.ToString().StartsWith("Windows Terminal Dev ", StringComparison.Ordinal)) return true;
            IntPtr result;
            sent = SendMessageTimeout(h, msg, IntPtr.Zero, IntPtr.Zero, 0x22, 5000, out result) != IntPtr.Zero;
            return false;
        }, IntPtr.Zero);
        return sent;
    }
    public static IntPtr[] Hosts(int owner) {
        var result = new List<IntPtr>();
        EnumWindows((h, unused) => {
            int pid;
            GetWindowThreadProcessId(h, out pid);
            if (pid == owner) {
                var name = new StringBuilder(128);
                GetClassName(h, name, name.Capacity);
                if (name.ToString() == "CASCADIA_HOSTING_WINDOW_CLASS") result.Add(h);
            }
            return true;
        }, IntPtr.Zero);
        return result.ToArray();
    }
}
'@
}

function Assert-Owner {
    if ($owner.HasExited) { throw "Preview exited unexpectedly with $($owner.ExitCode)." }
    $live = Get-Process -Id $owner.Id
    if ($live.Path -ne $Executable -or $live.StartTime -ne $owner.StartTime) {
        throw "Preview ownership changed: expected $Executable ($($owner.Id), $($owner.StartTime.Ticks)); found $($live.Path) ($($live.StartTime.Ticks))."
    }
}
function Wait-Preview([string]$Reason, [scriptblock]$Condition) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        Assert-Owner
        try {
            $result = & $Condition
            if ($result) { return $result }
        } catch [Windows.Automation.ElementNotAvailableException] { }
        Start-Sleep -Milliseconds 150
    } while ($watch.Elapsed.TotalSeconds -lt 25)
    throw "Timed out waiting for $Reason (owner $($owner.Id))."
}
function Find-Preview([string]$Id, [switch]$Name, [IntPtr]$Window = [IntPtr]::Zero) {
    Assert-Owner
    $hosts = [PreviewWindows]::Hosts($owner.Id)
    if ($Window -ne [IntPtr]::Zero) {
        if (!$ColdBind -or $hosts.Count -gt 2 -or $Window -notin $hosts) { throw 'Wrong cold-bind window.' }
    } else {
        if ($hosts.Count -gt 1) { throw 'Unexpected extra Terminal window.' }
        if (!$hosts.Count) { return }
        $Window = $hosts[0]
    }
    $root = [Windows.Automation.AutomationElement]::FromHandle($Window)
    if (!$root -or $root.Current.ProcessId -ne $owner.Id) { return }
    $property = if ($Name) { [Windows.Automation.AutomationElement]::NameProperty } else { [Windows.Automation.AutomationElement]::AutomationIdProperty }
    $condition = [Windows.Automation.PropertyCondition]::new($property, $Id)
    $found = $root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
    if ($found -and $found.Current.ProcessId -eq $owner.Id -and !$found.Current.IsOffscreen) { $found }
}
function Invoke-Preview([string]$Id, [switch]$Name, [IntPtr]$Window = [IntPtr]::Zero) {
    $control = Wait-Preview $Id { Find-Preview $Id -Name:$Name -Window $Window }
    Assert-Owner
    $control.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}
function Get-Counter([string]$Except, [switch]$All) {
    $owner.Refresh()
    $hwnds = [PreviewWindows]::Hosts($owner.Id)
    if ($hwnds.Count -ne 1) { return }
    $root = [Windows.Automation.AutomationElement]::FromHandle($hwnds[0])
    if (!$root -or $root.Current.ProcessId -ne $owner.Id) { return }
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::Text)
    foreach ($text in $root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition)) {
        $id = $text.Current.AutomationId
        if ($id -like 'HeadlessSession-*' -and $id -ne "HeadlessSession-$Except" -and $text.Current.Name -match '(Running|Finished).*Counter (\d+)\s+PID (\d+)') {
            [pscustomobject]@{ Session = $id.Substring('HeadlessSession-'.Length); State = $Matches[1]; Count = [int]$Matches[2]; Root = [int]$Matches[3] }
            if (!$All) { return }
        }
    }
}
function Start-Counter([switch]$Brief, [string]$Except) {
    if ($Brief) { Invoke-Preview 'HeadlessBrief' } else { Invoke-Preview 'HeadlessStart' }
    $sample = Wait-Preview 'a parsed live counter row' { Get-Counter -Except $Except }
    if ($sample.State -ne 'Running') { throw 'Expected a newly running counter.' }
    $process = Get-Process -Id $sample.Root
    if ($process.Path -ne "$layout\HeadlessCounter.exe" -or [guid]$sample.Session -eq [guid]::Empty) { throw 'Unexpected terminal identity.' }
    Write-Host "Owner $($owner.Id), session $($sample.Session), PID $($sample.Root), counter $($sample.Count)"
    return $sample
}

function Deny-PreviewReopen {
    Assert-Owner
    # A real, temporary sharing violation on this disposable image only. Never
    # rename an executable, change permissions or stop the desktop shell.
    $file = [IO.File]::Open($Executable, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::None)
    try {
        try {
            $probe = [IO.File]::OpenRead($Executable)
            $probe.Dispose()
            throw 'The image was still readable.'
        } catch [IO.IOException] {
            if (($_.Exception.HResult -band 0xffff) -ne 32) { throw }
        }
        # Verify the actual activation boundary as well as ordinary file I/O.
        # Avoid shell error dialogs and never pass a command to the launcher.
        $info = [Diagnostics.ProcessStartInfo]::new($Executable)
        $info.UseShellExecute = $false
        $info.WorkingDirectory = $layout
        try {
            $unexpected = [Diagnostics.Process]::Start($info)
            $null = $unexpected.WaitForExit(15000)
            throw 'The launcher could still start while the image was locked.'
        } catch [ComponentModel.Win32Exception] {
            if ($_.Exception.NativeErrorCode -ne 32) { throw }
        }
        return $file
    } catch { $file.Dispose(); throw }
}
function Test-Recovery([bool]$Repair) {
    Wait-Preview 'the normal preview' { Find-Preview 'HeadlessStart' } | Out-Null
    $denied = Deny-PreviewReopen
    try {
        Wait-Preview 'both launch buttons disabled during recovery loss' {
            $start = Find-Preview 'HeadlessStart'
            $brief = Find-Preview 'HeadlessBrief'
            $status = Find-Preview 'HeadlessStatus'
            $start -and $brief -and !$start.Current.IsEnabled -and !$brief.Current.IsEnabled -and $status.Current.Name -match 'Recovery unavailable'
        } | Out-Null
        if (Get-Counter) { throw 'Unexpected work while recovery was unavailable.' }
    } finally { $denied.Dispose() }
    Wait-Preview 'admission after recovery' { (Find-Preview 'HeadlessStart').Current.IsEnabled } | Out-Null
    $before = Start-Counter
    $child = Get-Process -Id $before.Root
    $denied = $null
    try {
        # Exercise both orders: lose the route with a live page or lose it
        # after the final host has gone. Neither case can create a new shell.
        if ($Repair) {
            $short = Start-Counter -Brief -Except $before.Session
            $shortProcess = Get-Process -Id $short.Root
            $denied = Deny-PreviewReopen
            Wait-Preview 'disabled admission with live work' {
                $start = Find-Preview 'HeadlessStart'
                $start -and !$start.Current.IsEnabled -and (Find-Preview "HeadlessClose-$($before.Session)")
            } | Out-Null
        }
        Assert-Owner
        $owner.Refresh()
        if (!$owner.CloseMainWindow()) { throw 'Could not close last window.' }
        if (!$Repair) {
            Wait-Preview 'zero hosts before loss' { [PreviewWindows]::Hosts($owner.Id).Count -eq 0 } | Out-Null
            $denied = Deny-PreviewReopen
        }
        if (![PreviewWindows]::TaskbarCreated($owner.Id)) { throw 'Could not notify the owned handoff window.' }
        Wait-Preview 'management-only fallback' { Find-Preview 'HeadlessRecovery' } | Out-Null
        if ([PreviewWindows]::IsForeground($owner.Id)) { throw 'Fallback stole foreground.' }
        if ((Find-Preview 'HeadlessStart') -or (Find-Preview 'HeadlessBrief')) { throw 'Fallback admitted launches.' }
        $root = [Windows.Automation.AutomationElement]::FromHandle([PreviewWindows]::Hosts($owner.Id)[0])
        $term = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, 'TermControl')
        if ($root.FindFirst([Windows.Automation.TreeScope]::Descendants, $term)) { throw 'Recovery created a terminal view.' }
        $active = Wait-Preview 'an advancing counter in fallback' {
            $row = if ($Repair) { Get-Counter -Except $short.Session } else { Get-Counter }
            if ($row -and $row.Count -gt $before.Count) { $row }
        }
        if ($child.HasExited -or $active.Root -ne $before.Root -or $active.Session -ne $before.Session) { throw 'Recovery retargeted the worker.' }
        Write-Host "Recovery owner $($owner.Id), same session and PID, counter $($active.Count)"
        if ($Repair) {
            if (!$shortProcess.WaitForExit(20000) -or $shortProcess.ExitCode) { throw 'Brief counter failed during recovery.' }
            $finished = Wait-Preview 'final screen during recovery' {
                $row = Get-Counter -Except $before.Session
                if ($row -and $row.State -eq 'Finished') { $row }
            }
            if ($finished.Root -ne $short.Root -or $finished.Session -ne $short.Session -or $finished.Count -ne 10) { throw 'Wrong final screen during recovery.' }
            Invoke-Preview "HeadlessClose-$($short.Session)"
            Wait-Preview 'only the chosen final record removed' { !(Find-Preview "HeadlessClose-$($short.Session)") -and (Find-Preview "HeadlessClose-$($before.Session)") } | Out-Null
            Write-Host 'Recovery retained counter 10 and closed only that finished row.'
        } else {
            $owner.Refresh()
            if (!$owner.CloseMainWindow()) { throw 'Recovery window could not be minimized.' }
            Wait-Preview 'X minimizes without disposing recovery' {
                $handles = [PreviewWindows]::Hosts($owner.Id)
                $handles.Count -eq 1 -and [PreviewWindows]::IsIconic($handles[0])
            } | Out-Null
            if ($child.HasExited -or ![PreviewWindows]::Restore($owner.Id)) { throw 'Lost minimized recovery surface.' }
            Invoke-Preview "HeadlessClose-$($before.Session)"
            if (!$child.WaitForExit(10000) -or !$owner.WaitForExit(15000)) { throw 'Fallback close did not release the owner.' }
        }
    } finally { if ($denied) { $denied.Dispose() } }
    if ($Repair) {
        Wait-Preview 'return to zero hosts on repair' { [PreviewWindows]::Hosts($owner.Id).Count -eq 0 } | Out-Null
        $handoff = Start-Process $Executable -WorkingDirectory $layout -PassThru
        if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Handoff failed after repair.' }
        $after = Wait-Preview 'normal preview after repair' { Get-Counter }
        if ($child.HasExited -or $after.Root -ne $before.Root -or $after.Session -ne $before.Session) { throw 'Repair replaced the terminal.' }
        Wait-Preview 'admission after handoff' { (Find-Preview 'HeadlessStart').Current.IsEnabled } | Out-Null
        Invoke-Preview "HeadlessClose-$($before.Session)"
        if (!$child.WaitForExit(10000) -or !$owner.CloseMainWindow()) { throw 'Close after repair failed.' }
    }
}

function Measure-Recovery([string]$Phase) {
    Assert-Owner
    if ([PreviewWindows]::Hosts($owner.Id).Count) { throw 'A normal or recovery HWND survived repair.' }
    $owner.Refresh()
    $sample = [pscustomobject]@{
        Handles = $owner.HandleCount
        Threads = $owner.Threads.Count
        PrivateBytes = $owner.PrivateMemorySize64
        UserObjects = [PreviewWindows]::GetGuiResources($owner.Handle, 1)
        GdiObjects = [PreviewWindows]::GetGuiResources($owner.Handle, 0)
    }
    if (!$sample.UserObjects -or !$sample.GdiObjects) { throw 'Missing GUI resource counters.' }
    Write-Host "RecoveryResources phase=$Phase handles=$($sample.Handles) threads=$($sample.Threads) private=$($sample.PrivateBytes) user=$($sample.UserObjects) gdi=$($sample.GdiObjects)"
    return $sample
}

function Test-RecoverySoak {
    $before = Start-Counter
    $child = Get-Process -Id $before.Root
    Assert-Owner
    $owner.Refresh()
    if (!$owner.CloseMainWindow()) { throw 'Could not close the first window.' }
    Wait-Preview 'zero hosts before cycling' { [PreviewWindows]::Hosts($owner.Id).Count -eq 0 } | Out-Null
    # Avoid holding AutomationElements across cycles. Check the exact session
    # before and after, and use only the owner's window handles in between.
    foreach ($cycle in 1..24) {
        $denied = Deny-PreviewReopen
        try {
            Wait-Preview 'one fallback host' { [PreviewWindows]::Hosts($owner.Id).Count -eq 1 } | Out-Null
            if ($child.HasExited -or [PreviewWindows]::IsForeground($owner.Id)) { throw 'Lost worker or unexpected activation.' }
        } finally { $denied.Dispose() }
        Wait-Preview 'no remaining host after repair' { [PreviewWindows]::Hosts($owner.Id).Count -eq 0 } | Out-Null
        if ($cycle -eq 4) {
            # Compare like-for-like idle windows, not cold startup with a
            # newly torn down XAML island. Never trim the target's pools.
            Start-Sleep -Seconds 120
            $warm = Measure-Recovery 'warm120'
        } elseif ($cycle -in 8,16,24) {
            $null = Measure-Recovery "release$cycle"
        }
    }
    Start-Sleep -Seconds 120
    $final = Measure-Recovery 'final120'
    $handoff = Start-Process $Executable -WorkingDirectory $layout -PassThru
    if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Reopening failed after cycling.' }
    $after = Wait-Preview 'original advancing counter after cycling' { Get-Counter }
    if ($child.HasExited -or $after.Root -ne $before.Root -or $after.Session -ne $before.Session -or $after.Count -le $before.Count) {
        throw 'The original worker did not survive the recovery cycles.'
    }
    Invoke-Preview "HeadlessClose-$($before.Session)"
    if (!$child.WaitForExit(10000) -or !$owner.CloseMainWindow() -or !$owner.WaitForExit(15000) -or $owner.ExitCode) {
        throw 'Failed to release the recovered worker and window.'
    }
    # Always exercise normal handoff and shutdown before reporting a resource
    # failure. One leaked handle per extra island would exceed the allowance.
    if ($final.Handles -gt $warm.Handles + 16 -or $final.UserObjects -gt $warm.UserObjects + 8 -or
        $final.GdiObjects -gt $warm.GdiObjects + 8 -or $final.PrivateBytes -gt $warm.PrivateBytes + 16MB) {
        throw "Excessive retained resources after matched idle windows: handles=$($final.Handles - $warm.Handles), user=$($final.UserObjects - $warm.UserObjects), gdi=$($final.GdiObjects - $warm.GdiObjects), private=$($final.PrivateBytes - $warm.PrivateBytes)."
    }
}

function Test-Capacity {
    # Only the fixed native clients in this fresh layout. Keep their process
    # handles across handoffs; neither PID reuse nor a replacement is progress.
    $workers = @{}
    foreach ($count in 1, 8, 16) {
        while ($workers.Count -lt $count) {
            Invoke-Preview 'HeadlessStart'
            $new = Wait-Preview 'one new running counter' {
                Get-Counter -All | Where-Object { !$workers.ContainsKey($_.Session) -and $_.State -eq 'Running' }
            }
            if (@($new).Count -ne 1 -or [guid]$new.Session -eq [guid]::Empty) { throw 'Unexpected new session identity.' }
            $client = Get-Process -Id $new.Root
            if ($client.Path -ne "$layout\HeadlessCounter.exe" -or $client.StartTime -lt $owner.StartTime -or
                $workers.Values.Id -contains $client.Id) { throw 'Unexpected counter process.' }
            $workers[$new.Session] = $client
        }
        if ($count -eq 16) {
            Invoke-Preview 'HeadlessStart'
            Wait-Preview 'record quota refusal' {
                (Find-Preview 'HeadlessStatus').Current.Name -match '0x80070718'
            } | Out-Null
        }
        $before = @{}
        foreach ($row in Get-Counter -All) { $before[$row.Session] = $row.Count }
        if ($before.Count -ne $count) { throw 'Incomplete list before last close.' }
        Assert-Owner
        if (!$owner.CloseMainWindow()) { throw 'Failed to close the last host.' }
        Wait-Preview 'zero windows and one OpenConsole per client' {
            ![PreviewWindows]::Hosts($owner.Id).Count -and
                @(Get-Process OpenConsole -ErrorAction SilentlyContinue | Where-Object Path -eq "$layout\OpenConsole.exe").Count -eq $count
        } | Out-Null
        for ($sample = 1; $sample -le 5; $sample++) {
            Start-Sleep -Seconds 1
            Assert-Owner
            if ([PreviewWindows]::Hosts($owner.Id).Count) { throw 'Unexpected window during capacity sampling.' }
            $processes = @(Get-Process WindowsTerminal, OpenConsole, HeadlessCounter -ErrorAction SilentlyContinue |
                Where-Object { $_.Path -in $Executable, "$layout\OpenConsole.exe", "$layout\HeadlessCounter.exe" })
            if ($processes.Count -ne 1 + 2 * $count -or @($processes | Where-Object Name -eq 'OpenConsole').Count -ne $count) {
                throw 'Unexpected process population in disposable layout.'
            }
            $private = $workingSet = $handles = $threads = 0L
            foreach ($proc in $processes) {
                $private += $proc.PrivateMemorySize64
                $workingSet += $proc.WorkingSet64
                $handles += $proc.HandleCount
                $threads += $proc.Threads.Count
            }
            Write-Host "PreviewCapacity clients=$count sample=$sample processes=$($processes.Count) private=$private workingSet=$workingSet handles=$handles threads=$threads"
        }
        $handoff = Start-Process $Executable -WorkingDirectory $layout -PassThru
        if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Capacity handoff failed.' }
        Wait-Preview 'all original clients advancing' {
            $rows = @(Get-Counter -All)
            if ($rows.Count -ne $count -or @($rows.Session | Sort-Object -Unique).Count -ne $count) { return $false }
            foreach ($row in $rows) {
                $client = $workers[$row.Session]
                if (!$client -or $client.HasExited -or $client.Id -ne $row.Root -or $row.State -ne 'Running' -or
                    $row.Count -le $before[$row.Session]) { return $false }
            }
            return $true
        } | Out-Null
    }
    Invoke-Preview 'HeadlessQuit'
    Invoke-Preview 'Stop all and quit' -Name
    foreach ($client in $workers.Values) {
        if (!$client.WaitForExit(15000)) { throw 'Counter survived confirmed Quit.' }
    }
}

function Read-ColdFrame([IntPtr]$Window, [bool]$Returning, [long]$Binding = 0, [switch]$Receipt, [switch]$Selection) {
    $prefix = if ($Selection) { 'SELECTED ' } elseif ($Receipt) { 'RECEIVED ' } else { 'FRAME ' }
    $frame = Wait-Preview "$prefix(binding $Binding)" {
        $text = (Find-Preview 'ColdResult' -Window $Window).Current.Name
        if ($text -like 'FAIL*' -or $text -like 'PASS*') { throw $text }
        if ($text -and $text.StartsWith($prefix) -and (!$Binding -or $text.Contains(" binding=$Binding "))) { $text }
    }
    Write-Host $frame
    $terminal = Wait-Preview 'visible terminal control in the selected tab' { Find-Preview 'ColdTerminal' -Window $Window }
    if ($terminal.Current.ClassName -ne 'TermControl') { throw 'Expected the real terminal automation peer.' }
    $pattern = $terminal.GetCurrentPattern([Windows.Automation.TextPattern]::Pattern)
    $text = $pattern.DocumentRange.GetText(4096)
    $wrapped = $Returning -and (Test-Path "$layout\.cold-bind-reflow")
    if (!$text.Contains('ABxyE') -or $text.Contains('NEW42') -ne $Returning -or $text.Contains('WRAP5') -ne $wrapped) {
        throw 'Unexpected UIA text at the silent barrier.'
    }
    if (Test-Path "$layout\.cold-bind-interaction") {
        $ackA = $Returning -or $Receipt
        $ackB = $Returning -and $Receipt
        $inputs = if ($ackB) { 10 } elseif ($ackA) { 5 } else { 0 }
        $gains = 0
        if (Test-Path "$layout\.cold-bind-focus") {
            $restored = [int]$Returning
            $reports = 4 * $restored + $(if ($Selection) { 1 } elseif ($Receipt) { 3 } else { 0 })
            $gains = [math]::Ceiling($reports / 2)
            $inputs = 6 * ([int]$ackA + [int]$ackB) + $reports
            if (!$frame.Contains(" reports=$reports restored=$restored ")) { throw "Unexpected focus sequence: $frame" }
            if ($Selection) {
                $expected = if ($wrapped) { 'WRAP5' } elseif ($Returning) { 'NEW42' } else { 'ABxyE' }
                $ranges = $pattern.GetSelection()
                if ($ranges.Count -ne 1 -or $ranges[0].GetText(16) -cne $expected) { throw "Expected one selected marker: $expected" }
                Write-Host "UIA selection: $expected"
            }
        }
        if ($text.Contains('ACK-A') -ne $ackA -or $text.Contains('ACK-B') -ne $ackB -or !$frame.Contains(" input=$inputs focus=$gains ")) {
            throw "Unexpected input count or native receipt: $frame"
        }
        Write-Host "Visible native receipts: ACK-A=$ackA ACK-B=$ackB"
    }
    $cursor = if ($wrapped) { '9,6' } elseif ($Returning) { '9,3' } else { '8,2' }
    if (!$frame.EndsWith("glyphs=1F ink=3E cursor=$cursor")) { throw "Wrong first-frame glyphs, pixels or cursor: $frame" }
    Write-Host "Visible TermControl UIA marker ABxyE; NEW42=$Returning WRAP5=$wrapped while the client is parked."
    return $frame
}

function Confirm-FocusSample([guid]$Session, [long]$Binding, [ValidateSet('selection','receipt')][string]$Phase) {
    # Invoking the release button here would itself disturb the focus under test.
    Assert-Owner
    $sample = [Threading.EventWaitHandle]::OpenExisting("Local\WT.ColdBind.$($Session.ToString('B')).$Binding.$Phase")
    try {
        if (!$sample.Set()) { throw "Could not acknowledge $Phase." }
    } finally { $sample.Dispose() }
}

function Confirm-ColdInteraction([IntPtr]$Window, [bool]$Returning, [long]$Binding, $Client, [string]$Session) {
    Invoke-Preview 'ColdRelease' -Window $Window
    $focusTest = Test-Path "$layout\.cold-bind-focus"
    if ($focusTest) {
        $selection = Read-ColdFrame $Window $Returning $Binding -Selection
        if ($Client.HasExited -or !$selection.Contains("pid=$($Client.Id) id=$Session ")) { throw "Wrong client for selection: $selection" }
        Confirm-FocusSample $Session $Binding 'selection'
    }
    $receipt = Read-ColdFrame $Window $Returning $Binding -Receipt
    if ($Client.HasExited -or !$receipt.Contains("pid=$($Client.Id) id=$Session ")) { throw "Wrong client for receipt: $receipt" }
    if ($focusTest) { Confirm-FocusSample $Session $Binding 'receipt' }
}

function Test-InterruptedResize([IntPtr]$First, [IntPtr]$Second, [bool]$CloseWindow, $Client, [string]$Session, [long]$Binding) {
    $remaining = $Second
    if ($CloseWindow) {
        $paused = Wait-Preview 'B in the unlocked resize handoff' {
            $text = (Find-Preview 'ColdResult' -Window $Second).Current.Name
            if ($text -match '^(FAIL|FRAME|PASS)') { throw $text }
            if ($text -like 'RESIZING *') { $text }
        }
        if ($Client.HasExited -or !$paused.Contains("pid=$($Client.Id) id=$Session ") -or !$paused.Contains(" binding=$Binding ") -or
            (Find-Preview 'ColdTerminal' -Window $Second)) { throw "Unexpected resize destination: $paused" }
        Assert-Owner
        if (![PreviewWindows]::CloseHost($owner.Id, $Second)) { throw 'Could not close the pending destination.' }
        $remaining = $First
    }
    $result = Wait-Preview 'withdrawn resize and released reservation' {
        $text = (Find-Preview 'ColdResult' -Window $remaining).Current.Name
        if ($text -match '^(FAIL|FRAME)') { throw $text }
        if ($text -like 'PASS *') { $text }
    }
    Write-Host $result
    $prefix = if ($CloseWindow) { 'PASS window closed ' } else { 'PASS exit incomplete ' }
    if (!$result.StartsWith($prefix) -or !$result.Contains("pid=$($Client.Id) id=$Session ") -or
        !$result.Contains(" binding=$Binding start=1 grid=1 resize=2 input=0 focus=0 tabs=4 views=1 ") -or
        !$result.Contains('engines=1 retired=1 retries=0 layout=8000000A panel=8000000A present=8000000A ') -or
        !$Client.WaitForExit(5000) -or (!$CloseWindow -and $Client.ExitCode) -or (Find-Preview 'ColdTerminal' -Window $remaining)) {
        throw "Unexpected interrupted resize result: $result"
    }
    Assert-Owner
    if (!$CloseWindow -and ![PreviewWindows]::CloseHost($owner.Id, $First)) { throw 'Could not close A after client exit.' }
    Wait-Preview 'the one surviving test window' {
        $hosts = [PreviewWindows]::Hosts($owner.Id)
        $hosts.Count -eq 1 -and $hosts[0] -eq $remaining
    } | Out-Null
    if (![PreviewWindows]::CloseHost($owner.Id, $remaining)) { throw 'Could not close the surviving test window.' }
}

function Wait-Pad([IntPtr]$Window, [string]$State, [int]$After = -1) {
    Wait-Preview "B8 $State" {
        $status = (Find-Preview 'B8Status' -Window $Window).Current.Name
        if (!$status) { return }
        if ($status -match '失败|实验停止|未完全释放|未就绪') { throw $status }
        if (!$status.Contains($State)) { return }
        if ($State -eq '已结束') { return $status }
        if ($status -match 'PID (\d+)\s+T\+(\d+)s' -and [int]$Matches[2] -gt $After) {
            [pscustomobject]@{ Client = [int]$Matches[1]; Tick = [int]$Matches[2] }
        }
    }
}

function Invoke-PadAction([IntPtr]$Window, [string]$Id) {
    # A generation change can replace a row under the same automation ID.
    # Invoke the enabled element itself, never a second lookup or a retry.
    $target = Wait-Preview "enabled $Id in $Window" {
        $element = if ($workspaceLab -and $Id -eq 'U6Sessions') { Get-WorkspaceButton $Window } else { Find-Preview $Id -Window $Window }
        if ($element -and $element.Current.IsEnabled) { $element }
    }
    Assert-Owner
    try {
        $target.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    } catch {
        throw "Invoke $Id on $Window (owner $($owner.Id), $scenario) failed: $($_.Exception.Message)"
    }
}

function Assert-PadText([IntPtr]$Window, [string]$Expected) {
    Write-Host "B8 checking fixed prompt $Expected in $Window"
    Wait-Preview "the fixed prompt $Expected in $Window" {
        $status = (Find-Preview 'B8Status' -Window $Window).Current.Name
        if ($status -match '失败|实验停止|未完全释放|未就绪|已结束') { throw $status }
        $element = Find-Preview 'B8Pad' -Window $Window
        if (!$element -or $element.Current.ClassName -ne 'TermControl') { return }
        $pattern = $element.GetCurrentPattern([Windows.Automation.TextPattern]::Pattern)
        $pattern.DocumentRange.GetText(4096).Contains($Expected)
    } | Out-Null
}

function Test-ManualPad([string]$Scenario) {
    if (!(Test-Path "$layout\.cold-bind-manual-smoke") -or !(Test-Path "$layout\ColdBindPad.exe")) { throw 'Not a B8 smoke layout.' }
    $first = Wait-Preview 'window A' {
        $hosts = [PreviewWindows]::Hosts($owner.Id)
        if ($hosts.Count -eq 1) { $hosts[0] }
    }
    $initial = Wait-Pad $first '已连接'
    $client = Get-Process -Id $initial.Client
    if ($client.Path -ne "$layout\ColdBindPad.exe" -or $client.StartTime -lt $owner.StartTime) { throw 'Unexpected B8 client.' }
    Assert-PadText $first '1  >'
    if ($Scenario -eq 'PadCloseAttached') {
        Assert-Owner
        if (![PreviewWindows]::CloseHost($owner.Id, $first) -or !$client.WaitForExit(15000)) { throw 'Closing the attached window left the pad running.' }
        return
    }
    Invoke-PadAction $first 'B8Sample'
    Assert-PadText $first '1  > 中文'
    Invoke-PadAction $first 'B8Detach'
    $before = Wait-Pad $first '已解绑'
    $after = Wait-Pad $first '已解绑' $before.Tick
    if ($client.HasExited -or $after.Client -ne $client.Id -or (Find-Preview 'B8Pad' -Window $first)) { throw 'Client or view changed while detached.' }
    Write-Host "B8 detached PID $($client.Id), heartbeat $($before.Tick) -> $($after.Tick)"
    if ($Scenario -eq 'PadCloseDetached') {
        Assert-Owner
        if (![PreviewWindows]::CloseHost($owner.Id, $first) -or !$client.WaitForExit(15000)) { throw 'Closing the last detached window left the pad running.' }
        return
    }
    Invoke-PadAction $first 'B8New'
    $second = Wait-Preview 'window B' {
        $hosts = [PreviewWindows]::Hosts($owner.Id)
        if ($hosts.Count -eq 2 -and $first -in $hosts) { $hosts | Where-Object { $_ -ne $first } }
    }
    $moved = Wait-Pad $second '已连接'
    if ($client.HasExited -or $moved.Client -ne $client.Id -or (Find-Preview 'B8Pad' -Window $first)) { throw 'Window B did not get the same client exclusively.' }
    Assert-PadText $second '1  > 中文'
    Invoke-PadAction $second 'B8Sample'
    Assert-PadText $second '1  > 中文中文'
    Invoke-PadAction $second 'B8Detach'
    $null = Wait-Pad $second '已解绑'
    Invoke-PadAction $first 'B8Here'
    $returned = Wait-Pad $first '已连接'
    if ($client.HasExited -or $returned.Client -ne $client.Id -or (Find-Preview 'B8Pad' -Window $second)) { throw 'Failed to return to A.' }
    Assert-PadText $first '1  > 中文中文'
    Assert-Owner
    if (![PreviewWindows]::CloseHost($owner.Id, $second)) { throw 'Could not close B.' }
    Wait-Preview 'only window A' { [PreviewWindows]::Hosts($owner.Id).Count -eq 1 } | Out-Null
    Assert-PadText $first '1  > 中文中文'
    Invoke-PadAction $first 'B8Sample' # The fixed third event is Enter.
    Assert-PadText $first '2  >'
    Invoke-PadAction $first 'B8Stop'
    $null = Wait-Pad $first '已结束'
    if (!$client.WaitForExit(5000) -or (Find-Preview 'B8Pad' -Window $first) -or ![PreviewWindows]::CloseHost($owner.Id, $first)) { throw 'B8 cleanup failed.' }
    Write-Host 'B8 passed: the unfinished line survived A -> B -> A, Enter advanced to prompt 2, then the pad exited.'
}

function Test-ColdFrame {
    $interaction = Test-Path "$layout\.cold-bind-interaction"
    $retry = Test-Path "$layout\.cold-bind-retry"
    $rebind = Test-Path "$layout\.cold-bind-rebind"
    $mismatch = Test-Path "$layout\.cold-bind-mismatch"
    if ($mismatch -and !$rebind) {
        $rejected = Wait-Preview 'explicit postcommit size refusal' {
            $text = (Find-Preview 'ColdResult').Current.Name
            if ($text -like 'FAIL*' -or $text -like 'FRAME*') { throw $text }
            if ($text -like 'PASS rejected END-42 closed *') { $text }
        }
        Write-Host $rejected
        Assert-Owner
        if ([PreviewWindows]::Hosts($owner.Id).Count -ne 1 -or !$owner.CloseMainWindow()) { throw 'Expected a single test window.' }
        return
    }
    $first = Wait-Preview 'first test window' {
        $hosts = [PreviewWindows]::Hosts($owner.Id)
        if ($hosts.Count -eq 1) { $hosts[0] }
    }
    $frame = Read-ColdFrame $first $false
    if ($frame -notmatch 'pid=(\d+) id=(\{[^}]+\}) window=(\d+) binding=(\d+)') { throw 'Missing original client identity.' }
    $id = $Matches[2]
    $number = $Matches[3]
    $generation = [long]$Matches[4]
    $client = Get-Process -Id $Matches[1]
    if ($client.Path -ne "$layout\HeadlessConptyClient.exe" -or $client.StartTime -lt $owner.StartTime) { throw 'Foreign client.' }
    if ($client.HasExited) { throw 'The fixture left the silent barrier before detach.' }
    $focusTest = Test-Path "$layout\.cold-bind-focus"
    if ($interaction) { Confirm-ColdInteraction $first $false $generation $client $id }
    if (!$focusTest) { Invoke-Preview 'ColdRelease' -Window $first }
    if ($rebind) {
        $second = Wait-Preview 'new window after detached output' {
            $hosts = [PreviewWindows]::Hosts($owner.Id)
            if ($first -notin $hosts -or $hosts.Count -gt 2) { throw 'Unexpected destination set.' }
            $state = (Find-Preview 'ColdResult' -Window $first).Current.Name
            if ($state -like 'FAIL*') { throw $state }
            if ($hosts.Count -eq 2 -and $state -eq 'DETACHED NEW42') { $hosts | Where-Object { $_ -ne $first } }
        }
        if (Find-Preview 'ColdTerminal' -Window $first) { throw 'Old view still attached.' }
        $expected = $generation + 2
        $closeDuringResize = Test-Path "$layout\.cold-bind-closewindow"
        if ($closeDuringResize -or (Test-Path "$layout\.cold-bind-exit")) {
            Test-InterruptedResize $first $second $closeDuringResize $client $id $expected
            return
        }
        if ($retry) {
            # B's first generation committed but refused a 79-column panel.
            # All six retries use the same silent 80-column client and window.
            foreach ($cycle in 1..6) {
                $expected += 2
                $frame = Read-ColdFrame $second $true $expected
                if ($client.HasExited -or !$frame.Contains("pid=$($client.Id) id=$id ") -or
                    !$frame.Contains("engines=$($cycle + 1) retired=$cycle retries=$cycle ")) { throw $frame }
                if ($cycle -lt 6) { Invoke-Preview 'ColdRelease' -Window $second }
            }
        } elseif ($mismatch) {
            # B must finish its own rejected presentation before A goes away.
            $frame = Wait-Preview 'size refusal in the second window' {
                $text = (Find-Preview 'ColdResult' -Window $second).Current.Name
                if ($text -like 'FAIL*' -or $text -like 'FRAME*') { throw $text }
                if ($text -like 'PASS rejected END-42 closed *') { $text }
            }
        } else {
            $frame = Read-ColdFrame $second $true
            if ($client.HasExited) { throw 'Client exited before B detached.' }
        }
        if (!$frame.Contains("pid=$($client.Id) id=$id ") -or $frame -notmatch 'window=(\d+) binding=(\d+)' -or
            $Matches[1] -eq $number -or [long]$Matches[2] -ne $expected) {
            throw "Successor identity or generation mismatch: $frame"
        }
        Assert-Owner
        if (![PreviewWindows]::CloseHost($owner.Id, $first)) { throw 'Could not close the retired window.' }
        Wait-Preview 'only the destination window' {
            $hosts = [PreviewWindows]::Hosts($owner.Id)
            $hosts.Count -eq 1 -and $hosts[0] -eq $second
        } | Out-Null
        if (!$mismatch) {
            if ($client.HasExited -or (Read-ColdFrame $second $true) -ne $frame) { throw 'Closing A disturbed B.' }
            if ($interaction) { Confirm-ColdInteraction $second $true $expected $client $id }
            if (!$focusTest) { Invoke-Preview 'ColdRelease' -Window $second }
        }
    }
    $result = Wait-Preview 'detach, final reply and owner release' {
        $text = (Find-Preview 'ColdResult').Current.Name
        if ($text -like 'FAIL*') { throw $text }
        if ($text -like 'PASS *') { $text }
    }
    Write-Host $result
    if (!$result.Contains("pid=$($client.Id) id=$id ") -or !$client.WaitForExit(5000) -or $client.ExitCode -or (Find-Preview 'ColdTerminal')) {
        throw 'Client identity, exit or removal check failed.'
    }
    if ($mismatch -ne $result.StartsWith('PASS rejected ') -or ($mismatch -and !$result.Contains('layout=80070018'))) { throw $result }
    if ($interaction) {
        $reflow = [int](Test-Path "$layout\.cold-bind-reflow")
        $mode = if ($focusTest) { 'focus' } else { 'interaction' }
        $events = if ($focusTest) { 'input=20 focus=4' } else { 'input=10 focus=0' }
        if (!$result.StartsWith("PASS $mode END-42 closed ") -or
            !$result.Contains("start=1 grid=1 resize=$($reflow + 1) $events tabs=4 views=2 reflow=$reflow ") -or
            ($focusTest -and !$result.Contains(' reports=8 restored=2 ')) -or
            !$result.Contains('engines=2 retired=2 retries=0 ')) { throw "Unexpected interaction result: $result" }
    } elseif ($retry) {
        if (!$result.StartsWith('PASS retried END-42 closed ') -or !$result.Contains('start=1 grid=1 resize=2 input=0 focus=0 tabs=10 views=8 reflow=1 ') -or
            !$result.Contains('engines=7 retired=7 retries=6 ')) { throw "Unexpected retry lifecycle: $result" }
    } elseif ((Test-Path "$layout\.cold-bind-reflow") -and !$result.Contains('start=1 grid=1 resize=2 input=0 focus=0 tabs=4 views=2 reflow=1 ')) {
        throw "Expected exactly one acknowledged reflow after startup: $result"
    }
    Assert-Owner
    if ([PreviewWindows]::Hosts($owner.Id).Count -ne 1 -or !$owner.CloseMainWindow()) { throw 'Expected a single test window.' }
}

function Wait-BackgroundList([int]$Count, [string]$Visible = '', [switch]$Hidden) {
    Wait-Preview "session list ($Count entries, open=$Visible)" {
        $heading = (Find-Preview 'B9Status').Current.Name
        if (!$heading) { return }
        if ($heading -match '失败|终端未就绪') { throw $heading }
        if ($shellLab -and !$heading.StartsWith($(if ($workspaceLab) { 'U8' } else { 'U5' }))) { throw 'Expected the isolated PowerShell controller.' }
        if (!$heading.Contains("$Count/3")) { return }
        $windows = [PreviewWindows]::Hosts($owner.Id)
        if ($windows.Count -ne 1) { return }
        $root = [Windows.Automation.AutomationElement]::FromHandle($windows[0])
        $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::Text)
        $rows = @{}
        foreach ($label in $root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition)) {
            $id = $label.Current.AutomationId
            if ($id -notlike 'B9Row-*') { continue }
            $id = $id.Substring(6)
            if ([guid]$id -eq [guid]::Empty -or $rows.ContainsKey($id)) { throw 'Invalid or duplicate pad ID.' }
            if ($shellLab -and $label.Current.Name.Contains('已结束')) { throw "Shell exited before expected: $($label.Current.Name)" }
            if ($label.Current.Name -notmatch '(后台运行|已连接|已隐藏)\s+·\s+PID (\d+)\s+T\+(\d+)s') { return }
            if (($Matches[1] -ne '后台运行') -ne ($id -eq $Visible)) { return }
            if (($Matches[1] -eq '已隐藏') -ne ($Hidden -and $id -eq $Visible)) { return }
            $rows[$id] = [pscustomobject]@{ Client = [int]$Matches[2]; Tick = [int]$Matches[3]; Presentation = $label.Current.HelpText }
        }
        if ($rows.Count -ne $Count -or ($Visible -and !$rows.ContainsKey($Visible))) { return }
        $view = if ($shellLab) { Find-ShellControl $Visible } else { Find-Preview 'B9Pad' }
        if ([bool]$view -ne ([bool]$Visible -and !$Hidden)) { return }
        if ($Visible) {
            $facts = $rows[$Visible].Presentation
            if ($facts -notmatch 'first=[0-9A-F]{8} visible=00000000 attempts=[1-9][0-9]*') { throw "No post-panel frame: $facts" }
            if ($shellLab -and !$Hidden -and $facts -notmatch '\bsettled=true\b') { return }
            Write-Host "Bound $Visible $facts"
        }
        [pscustomobject]@{ Window = $windows[0]; Rows = $rows }
    }
}

function Assert-BackgroundLine([string]$Expected) {
    Write-Host "B9 checking fixed line length $($Expected.Length)"
    Wait-Preview "the fixed B9 input line ($($Expected.Length) characters)" {
        $state = (Find-Preview 'B9Status').Current.Name
        if ($state -match '失败|未就绪') { throw $state }
        $element = Find-Preview 'B9Pad'
        if (!$element -or $element.Current.ClassName -ne 'TermControl') { return }
        $pattern = $element.GetCurrentPattern([Windows.Automation.TextPattern]::Pattern)
        $lines = $pattern.DocumentRange.GetText(4096) -split '[\r\n]+'
        $prompts = @($lines | Where-Object { $_.Trim().StartsWith('1  >') })
        if ($prompts.Count -gt 1) { throw 'More than one B9 first prompt.' }
        if ($prompts.Count -and $prompts[0].Trim().Length -gt $Expected.Length) { throw "Unexpected input on the pad: $($prompts[0].Trim().Length) characters." }
        $prompts.Count -eq 1 -and $prompts[0].Trim() -ceq $Expected
    } | Out-Null
}

function Close-BackgroundWindow($List, $Workers) {
    Assert-Owner
    if (![PreviewWindows]::CloseHost($owner.Id, $List.Window)) { throw 'Could not close the B9 window.' }
    Wait-Preview 'a windowless B9 owner' { [PreviewWindows]::Hosts($owner.Id).Count -eq 0 } | Out-Null
    $elapsed = [Diagnostics.Stopwatch]::StartNew()
    Wait-Preview 'the same processes with no guide or terminal window' {
        if ([PreviewWindows]::Hosts($owner.Id).Count -or ($Workers.Values | Where-Object HasExited)) { throw 'Window or process changed while detached.' }
        $pads = @(Get-Process ColdBindPad -ErrorAction SilentlyContinue | Where-Object Path -eq "$layout\ColdBindPad.exe")
        $pads.Count -eq $(if ($shellLab) { 0 } else { $Workers.Count }) -and $elapsed.ElapsedMilliseconds -ge 2100
    } | Out-Null
}

function Reopen-BackgroundWindow {
    Assert-Owner
    if ([PreviewWindows]::Hosts($owner.Id).Count) { throw 'A window appeared before handoff.' }
    $handoff = Start-Process $Executable -WorkingDirectory $layout -PassThru
    if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Failed to hand off to the original owner.' }
    Assert-Owner
}

function Reopen-BackgroundList($List, $Workers, $WindowlessBarrier = $null) {
    Close-BackgroundWindow $List $Workers
    if ($shellLab) {
        if (!$WindowlessBarrier) { throw 'PowerShell needs its own work-completion barrier.' }
        Resume-ShellWork $WindowlessBarrier
    }
    Reopen-BackgroundWindow
    $after = Wait-BackgroundList $Workers.Count
    foreach ($id in $Workers.Keys) {
        $row = $after.Rows[$id]
        if (!$row -or $Workers[$id].HasExited -or $row.Client -ne $Workers[$id].Id -or $row.Tick -le $List.Rows[$id].Tick) {
            throw 'A pad was restarted, missing or stalled after reopening.'
        }
        Write-Host "Owner=$($owner.Id) session=$id PID=$($row.Client) elapsed=$($List.Rows[$id].Tick)->$($row.Tick)"
    }
    return $after
}

function Stop-BackgroundPad($List, $Workers, [string]$Id) {
    Write-Host "B9 stopping $Id"
    $button = "B9Stop-$Id"
    Invoke-PadAction $List.Window $button
    Wait-Preview 'confirmation on the chosen row' { (Find-Preview $button).Current.Name -eq '确认终止' } | Out-Null
    if ($Workers[$Id].HasExited) { throw 'First click already stopped the pad.' }
    Invoke-PadAction $List.Window $button
    if (!$Workers[$Id].WaitForExit(15000)) { throw 'The chosen pad did not stop.' }
    $Workers.Remove($Id)
    $remaining = Wait-BackgroundList $Workers.Count
    foreach ($other in $Workers.Keys) {
        if ($Workers[$other].HasExited -or $remaining.Rows[$other].Client -ne $Workers[$other].Id) { throw 'Stop affected another pad.' }
    }
    return $remaining
}

function Assert-BackgroundBinding($List, [string]$Id) {
    # UIA can see the retained grid while a remote desktop is occluded. Match
    # the client's own line, not the shelf label. This is not a paint pass.
    $expected = "PID $($List.Rows[$Id].Client)"
    Wait-Preview "B9 bound text provider for $Id" {
        $state = (Find-Preview 'B9Status').Current.Name
        if ($state -match '失败|未就绪') { throw $state }
        $row = (Find-Preview "B9Row-$Id").Current.Name
        $element = Find-Preview 'B9Pad'
        if (!$element -or $row -notmatch '正在打开|已连接') { return }
        $text = $element.GetCurrentPattern([Windows.Automation.TextPattern]::Pattern).DocumentRange.GetText(4096)
        $text.Contains($expected) -and $text.Contains('1  >')
    } | Out-Null
    Write-Host "B9 binding verified: $Id $expected (no input or presentation assertion)"
}

function Invoke-SplitHeader([ValidateSet('Hide','Close','Detach','Activate')][string]$Action, [IntPtr]$Window, [switch]$Guide, [int]$Number = 1) {
    $title = if ($Guide) { 'B9 · 后台终端' } elseif ($workspaceLab) { "PowerShell $Number" } elseif ($shellLab) { "U5 · PowerShell $Number" } else { 'B9 · 练习 1' }
    $button = Wait-Preview "$title $Action button" {
        if ($Window -notin [PreviewWindows]::Hosts($owner.Id)) { throw 'Lost split window.' }
        $root = [Windows.Automation.AutomationElement]::FromHandle($Window)
        if ($root.Current.ProcessId -ne $owner.Id) { throw 'Wrong split owner.' }
        $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty, "PaneHeader$Action")
        $buttons = @($root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition) | Where-Object {
            $_.Current.ProcessId -eq $owner.Id -and !$_.Current.IsOffscreen -and $_.Current.IsEnabled -and $_.Current.Name.Contains($title)
        })
        if ($buttons.Count -gt 1) { throw 'Ambiguous split header.' }
        if ($buttons.Count) { $buttons[0] }
    }
    Assert-Owner
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Assert-SessionBinding($List, [string]$Session, $Child, [int]$Generation, [bool]$Split, [switch]$Promoted, [int]$PaneCount = 0, [int]$Unpainted = 0) {
    $row = $List.Rows[$Session]
    if (!$row -or $row.Client -ne $Child.Id -or $Child.HasExited) { throw 'Binding changed the original process.' }
    $facts = @{}
    foreach ($pair in $row.Presentation.Split(' ')) {
        $name, $value = $pair.Split('=', 2)
        $facts[$name] = $value
    }
    $views = $Generation / 2
    $engines = $views - $Unpainted
    $paired = $Split -and !$Promoted
    if (!$PaneCount) { $PaneCount = 1 + [int]$paired }
    if ($facts.binding -ne "$Generation" -or !$facts.content -or !$facts.leaf -or $facts.split -ne "$Split" -or
        $facts.panes -ne "$PaneCount" -or $facts.keep -ne 'false' -or $facts.starts -ne '1' -or $facts.grids -ne '1' -or
        $facts.views -ne "$views" -or $facts.engines -ne "$engines" -or $facts.retired -ne "$($engines - 1)" -or
        (!$paired -and $facts.anchor -ne '-') -or ($paired -and ([guid]$facts.anchor -eq [guid]::Empty -or $facts.anchor -eq $Session))) {
        throw "Bad placement: $($row.Presentation)"
    }
    return $facts
}

function Test-BackgroundSplit([string]$Scenario) {
    if (!(Test-Path "$layout\.cold-bind-split-smoke")) { throw 'Not a split fixture.' }
    $list = Wait-BackgroundList 0
    $guide = Wait-Preview 'only the fixed guide' {
        $p = @(Get-Process ColdBindPad -ErrorAction SilentlyContinue | Where-Object Path -eq "$layout\ColdBindPad.exe")
        if ($p.Count -eq 1) { $p[0] }
    }
    Invoke-PadAction $list.Window 'B9Start'
    $list = Wait-BackgroundList 1
    $id = @($list.Rows.Keys)[0]
    $child = Get-Process -Id $list.Rows[$id].Client
    if ($child.Path -ne "$layout\ColdBindPad.exe" -or $child.StartTime -lt $owner.StartTime -or $child.Id -eq $guide.Id) { throw 'Wrong split client.' }
    $workers = @{ $id = $child }
    function Hide-Split($List) {
        Invoke-SplitHeader Hide $List.Window
        $hidden = Wait-BackgroundList 1 $id -Hidden
        if ((Find-Preview "B9Sample-$id") -or (Find-Preview "B9Show-$id") -or !(Find-Preview "B9Restore-$id")) { throw 'Hidden split offered input or a second binding.' }
        $hidden
    }
    Invoke-PadAction $list.Window "B9Split-$id"
    if ($Scenario -eq 'SplitRollback') {
        $rejected = Wait-Preview 'failed placement after inert split insertion' {
            $text = (Find-Preview 'B9Status').Current.Name
            if ($text -match '分屏空间不足.*installed=true') { $text }
        }
        Write-Host $rejected
        if ($child.HasExited -or $guide.HasExited -or (Find-Preview PaneHeaderHide) -or (Find-Preview B9Pad) -or
            !(Find-Preview "B9Split-$id").Current.IsEnabled) { throw 'Rejected split changed the guide, binding or client.' }
        $list = Stop-BackgroundPad $list $workers $id
        if ($guide.HasExited -or ![PreviewWindows]::CloseHost($owner.Id, $list.Window)) { throw 'Rollback did not preserve the guide.' }
        return
    }
    $list = Wait-BackgroundList 1 $id
    $first = Assert-SessionBinding $list $id $child 2 $true
    Invoke-PadAction $list.Window "B9Sample-$id"
    Assert-BackgroundLine '1  > 中文'
    $hidden = Hide-Split $list
    $held = Assert-SessionBinding $hidden $id $child 2 $true
    Wait-Preview 'progress while hidden' {
        $text = (Find-Preview "B9Row-$id").Current.Name
        $text -match '已隐藏.*T\+(\d+)s' -and [int]$Matches[1] -gt $hidden.Rows[$id].Tick
    } | Out-Null
    if ($Scenario -eq 'SplitPromotion') {
        Invoke-SplitHeader Close $hidden.Window -Guide
        if (!$guide.WaitForExit(12000)) { throw 'The original guide did not close.' }
        $list = Wait-BackgroundList 1 $id
        $promoted = Assert-SessionBinding $list $id $child 2 $true -Promoted
        if ($first.leaf -ne $promoted.leaf -or $first.content -ne $promoted.content -or (Find-Preview PaneHeaderHide)) { throw 'Promotion lost the retained leaf.' }
        Assert-BackgroundLine '1  > 中文'
        $list = Reopen-BackgroundList $list $workers
        $list = Stop-BackgroundPad $list $workers $id
        if (![PreviewWindows]::CloseHost($owner.Id, $list.Window)) { throw 'Promoted split cleanup failed.' }
        return
    }
    Invoke-PadAction $hidden.Window "B9Restore-$id"
    $list = Wait-BackgroundList 1 $id
    $restored = Assert-SessionBinding $list $id $child 2 $true
    foreach ($key in 'content','leaf','anchor') {
        if ($first[$key] -ne $held[$key] -or $first[$key] -ne $restored[$key]) { throw "Hide changed $key" }
    }
    if ([int]$restored.attempts -le [int]$held.attempts) { throw 'Expected a fresh submission after restore.' }
    Assert-BackgroundLine '1  > 中文'
    Invoke-PadAction $list.Window "B9Sample-$id"
    Assert-BackgroundLine '1  > 中文中文'
    $hidden = Hide-Split $list
    Invoke-PadAction $hidden.Window "B9Detach-$id"
    $list = Wait-BackgroundList 1
    if ($guide.HasExited -or (Find-Preview PaneHeaderHide)) { throw 'Hidden detach damaged the guide or left a split.' }
    Invoke-PadAction $list.Window "B9Show-$id"
    $list = Wait-BackgroundList 1 $id
    $tab = Assert-SessionBinding $list $id $child 4 $false
    Assert-BackgroundLine '1  > 中文中文'
    Invoke-PadAction $list.Window "B9Detach-$id"
    $list = Wait-BackgroundList 1
    Invoke-PadAction $list.Window "B9Split-$id"
    $list = Wait-BackgroundList 1 $id
    $second = Assert-SessionBinding $list $id $child 6 $true
    if ($second.anchor -ne $first.anchor -or $second.leaf -eq $first.leaf -or $guide.HasExited) { throw 'Wrong anchor or reused stale leaf.' }
    $list = Reopen-BackgroundList $list $workers
    Invoke-PadAction $list.Window "B9Split-$id"
    $list = Wait-BackgroundList 1 $id
    $last = Assert-SessionBinding $list $id $child 8 $true
    if ($last.anchor -eq $first.anchor -or $last.content -ne $first.content -or $second.content -ne $first.content -or $tab.content -ne $first.content) { throw 'Reopen replaced the content or reused the old anchor.' }
    Assert-BackgroundLine '1  > 中文中文'
    Invoke-SplitHeader Close $list.Window
    if (!$child.WaitForExit(12000)) { throw 'Closing the managed pane left its client alive.' }
    $list = Wait-BackgroundList 0
    Wait-Preview 'only the ordinary guide after explicit close' { !(Find-Preview PaneHeaderHide) -and (Find-Preview B9Start).Current.IsEnabled } | Out-Null
    Write-Host "Same session $id PID $($child.Id) content=$($first.content): split, hide, restore, hidden detach, tab, split, zero windows, new split, close."
    if (![PreviewWindows]::CloseHost($owner.Id, $list.Window)) { throw 'Final guide close failed.' }
}

function Test-BackgroundPads([string]$Scenario) {
    if (!(Test-Path "$layout\.cold-bind-background-smoke") -or !(Test-Path "$layout\ColdBindPad.exe")) { throw 'Not a B9 smoke layout.' }
    $list = Wait-BackgroundList 0
    if ($Scenario -eq 'BackgroundEmpty') {
        if (![PreviewWindows]::CloseHost($owner.Id, $list.Window)) { throw 'Could not close fresh empty owner.' }
        return
    }
    $workers = @{}
    $ids = foreach ($n in 1..3) {
        Invoke-PadAction $list.Window 'B9Start'
        $list = Wait-BackgroundList $n
        $added = @($list.Rows.Keys | Where-Object { !$workers.ContainsKey($_) })
        if ($added.Count -ne 1) { throw 'Expected one new background row.' }
        $child = Get-Process -Id $list.Rows[$added[0]].Client
        if ($child.Path -ne "$layout\ColdBindPad.exe" -or $child.StartTime -lt $owner.StartTime) { throw 'Unexpected pad identity.' }
        $workers[$added[0]] = $child
        $added[0]
    }
    if ((Find-Preview 'B9Start').Current.IsEnabled) { throw 'Fourth pad admission was not disabled.' }
    # Deliberately open the oldest grid, not the last client constructed.
    Invoke-PadAction $list.Window "B9Show-$($ids[0])"
    if ($LifetimeOnly) {
        Assert-BackgroundBinding $list $ids[0]
    } else {
        $list = Wait-BackgroundList 3 $ids[0]
        Invoke-PadAction $list.Window "B9Sample-$($ids[0])"
        Assert-BackgroundLine '1  > 中文'
    }
    if ((Find-Preview "B9Show-$($ids[1])").Current.IsEnabled) { throw 'Two simultaneous views were offered.' }
    $list = Reopen-BackgroundList $list $workers # X while showing a pad.
    if (!$LifetimeOnly) {
        Invoke-PadAction $list.Window "B9Show-$($ids[1])"
        $list = Wait-BackgroundList 3 $ids[1]
        Assert-BackgroundLine '1  >'
    }
    $list = Stop-BackgroundPad $list $workers $ids[1]
    $list = Stop-BackgroundPad $list $workers $ids[2]
    if (!$LifetimeOnly) {
        Invoke-PadAction $list.Window "B9Show-$($ids[0])"
        $list = Wait-BackgroundList 1 $ids[0]
        Assert-BackgroundLine '1  > 中文'
        Invoke-PadAction $list.Window "B9Sample-$($ids[0])"
        Assert-BackgroundLine '1  > 中文中文'
        Invoke-PadAction $list.Window "B9Detach-$($ids[0])"
        $list = Wait-BackgroundList 1
    }
    $list = Reopen-BackgroundList $list $workers # X with no view.
    Invoke-PadAction $list.Window "B9Show-$($ids[0])"
    if ($LifetimeOnly) {
        Assert-BackgroundBinding $list $ids[0]
        $list = Reopen-BackgroundList $list $workers
    } else {
        $list = Wait-BackgroundList 1 $ids[0]
        Assert-BackgroundLine '1  > 中文中文'
    }
    $list = Stop-BackgroundPad $list $workers $ids[0]
    Assert-Owner
    if (![PreviewWindows]::CloseHost($owner.Id, $list.Window)) { throw 'Could not close the empty B9 window.' }
}

$scenarios = if ($ColdBind) { 'ColdBind' } elseif ($Capacity) { 'Capacity' } elseif ($RecoverySoak) { 'RecoverySoak' } elseif ($Recovery) { @('RecoveryClose', 'RecoveryRepair') } else { @('Reopen', 'Quit') }
if ($ColdBind -and (Test-Path "$layout\.cold-bind-session-smoke")) { $scenarios = 'SessionSmoke' }
if ($ColdBind -and (Test-Path "$layout\.cold-bind-manual")) {
    $scenarios = 'PadRoundTrip', 'PadCloseAttached', 'PadCloseDetached'
}
if ($ColdBind -and (Test-Path "$layout\.cold-bind-background")) {
    $scenarios = if ($LifetimeOnly) { 'BackgroundLifetime', 'BackgroundEmpty' } else { 'BackgroundRoundTrip', 'BackgroundEmpty' }
}
if ($ColdBind -and (Test-Path "$layout\.cold-bind-split-smoke")) {
    $scenarios = if (Test-Path "$layout\.cold-bind-mismatch") { 'SplitRollback' } else { 'SplitRoundTrip', 'SplitPromotion' }
}
if ($workspaceLab) {
    $scenarios = 'WorkspaceChrome', 'WorkspaceReplay', 'WorkspaceNative', 'WorkspaceDirections', 'WorkspaceBurst', 'WorkspaceIsolation',
        'WorkspacePeerExit', 'WorkspaceRetry', 'WorkspaceRestoreTabs', 'WorkspaceLayout', 'WorkspaceRollback',
        'WorkspaceAdmission', 'WorkspaceResume', 'WorkspaceWindows'
} elseif ($shellLab) {
    $scenarios = 'PowerShellReflow', 'PowerShellPeerSplit', 'PowerShellParallelTabs', 'PowerShellParallelWindows',
        'PowerShellForeground', 'PowerShellResizeClose', 'PowerShellResizeStop', 'PowerShellMultiTab',
        'PowerShellRoundTrip', 'PowerShellWindowlessExit', 'PowerShellStop'
}
if ($WorkspaceCycles) { $scenarios = 'WorkspaceCycles' }
if ($WaitForExpiry) { $scenarios += 'Expiry' }
foreach ($scenario in $scenarios) {
    $shellRoots = [Collections.Generic.List[Diagnostics.Process]]::new()
    if (Get-Process WindowsTerminal -ErrorAction SilentlyContinue | Where-Object Path -eq $Executable) { throw 'Layout is already in use.' }
    $owner = Start-Process $Executable -WorkingDirectory $layout -PassThru
    try {
        # Get-Process can return an empty image path during initial loader work.
        # Wait on our own process handle before checking the PID and path.
        if (!$owner.WaitForInputIdle(20000)) { throw 'Preview did not initialize its message loop.' }
        if ($ColdBind -or $scenario -like 'Recovery*' -or $Capacity) {
            if ($scenario -eq 'SessionSmoke') {
                $pair = Wait-Preview 'session event delivery in two windows' {
                    $windows = [PreviewWindows]::Hosts($owner.Id)
                    if ($windows.Count -gt 2) { throw 'Unexpected third session test window.' }
                    foreach ($window in $windows) {
                        $text = (Find-Preview 'SessionResult' -Window $window).Current.Name
                        if ($text -like 'FAIL *') { throw $text }
                        if ($text -like 'READY *') { throw 'Expected the two-window fixture. Rebuild the instrumented DLLs.' }
                        if ($text -match '^PEER main=(\d+) other=(\d+) windows=(\d+)/(\d+)$') {
                            $other = [IntPtr][long]$Matches[2]
                            if ($windows.Count -ne 2 -or $window -ne [IntPtr][long]$Matches[1] -or $other -eq $window -or
                                $other -notin $windows -or $Matches[3] -eq $Matches[4]) { throw 'Wrong protocol test window pair.' }
                            return [pscustomobject]@{ Main = $window; Other = $other; Text = $text }
                        }
                    }
                }
                Write-Host $pair.Text
                Assert-Owner
                if (![PreviewWindows]::CloseHost($owner.Id, $pair.Other)) { throw 'Could not close the peer window.' }
                $report = Wait-Preview 'session lookup, hide, keep and restore' {
                    $text = (Find-Preview 'SessionResult' -Window $pair.Main).Current.Name
                    if ($text -like 'FAIL *') { throw $text }
                    if ($text -like 'READY *') { $text }
                }
                Write-Host $report
                if ($report -notmatch '\bdirectory=9 commands=6 events=H/K/R ACK-H ACK-K focus=3 late=\d+\b') { throw 'Expected the query, command and event fixture with the focus probe. Rebuild the instrumented DLLs.' }
                if ((Test-Path "$layout\.cold-bind-startup-close") -and $report -notmatch 'early=true exit=C000013A') {
                    throw 'Expected a normal CTRL_CLOSE termination, not an aborted client initialization.'
                }
                Assert-Owner
                $prefix = "Local\WT.SessionSmoke.$($owner.Id)."
                $zero = [Threading.EventWaitHandle]::OpenExisting($prefix + 'zero')
                $passed = [Threading.EventWaitHandle]::OpenExisting($prefix + 'passed')
                try {
                    if ([PreviewWindows]::Hosts($owner.Id).Count -ne 1 -or ![PreviewWindows]::CloseHost($owner.Id, $pair.Main)) { throw 'Could not close session test window.' }
                    Wait-Preview 'kept group with zero hosting HWNDs' { [PreviewWindows]::Hosts($owner.Id).Count -eq 0 } | Out-Null
                    $null = $zero.Set()
                    if (!$passed.WaitOne(10000)) { throw 'Kept-only queries, event round trip, input receipt or final group cleanup failed.' }
                    Write-Host 'Kept-only event, ACK-Z and group release verified.'
                } finally {
                    $zero.Dispose()
                    $passed.Dispose()
                }
            }
            elseif ($scenario -eq 'WorkspaceCycles') { Test-WorkspaceCycles $WorkspaceCycles -Passive:$PassiveViews }
            elseif ($scenario -eq 'WorkspaceNative') { Test-WorkspaceNative }
            elseif ($scenario -eq 'WorkspaceDirections') { Test-WorkspaceDirections }
            elseif ($scenario -eq 'WorkspaceBurst') { Test-WorkspaceBurst }
            elseif ($scenario -eq 'WorkspaceIsolation') { Test-WorkspaceIsolation }
            elseif ($scenario -eq 'WorkspaceChrome') { Test-WorkspaceChrome }
            elseif ($scenario -eq 'WorkspaceReplay') { Test-WorkspaceReplay }
            elseif ($scenario -eq 'WorkspaceAdmission') { Test-WorkspaceAdmission }
            elseif ($scenario -eq 'WorkspaceResume') { Test-WorkspaceResume }
            elseif ($scenario -eq 'WorkspaceLayout') { Test-WorkspaceLayout }
            elseif ($scenario -eq 'WorkspaceRestoreTabs') { Test-WorkspaceRestoreTabs }
            elseif ($scenario -eq 'WorkspaceRollback') { Test-WorkspaceRollback }
            elseif ($scenario -eq 'WorkspaceRetry') { Test-WorkspaceRetry }
            elseif ($scenario -eq 'WorkspacePeerExit') { Test-WorkspaceResume -ExitWithPeer }
            elseif ($scenario -eq 'WorkspaceWindows') { Test-WorkspaceWindows }
            elseif ($scenario -eq 'PowerShellPeerSplit') { Test-PeerShellSplit }
            elseif ($scenario -eq 'PowerShellParallelTabs') { Test-ParallelShellTabs }
            elseif ($scenario -eq 'PowerShellParallelWindows') { Test-ParallelShellWindows }
            elseif ($scenario -eq 'PowerShellForeground') { Test-ForegroundShell }
            elseif ($shellLab) { Test-PowerShellSession $scenario }
            elseif ($scenario -like 'Split*') { Test-BackgroundSplit $scenario }
            elseif ($scenario -like 'Background*') { Test-BackgroundPads $scenario }
            elseif ($scenario -like 'Pad*') { Test-ManualPad $scenario }
            elseif ($ColdBind) { Test-ColdFrame }
            elseif ($Capacity) { Test-Capacity }
            elseif ($RecoverySoak) { Test-RecoverySoak }
            else { Test-Recovery ($scenario -eq 'RecoveryRepair') }
            if (!$owner.WaitForExit(15000)) { throw "$scenario owner $($owner.Id) did not exit in 15 seconds." }
            if ($owner.ExitCode) { throw ('{0} owner {1} exited with 0x{2:X8}.' -f $scenario, $owner.Id, $owner.ExitCode) }
            if ($shellLab -and (Test-Path -LiteralPath "$layout\Workspace\.u2-history") -and (Get-Item -LiteralPath "$layout\Workspace\.u2-history").Length) {
                throw 'The PowerShell smoke session unexpectedly saved history.'
            }
            Write-Host "$scenario passed."
            continue
        }
        $before = Start-Counter -Brief:($scenario -eq 'Expiry')
        $child = Get-Process -Id $before.Root
        if ($scenario -eq 'Expiry') {
            Assert-Owner
            if (!$owner.CloseMainWindow()) { throw 'Could not close last window.' }
            Wait-Preview 'zero hosts before natural exit' { [PreviewWindows]::Hosts($owner.Id).Count -eq 0 } | Out-Null
            if (!$child.WaitForExit(20000) -or $child.ExitCode) { throw 'Brief counter did not exit normally.' }
            $elapsed = [Diagnostics.Stopwatch]::StartNew()
            if (!$owner.WaitForExit(630000) -or $elapsed.Elapsed.TotalSeconds -lt 595) { throw 'Owner left outside the ten-minute retention window.' }
            Write-Host "Last charge expired without a window after $([math]::Round($elapsed.Elapsed.TotalSeconds, 1)) seconds."
        } elseif ($scenario -eq 'Reopen') {
            $short = Start-Counter -Brief -Except $before.Session
            $shortProcess = Get-Process -Id $short.Root
            Assert-Owner
            if (!$owner.CloseMainWindow()) { throw 'Preview did not accept window close.' }
            Wait-Preview 'zero Terminal hosts including hidden ones' { [PreviewWindows]::Hosts($owner.Id).Count -eq 0 } | Out-Null
            if (![PreviewWindows]::TaskbarCreated($owner.Id)) { throw 'Could not notify the owned handoff window.' }
            if (!$shortProcess.WaitForExit(20000) -or $shortProcess.ExitCode) { throw 'Short counter did not finish while windowless.' }
            Assert-Owner
            if ($child.HasExited -or [PreviewWindows]::Hosts($owner.Id).Count) { throw 'Failed zero-window interval.' }
            $handoff = Start-Process $Executable -WorkingDirectory $layout -PassThru
            if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Same-instance handoff failed.' }
            $after = Wait-Preview 'the same advancing counter' {
                $row = Get-Counter -Except $short.Session
                if ($row -and $row.State -eq 'Running' -and $row.Count -ge $before.Count + 7) { $row }
            }
            if ($child.HasExited -or $after.Session -ne $before.Session -or $after.Root -ne $before.Root) { throw 'The original terminal was replaced.' }
            Write-Host "Reopened owner $($owner.Id), same session and PID, counter $($after.Count)"
            $final = Wait-Preview 'the sealed short counter' { Get-Counter -Except $before.Session }
            if ($final.State -ne 'Finished' -or $final.Session -ne $short.Session -or $final.Root -ne $short.Root -or $final.Count -ne 10) {
                throw 'The sealed screen did not preserve the final output of the short counter.'
            }
            Write-Host "Recovered final session $($final.Session), PID $($final.Root), counter $($final.Count)"
            Invoke-Preview "HeadlessClose-$($short.Session)"
            Wait-Preview 'only the selected row withdrawn' { !(Find-Preview "HeadlessClose-$($short.Session)") -and (Find-Preview "HeadlessClose-$($before.Session)") } | Out-Null
            Invoke-Preview 'HeadlessQuit'
            Invoke-Preview 'Cancel' -Name
            Wait-Preview 'cancelled Quit preserving the terminal' {
                $row = Get-Counter
                $row -and $row.Session -eq $before.Session -and $row.Count -gt $after.Count
            } | Out-Null
            Invoke-Preview "HeadlessClose-$($before.Session)"
            if (!$child.WaitForExit(10000)) { throw 'Counter did not exit after Close.' }
            Wait-Preview 'withdrawn row' { !(Find-Preview "HeadlessClose-$($before.Session)") } | Out-Null
            if (!$owner.CloseMainWindow()) { throw 'Could not close idle preview.' }
        } else {
            Invoke-Preview 'HeadlessQuit'
            Invoke-Preview 'Stop all and quit' -Name
            if (!$child.WaitForExit(10000)) { throw 'Counter did not exit on Quit.' }
        }
        if (!$owner.WaitForExit(15000) -or $owner.ExitCode) { throw 'Owner failed to exit normally.' }
        Write-Host "$scenario passed."
    } finally {
        if (!$owner.HasExited) {
            Assert-Owner
            $null = $owner.CloseMainWindow()
            if (!$owner.WaitForExit(5000)) {
                Assert-Owner
                $owner.Kill()
                $null = $owner.WaitForExit(5000)
            }
        }
        foreach ($shellRoot in $shellRoots) {
            if (!$shellRoot.WaitForExit(10000)) { throw "PowerShell from this layout survived: $($shellRoot.Id)" }
            $shellRoot.Dispose()
        }
    }
}
