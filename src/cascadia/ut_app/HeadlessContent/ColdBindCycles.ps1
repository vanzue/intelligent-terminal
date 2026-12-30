# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Compare the same owner in the same phase. These are process-wide Debug
# samples, not GPU memory, application CPU, a release limit or a leak proof.
function Get-WorkspaceSample([int]$Cycle, [string]$Phase) {
    Assert-Owner
    $owner.Refresh()
    $sample = [pscustomobject]@{
        Cycle=$Cycle; Phase=$Phase; Private=$owner.PrivateMemorySize64; Resident=$owner.WorkingSet64
        Handles=$owner.HandleCount; Threads=$owner.Threads.Count; Cpu=$owner.TotalProcessorTime.TotalMilliseconds
        UserObjects=[PreviewWindows]::GetGuiResources($owner.Handle, 1); GdiObjects=[PreviewWindows]::GetGuiResources($owner.Handle, 0)
    }
    Write-Host "U8 resources cycle=$Cycle phase=$Phase private=$($sample.Private) workingSet=$($sample.Resident) handles=$($sample.Handles) threads=$($sample.Threads) user=$($sample.UserObjects) gdi=$($sample.GdiObjects)"
    $sample
}

function Test-WorkspaceCycles([int]$Count, [switch]$Passive) {
    $first = Get-FirstWorkspaceShell
    $window = $first.Window
    $a = $first.Id
    $workers = @{ $a = $first.Child }
    # Do not let a one-time sidebar rollout make this a different workload.
    if ((Wait-WorkspaceMode $window 'horizontal|compact|vertical') -eq 'horizontal') {
        $revision = Get-WorkspaceRevision $window menu
        Invoke-PadAction $window 'U8Layout'
        $null = Wait-WorkspaceMode $window 'compact|vertical' $revision
        Invoke-PadAction $window "U5Activate-$a"
        $null = Wait-ShellSet $window 1 1 1 -Focus $a
    }
    Invoke-PadAction $window 'U6Right'
    $list = Wait-ShellSet $window 2 2 2
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    Confirm-ShellIdentity $list $b $workers[$b]
    $null = Wait-ShellSet $window 2 2 2 -Focus $b
    Invoke-PadAction $window 'U6KeyDown'
    $list = Wait-ShellSet $window 3 3 3
    $c = $list.Ids[2]
    $workers[$c] = Get-ShellRoot $list $c -Foreground
    Confirm-ShellIdentity $list $c $workers[$c]
    $list = Wait-ShellSet $window 3 3 3 -Focus $c
    $previous = @{}
    $samples = @()
    $retentionFailures = @()
    foreach ($id in $a,$b,$c) { $previous[$id] = Assert-SessionBinding $list $id $workers[$id] 2 ($id -ne $a) -PaneCount 3 }
    for ($i = 1; $i -le $Count; ++$i) {
        if (!$Passive -or $i -eq 1) {
            $initial = (Find-Preview 'B9Status' -Window $window).Current.HelpText
            if ($initial -notmatch ' idle=(\d+) ') { throw "No idle timer observation: $initial" }
            $idle = [int]$Matches[1]
        }
        Close-BackgroundWindow $list $workers
        $null = Get-WorkspaceSample $i 'beforeClientRelease'
        # Release unreachable UIA elements in this PowerShell driver only.
        # No trim, collection or other action is requested of the owner.
        [GC]::Collect()
        [GC]::WaitForPendingFinalizers()
        [GC]::Collect()
        Start-Sleep -Milliseconds 250
        $cold = Get-WorkspaceSample $i 'windowless'
        $samples += $cold
        $wait = [Diagnostics.Stopwatch]::StartNew()
        Start-Sleep -Milliseconds 1000
        $owner.Refresh()
        $cpu = [Math]::Round($owner.TotalProcessorTime.TotalMilliseconds - $cold.Cpu, 2)
        $elapsed = $wait.ElapsedMilliseconds
        # Match the earlier recovery-resource check: equal idle intervals on
        # the same owner. Do not hide the intervening short-interval samples.
        $long = $Count -ge 12 -and $i -in 4,$Count
        if ($long) {
            foreach ($deadline in 15,60,120) {
                if ($owner.WaitForExit([Math]::Max(0,1000*$deadline-[int]$wait.ElapsedMilliseconds))) { throw 'Owner left during idle observation.' }
                if ([PreviewWindows]::Hosts($owner.Id).Count -or ($workers.Values | Where-Object HasExited)) { throw 'Interrupted idle interval.' }
                $samples += Get-WorkspaceSample $i "idle$deadline"
            }
        }
        if ([PreviewWindows]::Hosts($owner.Id).Count -or ($workers.Values | Where-Object HasExited)) { throw 'The windowless sample was interrupted.' }
        $watch = [Diagnostics.Stopwatch]::StartNew()
        Reopen-BackgroundWindow
        if ($Passive -and $i -lt $Count) {
            # Give the destination time to paint without requesting UIA peers.
            # This wait is NOT a receipt. At the last reopen check every
            # binding/engine transition and all the old weak witnesses.
            $window = Wait-Preview 'one intermediate host' {
                $windows = [PreviewWindows]::Hosts($owner.Id)
                if ($windows.Count -eq 1) { $windows[0] }
            }
            if ($owner.WaitForExit(1800)) { throw 'Owner exited during passive sampling.' }
            $list = [pscustomobject]@{ Window=$window }
            $samples += Get-WorkspaceSample $i 'attached'
            Write-Host "U8 passive cycle=$i no intermediate UIA enumeration"
            continue
        }
        $window = Wait-Workspace 3 -Expanded
        $list = Wait-ShellSet $window 3 3 3 -Focus $c
        $ready = $watch.ElapsedMilliseconds
        $item = Find-Preview 'B9Status' -Window $window
        $lifetime = $item.Current.ItemStatus
        $end = $item.Current.HelpText
        $item = $null
        Write-Host "U8 lifetime cycle=$i $lifetime"
        $expected = "headers=$i tracked=$($i*3) pages=0 tabs=0 panes=0 leaves=0 views=0 hosts=0 workspaces=0"
        if ($lifetime -notmatch '^records=3 cells=[1-9][0-9]* ' -or !$lifetime.EndsWith($expected)) { $retentionFailures += $lifetime }
        if ($end -notmatch ' idle=(\d+) ') { throw "Missing idle observation: $end" }
        $ticks = [int]$Matches[1] - $idle
        if ((!$long -and $ticks) -or ($long -and $ticks -notin 3,4)) { throw "Unexpected polling while windowless: $initial -> $end" }
        $generation = 2 * ($i+1)
        foreach ($id in $a,$b,$c) {
            $actual = Assert-SessionBinding $list $id $workers[$id] $generation $false -PaneCount 3
            $last = $previous[$id]
            if ($actual.tab -eq $last.tab -or $actual.content -ne $last.content -or [long]$actual.cookie -le [long]$last.cookie) { throw 'Stale view or replacement terminal.' }
            if ($actual.tab -ne $previous[$a].tab -and $id -ne $a) { throw 'The group no longer shares a tab.' }
            $previous[$id] = $actual
        }
        Assert-WorkspaceEdge $a $b
        Assert-WorkspaceEdge $b $c -Below
        $samples += Get-WorkspaceSample $i 'attached'
        Write-Host "U8 live cycle=$i generation=$generation ownerCpuMs=$cpu sampleMs=$elapsed handoffToUiaMs=$ready quietTicks=$ticks"
    }
    foreach ($id in $a,$b,$c) { Confirm-ShellIdentity $list $id $workers[$id] }
    foreach ($id in $c,$b,$a) {
        Invoke-PadAction $window "B9Detach-$id"
        Wait-Preview 'a detached client' { (Find-Preview "B9Show-$id").Current.IsEnabled } | Out-Null
    }
    $list = Wait-BackgroundList 3
    foreach ($id in $c,$b,$a) { $list = Stop-BackgroundPad $list $workers $id }
    Wait-Preview 'last registry reservation and all charged storage released' {
        (Find-Preview 'B9Status' -Window $window).Current.ItemStatus.StartsWith('records=0 cells=0 rowBytes=0 imageBytes=0')
    } | Out-Null
    Close-WorkspaceHome $window
    if ($retentionFailures.Count) { throw "Live placement or retirement failed on $($retentionFailures.Count) reentries: $($retentionFailures[-1])" }
    if ($Count -ge 12) {
        $pair = @($samples | Where-Object Phase -eq 'idle120')
        if ($pair.Count -ne 2) { throw 'Missing matched idle samples.' }
        foreach ($metric in 'Private','Handles','Threads','UserObjects','GdiObjects') {
            Write-Host "U8 matched idle $metric $($pair[0].$metric) -> $($pair[1].$metric)"
        }
    }
    # Avoid first-use allocation noise. Compare each later quiet sample to
    # the high water of cycles 2-4; these are deliberately coarse tripwires.
    $warm = $samples | Where-Object { $_.Phase -eq 'windowless' -and $_.Cycle -in 2,3,4 }
    $late = $samples | Where-Object { $_.Phase -eq 'windowless' -and $_.Cycle -gt 4 }
    foreach ($metric in 'Private','Handles','Threads') {
        $high = ($warm | Measure-Object $metric -Maximum).Maximum
        $delta = ($late | Measure-Object $metric -Maximum).Maximum - $high
        $limit = @{ Private=64MB; Handles=32; Threads=12 }[$metric]
        Write-Host "U8 windowless $metric warmMax=$high peakDelta=$delta limit=$limit"
        if ($delta -gt $limit) { throw "Windowless $metric grew beyond the regression threshold." }
    }
}
