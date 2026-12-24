# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# UIA only. Use a fresh New-HeadlessPreview.ps1 layout; never drive an existing
# Terminal, inject global keystrokes or interact with the notification area.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Executable,
    [switch] $WaitForExpiry
)
$ErrorActionPreference = 'Stop'
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$layout = Split-Path $Executable
if ($Executable -notmatch '\\HeadlessPreview-[0-9a-f]{12}\\WindowsTerminal\.exe$' -or
    !(Test-Path "$layout\.portable") -or !(Test-Path "$layout\.headless-preview") -or
    !(Test-Path "$layout\HeadlessCounter.exe")) { throw 'Expected a disposable portable preview layout.' }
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
function Get-Counter([string]$Except) {
    $owner.Refresh()
    $hwnds = [PreviewWindows]::Hosts($owner.Id)
    if ($hwnds.Count -ne 1) { return }
    $root = [Windows.Automation.AutomationElement]::FromHandle($hwnds[0])
    if (!$root -or $root.Current.ProcessId -ne $owner.Id) { return }
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::Text)
    foreach ($text in $root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition)) {
        $id = $text.Current.AutomationId
        if ($id -like 'HeadlessSession-*' -and $id -ne "HeadlessSession-$Except" -and $text.Current.Name -match '(Running|Finished).*Counter (\d+)\s+PID (\d+)') {
            return [pscustomobject]@{ Session = $id.Substring('HeadlessSession-'.Length); State = $Matches[1]; Count = [int]$Matches[2]; Root = [int]$Matches[3] }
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

$scenarios = @('Reopen', 'Quit')
if ($WaitForExpiry) { $scenarios += 'Expiry' }
foreach ($scenario in $scenarios) {
    if (Get-Process WindowsTerminal -ErrorAction SilentlyContinue | Where-Object Path -eq $Executable) { throw 'Layout is already in use.' }
    $owner = Start-Process $Executable -WorkingDirectory $layout -PassThru
    try {
        # Get-Process can return an empty image path during initial loader work.
        # Wait on our own process handle before checking the PID and path.
        if (!$owner.WaitForInputIdle(20000)) { throw 'Preview did not initialize its message loop.' }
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
