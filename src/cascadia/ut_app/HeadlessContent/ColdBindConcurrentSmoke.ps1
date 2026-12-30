# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# One freshly staged owner. Every lookup below carries both the owning HWND
# and the requested session GUID. No desktop input or clipboard operations.
function Test-ShellViewLabel([IntPtr]$Window, [string]$Session, $View, [string]$Cookie, [string]$Title) {
    # UIA enumerates a label and its TermControl in separate calls. Bracket
    # the name read with the same binding and element, not just the GUID
    # (a replacement view deliberately reuses the same automation ID).
    $row = Find-Preview "B9Row-$Session" -Window $Window
    if (!$row -or !$row.Current.HelpText.EndsWith(" cookie=$Cookie")) { return $false }
    $name = $View.Current.Name
    $current = Find-ShellControl $Session $Window
    if (!$current -or ![Windows.Automation.Automation]::Compare($View,$current)) { return $false }
    $row = Find-Preview "B9Row-$Session" -Window $Window
    if (!$row -or !$row.Current.HelpText.EndsWith(" cookie=$Cookie")) { return $false }
    if ($name -ne $Title) { throw "Incorrect accessible shell name. window=$Window session=$Session cookie=$Cookie expected='$Title' seen='$name'" }
    return $true
}

function Wait-ShellSet([IntPtr]$Window, [int]$Count, [int]$Local, [int]$OnScreen,
                       [string]$Focus = '', [string]$Hidden = '', [int]$Remote = 0, [string[]]$Deferred = @()) {
    Wait-Preview "U5 sessions=$Count bound=$Local on-screen=$OnScreen remote=$Remote focus=$Focus" {
        $heading = (Find-Preview 'B9Status' -Window $Window).Current.Name
        if ($heading -match '失败|未就绪') { throw $heading }
        if (!$heading -or !$heading.Contains("$Count/3")) { return }
        $root = [Windows.Automation.AutomationElement]::FromHandle($Window)
        if (!$root -or $root.Current.ProcessId -ne $owner.Id) { return }
        $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::Text)
        $rows = @{}
        $peers = @{}
        $bound = $visible = $away = 0
        $cookies = [Collections.Generic.HashSet[string]]::new()
        foreach ($label in $root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition)) {
            $item = $label.Current
            if ($item.AutomationId -notlike 'B9Row-*' -or $item.ProcessId -ne $owner.Id) { continue }
            $key = $item.AutomationId.Substring(6)
            if ([guid]$key -eq [guid]::Empty -or $rows.ContainsKey($key)) { throw 'Invalid session row.' }
            if ($item.Name -match '已结束') { throw "Unexpected shell exit: $($item.Name)" }
            if ($item.Name -notmatch '^PowerShell (\d+)\s+·\s+(后台运行|已连接|另一窗口已打开|已隐藏|其他标签)\s+·\s+PID (\d+)') { return }
            $number = [int]$Matches[1]; $state = $Matches[2]; $client = [int]$Matches[3]
            $view = Find-ShellControl $key $Window
            if ($state -eq '另一窗口已打开') {
                ++$away
                if ($view -or (Find-Preview "B9Detach-$key" -Window $Window) -or (Find-Preview "B9Stop-$key" -Window $Window).Current.IsEnabled) { return }
            } elseif ($state -eq '后台运行') {
                if ($view) { return }
            } else {
                ++$bound
                if (($state -eq '已隐藏') -ne ($key -eq $Hidden)) { return }
                if ($key -in $Deferred) {
                    if (!$workspaceLab -or $view -or $item.HelpText -notmatch '^deferred=true binding=\d+ content=\d+ .+cookie=(\d+)$') { return }
                } elseif ($item.HelpText -notmatch 'visible=00000000 .+starts=1 grids=1 .+cookie=(\d+)$') { return }
                $cookie = $Matches[1]
                if (!$cookies.Add($cookie)) { throw 'Two presentations share a callback cookie.' }
                if ($view) {
                    ++$visible
                    if ($state -eq '已隐藏' -or $item.HelpText -notmatch 'settled=true') { return }
                    $title = if ($workspaceLab) { "PowerShell $number" } else { "U5 · PowerShell $number" }
                    $peers[$key] = [pscustomobject]@{ View=$view; Cookie=$cookie; Title=$title }
                }
                if ($Focus -and (($key -eq $Focus) -ne $item.HelpText.Contains('focused=true'))) { return }
            }
            if ($state -ne '后台运行' -and ((Find-Preview "B9Show-$key" -Window $Window) -or (Find-Preview "B9Split-$key" -Window $Window))) { return }
            $rows[$key] = [pscustomobject]@{ Client=$client; State=$state; Number=$number; Presentation=$item.HelpText; Visible=[bool]$view }
        }
        if ($rows.Count -ne $Count -or $bound -ne $Local -or $visible -ne $OnScreen -or $away -ne $Remote) { return }
        if ($Focus -and (!$rows[$Focus].Visible -or !(Find-Preview "B9Sample-$Focus" -Window $Window).Current.IsEnabled)) { return }
        foreach ($key in $peers.Keys) {
            $peer = $peers[$key]
            if (!(Test-ShellViewLabel $Window $key $peer.View $peer.Cookie $peer.Title)) { return }
        }
        [pscustomobject]@{ Window=$Window; Rows=$rows; Ids=@($rows.Keys | Sort-Object { $rows[$_].Number }) }
    }
}

