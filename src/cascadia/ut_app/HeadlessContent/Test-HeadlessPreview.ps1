# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# UIA only. Use a fresh New-HeadlessPreview.ps1 layout; never drive an existing
# Terminal, inject global keystrokes or interact with the notification area.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Executable,
    [switch] $WaitForExpiry,
    [switch] $Recovery,
    [switch] $RecoverySoak,
    [switch] $Capacity,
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
function Find-Preview([string]$Id, [switch]$Name) {
    Assert-Owner
    $hosts = [PreviewWindows]::Hosts($owner.Id)
    if ($hosts.Count -gt 1) { throw 'Unexpected extra Terminal window.' }
    if (!$hosts.Count) { return }
    $root = [Windows.Automation.AutomationElement]::FromHandle($hosts[0])
    if (!$root -or $root.Current.ProcessId -ne $owner.Id) { return }
    $property = if ($Name) { [Windows.Automation.AutomationElement]::NameProperty } else { [Windows.Automation.AutomationElement]::AutomationIdProperty }
    $condition = [Windows.Automation.PropertyCondition]::new($property, $Id)
    $found = $root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
    if ($found -and $found.Current.ProcessId -eq $owner.Id -and !$found.Current.IsOffscreen) { $found }
}
function Invoke-Preview([string]$Id, [switch]$Name) {
    $control = Wait-Preview $Id { Find-Preview $Id -Name:$Name }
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

function Test-ColdFrame {
    if (Test-Path "$layout\.cold-bind-mismatch") {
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
    $frame = Wait-Preview 'Atlas first frame' {
        $text = (Find-Preview 'ColdResult').Current.Name
        if ($text -like 'FAIL*') { throw $text }
        if ($text -like 'FRAME *') { $text }
    }
    Write-Host $frame
    if ($frame -notmatch 'pid=(\d+) id=(\{[^}]+\})') { throw 'Missing original client identity.' }
    $id = $Matches[2]
    $client = Get-Process -Id $Matches[1]
    if ($client.Path -ne "$layout\HeadlessConptyClient.exe" -or $client.StartTime -lt $owner.StartTime) { throw 'Foreign client.' }
    $terminal = Wait-Preview 'visible terminal control in the selected tab' { Find-Preview 'ColdTerminal' }
    if ($terminal.Current.ClassName -ne 'TermControl') { throw 'Expected the real terminal automation peer.' }
    $pattern = $terminal.GetCurrentPattern([Windows.Automation.TextPattern]::Pattern)
    $text = $pattern.DocumentRange.GetText(512)
    if ($text -cnotmatch 'ABxyE') { throw 'Marker missing from UIA text.' }
    Write-Host 'Visible TermControl UIA text contains ABxyE while the client is parked.'
    $terminal = $pattern = $null
    if ($client.HasExited) { throw 'The fixture left the silent barrier before detach.' }
    Invoke-Preview 'ColdRelease'
    $result = Wait-Preview 'detach, second reply and owner release' {
        $text = (Find-Preview 'ColdResult').Current.Name
        if ($text -like 'FAIL*') { throw $text }
        if ($text -like 'PASS *') { $text }
    }
    Write-Host $result
    if (!$result.Contains("pid=$($client.Id) id=$id ") -or !$client.WaitForExit(5000) -or $client.ExitCode -or (Find-Preview 'ColdTerminal')) {
        throw 'Client identity, exit or removal check failed.'
    }
    if ($frame -notmatch 'glyphs=1F ink=3E cursor=8,2$') { throw "Wrong first-frame glyphs, pixels or cursor: $frame" }
    Assert-Owner
    if ([PreviewWindows]::Hosts($owner.Id).Count -ne 1 -or !$owner.CloseMainWindow()) { throw 'Expected a single test window.' }
}

$scenarios = if ($ColdBind) { 'ColdBind' } elseif ($Capacity) { 'Capacity' } elseif ($RecoverySoak) { 'RecoverySoak' } elseif ($Recovery) { @('RecoveryClose', 'RecoveryRepair') } else { @('Reopen', 'Quit') }
if ($WaitForExpiry) { $scenarios += 'Expiry' }
foreach ($scenario in $scenarios) {
    if (Get-Process WindowsTerminal -ErrorAction SilentlyContinue | Where-Object Path -eq $Executable) { throw 'Layout is already in use.' }
    $owner = Start-Process $Executable -WorkingDirectory $layout -PassThru
    try {
        # Get-Process can return an empty image path during initial loader work.
        # Wait on our own process handle before checking the PID and path.
        if (!$owner.WaitForInputIdle(20000)) { throw 'Preview did not initialize its message loop.' }
        if ($ColdBind -or $scenario -like 'Recovery*' -or $Capacity) {
            if ($ColdBind) { Test-ColdFrame } elseif ($Capacity) { Test-Capacity } elseif ($RecoverySoak) { Test-RecoverySoak } else { Test-Recovery ($scenario -eq 'RecoveryRepair') }
            if (!$owner.WaitForExit(15000) -or $owner.ExitCode) { throw "$scenario owner did not exit normally." }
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
    }
}