function Confirm-ShellIdentity($List, [string]$Session, $Child) {
    if ($List.Rows[$Session].Client -ne $Child.Id -or $Child.HasExited) { throw 'Shell process changed.' }
    $identity = 'U2-READY-' + $Child.Id + '-' + ([guid]$Session).ToString('D') + '-Workspace-65001'
    $null = Wait-ShellText $identity -Prompt -Session $Session -Window $List.Window
    Write-Host "$(if ($workspaceLab) { 'U7' } else { 'U5' }) owner=$($owner.Id) window=$($List.Window) session=$Session PID=$($Child.Id)"
}

function Assert-SeparateInput([string]$Session, [string]$OtherStamp) {
    $view = Find-ShellControl $Session
    $text = $view.GetCurrentPattern([Windows.Automation.TextPattern]::Pattern).DocumentRange.GetText(32768)
    if (!$text -or $text.Contains($OtherStamp)) { throw 'Runspace output reached a different view.' }
}

function Test-PeerShellSplit {
    $window = (Wait-BackgroundList 0).Window
    Invoke-ForegroundPlus $window
    $list = Wait-ShellSet $window 1 1 1
    $a = $list.Ids[0]
    $workers = @{ $a = Get-ShellRoot $list $a -Foreground }
    Confirm-ShellIdentity $list $a $workers[$a]
    Invoke-PadAction $window 'B9Start'
    $list = Wait-ShellSet $window 2 1 1 -Focus $a
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b
    Invoke-PadAction $window "B9Split-$b"
    $list = Wait-ShellSet $window 2 2 2 -Focus $b
    $left = Assert-SessionBinding $list $a $workers[$a] 2 $false -PaneCount 2
    $right = Assert-SessionBinding $list $b $workers[$b] 2 $true
    if ($left.tab -ne $right.tab -or $left.content -eq $right.content -or $left.leaf -eq $right.leaf -or $right.anchor -ne $a) { throw 'Wrong managed peer placement.' }
    Confirm-ShellIdentity $list $b $workers[$b]
    $work = @{}; $stamp = @{}; $later = @{}
    try {
        foreach ($key in $a,$b) {
            $work[$key] = New-ShellBarrier $key H
            $later[$key] = New-ShellBarrier $key W
            Invoke-PadAction $window "U5Activate-$key"
            $null = Wait-ShellSet $window 2 2 2 -Focus $key
            Invoke-PadAction $window "B9Sample-$key"
            $receipt = Wait-ShellText 'U2-WAIT-H-40-[a-f0-9]{32}' -Session $key
            $stamp[$key] = $receipt.Substring($receipt.Length - 32)
        }
        if ($stamp[$a] -eq $stamp[$b]) { throw 'Two shells returned the same runspace marker.' }
        Assert-SeparateInput $a $stamp[$b]
        Assert-SeparateInput $b $stamp[$a]
        $beforeA = Wait-ShellGrid $a
        $beforeB = Wait-ShellGrid $b
        $gate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U5.$a.resize")
        try {
            Suspend-ShellResize $list $a $beforeA $gate
            $smallB = Wait-ShellGrid $b $beforeB -1
            Confirm-ShellSize $work[$b] H 1 $smallB $b
            if ((Find-Preview "B9Row-$a").Current.HelpText -notmatch 'paused=true') { throw 'The size barrier was not held.' }
            Write-Host 'U5 peer B repainted and acknowledged its size while A was parked.'
        } finally { $null = $gate.Set(); $gate.Dispose() }
        $smallA = Wait-ShellGrid $a $beforeA -1
        Confirm-ShellSize $work[$a] H 1 $smallA $a
        Resize-ShellWindow $list $smallA 20 4
        $null = Wait-ShellGrid $a $smallA 1
        $null = Wait-ShellGrid $b $smallB 1
        $partial = [regex]::Escape("`$u2Text='中文'")
        foreach ($key in $a,$b) {
            Resume-ShellWork $work[$key]
            $null = Wait-ShellText "U2-DONE-H-41-$($stamp[$key])" -Prompt -Session $key
            Invoke-PadAction $window "U5Activate-$key"
            $null = Wait-ShellSet $window 2 2 2 -Focus $key
            Invoke-PadAction $window "B9Sample-$key"
            $null = Wait-ShellText $partial -Session $key
        }
        Invoke-SplitHeader Hide $window -Number 1
        $list = Wait-ShellSet $window 2 2 1 -Hidden $a
        $null = Wait-ShellText $partial -Session $b
        Invoke-PadAction $window "B9Restore-$a"
        $list = Wait-ShellSet $window 2 2 2 -Focus $a
        $null = Assert-SessionBinding $list $a $workers[$a] 2 $false -PaneCount 2
        $null = Assert-SessionBinding $list $b $workers[$b] 2 $true
        Close-BackgroundWindow $list $workers
        Reopen-BackgroundWindow
        $list = Wait-BackgroundList 2
        Invoke-PadAction $list.Window "B9Show-$b"
        $list = Wait-BackgroundList 2 $b
        $window = $list.Window
        Invoke-PadAction $window "B9Split-$a"
        $list = Wait-ShellSet $window 2 2 2 -Focus $a
        $newA = Assert-SessionBinding $list $a $workers[$a] 4 $true
        $newB = Assert-SessionBinding $list $b $workers[$b] 4 $false -PaneCount 2
        if ($newA.content -ne $left.content -or $newB.content -ne $right.content -or $newA.anchor -ne $b -or $newA.tab -eq $left.tab) { throw 'A reattachment replaced the shell or reused the original target.' }
        foreach ($key in $a,$b) {
            $null = Wait-ShellText $partial -Session $key
            Invoke-PadAction $window "U5Activate-$key"
            $null = Wait-ShellSet $window 2 2 2 -Focus $key
            Invoke-PadAction $window "B9Sample-$key"
            $null = Wait-ShellText "U2-WAIT-W-41-$($stamp[$key])" -Session $key
            Resume-ShellWork $later[$key]
            $null = Wait-ShellText "U2-DONE-W-42-$($stamp[$key])" -Prompt -Session $key
        }
        Assert-SeparateInput $a $stamp[$b]
        Assert-SeparateInput $b $stamp[$a]
        Write-Host 'U5 zero-window handoff reversed the split and preserved two unfinished PSReadLine inputs.'
        # Detaching the original root must remove just that leaf, not the tab.
        Invoke-SplitHeader Detach $window -Number 2
        $list = Wait-ShellSet $window 2 1 1
        $null = Assert-SessionBinding $list $a $workers[$a] 4 $true -Promoted
        Invoke-PadAction $window "U4Menu-$a"
        Invoke-PadAction $window 'TabDetach'
        $list = Wait-BackgroundList 2
        Invoke-PadAction $window "B9Show-$b"
        $list = Wait-BackgroundList 2 $b
        Invoke-PadAction $window "B9Split-$a"
        $list = Wait-ShellSet $window 2 2 2 -Focus $a
        $survivor = Assert-SessionBinding $list $b $workers[$b] 6 $false -PaneCount 2
        $later['finish'] = New-ShellBarrier $a X
        Invoke-PadAction $window "B9Sample-$a"
        $check = "U2-CHECK-中文-42-nested-$($stamp[$a])"
        $null = Wait-ShellText $check -Session $a -Prompt
        Invoke-PadAction $window "B9Sample-$a"
        $null = Wait-ShellText "U2-WAIT-X-42-$($stamp[$a])" -Session $a
        Resume-ShellWork $later['finish']
        if (!$workers[$a].WaitForExit(12000) -or $workers[$a].ExitCode -ne 37) { throw 'Expected exit 37 on A only.' }
        $workers.Remove($a)
        Invoke-PadAction $window "U2Review-$a"
        Wait-Preview 'sealed A and live B together' {
            $text = (Find-Preview 'U2FinalText').Current.Name
            if (!$text) { return }
            if ($text.Contains($stamp[$b])) { throw 'The final screen included its live sibling.' }
            $text.Contains($check) -and $text.Contains("U2-DONE-X-43-$($stamp[$a])") -and (Find-ShellControl $b)
        } | Out-Null
        Invoke-PadAction $window "U2Remove-$a"
        $list = Wait-ShellSet $window 1 1 1
        $after = Assert-SessionBinding $list $b $workers[$b] 6 $false
        if ($after.cookie -ne $survivor.cookie -or $after.leaf -ne $survivor.leaf) { throw 'Final inspection replaced the live peer.' }
        $null = Wait-ShellText "U2-DONE-W-42-$($stamp[$b])" -Session $b -Prompt
        Write-Host 'U5 exit 37, sealed result and removal of A left B connected.'
        $list = Stop-BackgroundPad $list $workers $b
    } finally {
        foreach ($phase in @($work.Values) + @($later.Values)) {
            foreach ($signal in $phase.Values) { $signal.Dispose() }
        }
    }
    if (![PreviewWindows]::CloseHost($owner.Id, $window)) { throw 'Could not close the peer guide.' }
}

function Test-ParallelShellTabs {
    $window = (Wait-BackgroundList 0).Window
    $workers = @{}
    foreach ($n in 1..3) {
        Invoke-ForegroundPlus $window
        $list = Wait-ShellSet $window $n $n 1
        $key = $list.Ids[$n - 1]
        $workers[$key] = Get-ShellRoot $list $key -Foreground
        Confirm-ShellIdentity $list $key $workers[$key]
    }
    $a, $b, $c = $list.Ids
    if ((Find-Preview 'B9Start').Current.IsEnabled) { throw 'Admitted a fourth record.' }
    Invoke-ForegroundPlus $window
    Wait-Preview 'fourth native request rejected' { (Find-Preview 'B9Status').Current.Name -match '当前无法新建' } | Out-Null
    $tabs = @{}
    foreach ($key in $a,$b,$c,$a) {
        Invoke-PadAction $window "U5Activate-$key"
        $list = Wait-ShellSet $window 3 3 1 -Focus $key
        $view = Assert-SessionBinding $list $key $workers[$key] 2 $false
        $tabs[$view.tab] = $key
        $null = Wait-ShellText "U2-READY-$($workers[$key].Id)-" -Prompt -Session $key
    }
    if ($tabs.Count -ne 3) { throw 'Three clients did not get three distinct tabs.' }
    Invoke-PadAction $window "B9Stop-$b"
    Wait-Preview 'selective termination of an inactive tab' { (Find-Preview "B9Stop-$b").Current.Name -eq '确认终止' } | Out-Null
    Invoke-PadAction $window "B9Stop-$b"
    if (!$workers[$b].WaitForExit(12000)) { throw 'Inactive shell stayed live.' }
    $workers.Remove($b)
    $list = Wait-ShellSet $window 2 2 1
    foreach ($key in $a,$c) { $null = Assert-SessionBinding $list $key $workers[$key] 2 $false }
    Close-BackgroundWindow $list $workers
    Reopen-BackgroundWindow
    $list = Wait-BackgroundList 2
    $list = Stop-BackgroundPad $list $workers $a
    $list = Stop-BackgroundPad $list $workers $c
    Write-Host 'U5 three tabs, independent focus, inactive termination and two-view window close verified.'
    if (![PreviewWindows]::CloseHost($owner.Id, $list.Window)) { throw 'Could not close the tabs guide.' }
}

function Test-ParallelShellWindows {
    $first = (Wait-BackgroundList 0).Window
    Invoke-ForegroundPlus $first
    $list = Wait-ShellSet $first 1 1 1
    $a = $list.Ids[0]
    $workers = @{ $a = Get-ShellRoot $list $a -Foreground }
    Confirm-ShellIdentity $list $a $workers[$a]
    Invoke-PadAction $first 'B9Start'
    $list = Wait-ShellSet $first 2 1 1
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b
    $handoff = Start-Process $Executable -WorkingDirectory $layout -ArgumentList '-w','new' -PassThru
    if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Second-window handoff failed.' }
    $second = Wait-Preview 'second window in the same owner' {
        $windows = [PreviewWindows]::Hosts($owner.Id)
        if ($windows.Count -eq 2) { $windows | Where-Object { $_ -ne $first } }
    }
    $null = Wait-ShellSet $second 2 0 0 -Remote 1
    Invoke-PadAction $first "B9Stop-$b"
    Wait-Preview 'background confirmation scoped to window A' {
        (Find-Preview "B9Stop-$b" -Window $first).Current.Name -eq '确认终止' -and (Find-Preview "B9Stop-$b" -Window $second).Current.Name -eq '终止'
    } | Out-Null
    Invoke-PadAction $second "B9Show-$b"
    $list = Wait-ShellSet $second 2 1 1 -Remote 1
    if ((Find-Preview "B9Stop-$b" -Window $first).Current.Name -ne '终止') { throw 'An old confirmation followed a new binding.' }
    Confirm-ShellIdentity $list $b $workers[$b]
    $before = Assert-SessionBinding $list $b $workers[$b] 2 $false
    $null = Wait-ShellSet $first 2 1 1 -Remote 1
    if (![PreviewWindows]::CloseHost($owner.Id, $first)) { throw 'Could not close first window.' }
    Wait-Preview 'one remaining owned window' { [PreviewWindows]::Hosts($owner.Id).Count -eq 1 } | Out-Null
    $list = Wait-ShellSet $second 2 1 1
    $after = Assert-SessionBinding $list $b $workers[$b] 2 $false
    if ($before.cookie -ne $after.cookie -or $before.leaf -ne $after.leaf -or $workers[$a].HasExited) { throw 'Closing A affected B or killed A.' }
    Invoke-PadAction $second "B9Split-$a"
    $list = Wait-ShellSet $second 2 2 2 -Focus $a
    $moved = Assert-SessionBinding $list $a $workers[$a] 4 $true
    if ($moved.anchor -ne $b) { throw 'Cross-window attach used an unrelated pane.' }
    Confirm-ShellIdentity $list $a $workers[$a]
    Invoke-SplitHeader Close $second -Number 2
    if (!$workers[$b].WaitForExit(12000)) { throw 'Closing the original root did not terminate it.' }
    $workers.Remove($b)
    $list = Wait-ShellSet $second 1 1 1
    $null = Assert-SessionBinding $list $a $workers[$a] 4 $true -Promoted
    $list = Stop-BackgroundPad $list $workers $a
    Write-Host 'U5 closing one window kept the other binding; closing a root preserved its promoted sibling.'
    if (![PreviewWindows]::CloseHost($owner.Id, $second)) { throw 'Could not close second guide.' }
}
