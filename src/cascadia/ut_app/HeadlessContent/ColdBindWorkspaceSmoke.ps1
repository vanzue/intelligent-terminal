# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Workspace cases are dot-sourced only by the disposable PowerShell driver.
# UIA invokes the owned controls. No system input, clipboard or user shell.
function Get-WorkspaceButton([IntPtr]$Window) {
    # Reject an ambiguous transition instead of guessing by tree order or
    # clicking the stale peer from another XAML island.
    $buttons = @(foreach ($id in 'U6Sessions','U8VerticalSessions','U8RailSessions') {
        $entry = Find-Preview $id -Window $Window
        if ($entry) { $entry }
    })
    if ($buttons.Count -eq 1) { $buttons[0] }
}

function Wait-Workspace([int]$Count, [int]$Tabs = 1, [Alias('Home')][switch]$Landing, [switch]$Expanded, [IntPtr]$Window = [IntPtr]::Zero) {
    $expect = "tabs=$Tabs home=$($Landing.IsPresent.ToString().ToLowerInvariant()) expanded=$(($Expanded -or $Landing).ToString().ToLowerInvariant()) "
    $clock = [Diagnostics.Stopwatch]::StartNew()
    Wait-Preview "U8 $Count/3 $expect" {
        $hosts = [PreviewWindows]::Hosts($owner.Id)
        if (!$hosts.Count) { return }
        $target = if ($Window -ne [IntPtr]::Zero) { $Window } else { $hosts[0] }
        if ($Window -eq [IntPtr]::Zero -and $hosts.Count -ne 1) { throw 'Specify the intended workspace window.' }
        $bar = Find-Preview 'B9Status' -Window $target
        $label = if ($bar) { $bar } else { Get-WorkspaceButton $target }
        if (!$label) { return }
        $heading = $label.Current.Name
        $facts = $label.Current.HelpText
        if ($heading -match '失败|未就绪' -or (!$Landing -and $heading -match '布局未恢复|布局空间不足') -or $clock.Elapsed.TotalSeconds -gt 18) { throw "U8 did not settle: $heading $facts" }
        if ($heading -notmatch "^U8 .* $Count/3" -or !$facts.StartsWith($expect) -or !$facts.Contains(' changing=false ')) { return }
        if ([bool]$bar -ne ($Expanded -or $Landing) -or (!$Landing -and !$facts.Contains('ready=true'))) { return }
        if ([bool](Find-Preview 'U6Home' -Window $target) -ne $Landing.IsPresent) { return }
        if (Get-Process ColdBindPad -ErrorAction SilentlyContinue | Where-Object Path -eq "$layout\ColdBindPad.exe") { throw 'Workspace launched a guide process.' }
        $target
    }
}

function Get-FirstWorkspaceShell {
    $window = Wait-Workspace 1
    $view = Find-ShellControl
    if (!$view -or $view.Current.Name -ne 'PowerShell 1') { throw 'The first foreground tab is not PowerShell 1.' }
    $id = $view.Current.AutomationId.Substring('U5Shell-'.Length)
    if (Find-Preview "B9Row-$id" -Window $window) { throw 'The compact workspace exposed the full list.' }
    Invoke-PadAction $window 'U6Sessions'
    $null = Wait-Workspace 1 -Expanded
    $list = Wait-ShellSet $window 1 1 1 -Focus $id
    $child = Get-ShellRoot $list $id -Foreground
    Confirm-ShellIdentity $list $id $child
    $binding = Assert-SessionBinding $list $id $child 2 $false
    if ($binding.content -ne '1') { throw 'Another terminal was registered before the initial workspace shell.' }
    Wait-Preview 'the active client and a bounded remaining lifetime' {
        (Find-Preview 'B9Status' -Window $window).Current.Name -match "PID $($child.Id)\s+·\s+剩余 \d+:\d{2}"
    } | Out-Null
    Write-Host "U8 first tab owner=$($owner.Id) HWND=$window PID=$($child.Id) id=$id content=$($binding.content) without a guide"
    [pscustomobject]@{ Window=$window; Id=$id; Child=$child; Binding=$binding; List=$list }
}

function Close-WorkspaceHome([IntPtr]$Window) {
    $null = Wait-Workspace 0 -Home -Window $Window
    if (![PreviewWindows]::CloseHost($owner.Id, $Window)) { throw 'Could not close the empty workspace.' }
}

function Test-WorkspaceResume([switch]$ExitWithPeer) {
    $first = Get-FirstWorkspaceShell
    $id = $first.Id
    $workers = @{ $id = $first.Child }
    $phases = @{}
    try {
        foreach ($phase in 'H','W','X') { $phases[$phase] = New-ShellBarrier $id $phase }
        Invoke-PadAction $first.Window "B9Sample-$id"
        $receipt = Wait-ShellText 'U2-WAIT-H-40-[a-f0-9]{32}' -Session $id
        $stamp = $receipt.Substring($receipt.Length - 32)
        Resume-ShellWork $phases.H
        $null = Wait-ShellText "U2-DONE-H-41-$stamp" -Prompt -Session $id
        Invoke-PadAction $first.Window "B9Sample-$id"
        $partial = [regex]::Escape("`$u2Text='中文'")
        $null = Wait-ShellText $partial -Session $id
        Close-BackgroundWindow $first.List $workers
        Reopen-BackgroundWindow
        $next = Wait-Workspace 1
        # Do not click a session row: the exact single shell should be present.
        $null = Wait-ShellText $partial -Session $id
        Invoke-PadAction $next 'U6Sessions'
        $list = Wait-ShellSet $next 1 1 1 -Focus $id
        $second = Assert-SessionBinding $list $id $first.Child 4 $false
        if ($second.content -ne $first.Binding.content -or $second.tab -eq $first.Binding.tab) { throw 'Incorrect singleton rebind.' }
        Invoke-PadAction $next "B9Sample-$id"
        $null = Wait-ShellText "U2-WAIT-W-41-$stamp" -Session $id
        Close-BackgroundWindow $list $workers
        Resume-ShellWork $phases.W
        Reopen-BackgroundWindow
        $last = Wait-Workspace 1
        $null = Wait-ShellText "U2-DONE-W-42-$stamp" -Prompt -Session $id
        Invoke-PadAction $last 'U6Sessions'
        $list = Wait-ShellSet $last 1 1 1 -Focus $id
        $third = Assert-SessionBinding $list $id $first.Child 6 $false
        if ($third.content -ne $first.Binding.content -or $third.tab -eq $second.tab) { throw 'A later reopen changed the content.' }
        Invoke-PadAction $last "B9Sample-$id"
        $check = "U2-CHECK-中文-42-nested-$stamp"
        $null = Wait-ShellText $check -Session $id -Prompt
        if ($ExitWithPeer) {
            Invoke-PadAction $last 'U6Right'
            $list = Wait-ShellSet $last 2 2 2
            $peer = $list.Ids[1]
            $workers[$peer] = Get-ShellRoot $list $peer -Foreground
            Confirm-ShellIdentity $list $peer $workers[$peer]
            Invoke-PadAction $last "U5Activate-$id"
            $list = Wait-ShellSet $last 2 2 2 -Focus $id
        }
        Invoke-PadAction $last "B9Sample-$id"
        $null = Wait-ShellText "U2-WAIT-X-42-$stamp" -Session $id
        if ($ExitWithPeer) { Close-BackgroundWindow $list $workers }
        Resume-ShellWork $phases.X
        if (!$first.Child.WaitForExit(10000) -or $first.Child.ExitCode -ne 37) { throw 'Expected natural exit of the singleton.' }
        $workers.Remove($id)
        if (!$ExitWithPeer) {
            $null = Wait-Workspace 1 -Home
            Close-BackgroundWindow $list $workers
        }
        Reopen-BackgroundWindow
        $final = Wait-Workspace (1 + [int]$ExitWithPeer.IsPresent) -Home
        if ($ExitWithPeer -and (!(Find-Preview 'B9Status').Current.Name.Contains('布局未恢复') -or (Find-Preview 'U7Retry'))) {
            throw 'A stale plan was not discarded after a member exited.'
        }
        if ((Find-ShellControl) -or (Find-Preview "B9Show-$id")) { throw 'A sealed session offered a new binding.' }
        Invoke-PadAction $final "U2Review-$id"
        Wait-Preview 'the sealed singleton result instead of a replacement' {
            $text = (Find-Preview 'U2FinalText').Current.Name
            $text -and $text.Contains($check) -and $text.Contains("U2-DONE-X-43-$stamp")
        } | Out-Null
        Invoke-PadAction $final "U2Remove-$id"
        if ($ExitWithPeer) {
            $list = Wait-BackgroundList 1
            if ($list.Rows[$peer].Client -ne $workers[$peer].Id) { throw 'The surviving peer was replaced.' }
            Invoke-PadAction $final "B9Show-$peer"
            $null = Wait-Workspace 1
            Invoke-PadAction $final 'U6Sessions'
            $list = Wait-ShellSet $final 1 1 1 -Focus $peer
            $null = Assert-SessionBinding $list $peer $workers[$peer] 4 $false
            Confirm-ShellIdentity $list $peer $workers[$peer]
            $null = Stop-BackgroundPad $list $workers $peer
            Write-Host 'U7 windowless exit 37 preserved the sealed result and left the live peer unclaimed.'
        } else {
            Write-Host "U6 singleton PID=$($first.Child.Id) binding=2->4->6; partial Chinese, windowless 42, exit 37 and sealed-only reentry verified."
        }
        Close-WorkspaceHome $final
    } finally {
        foreach ($phase in $phases.Values) { foreach ($event in $phase.Values) { $event.Dispose() } }
    }
}

function Assert-WorkspaceEdge([string]$Anchor, [string]$Child, [switch]$Below) {
    Wait-Preview 'the correct split edge and non-overlapping client rectangles' {
        $a = (Find-ShellControl $Anchor).Current.BoundingRectangle
        $b = (Find-ShellControl $Child).Current.BoundingRectangle
        if (!$a -or !$b -or $a.Width -le 0 -or $a.Height -le 0 -or $b.Width -le 0 -or $b.Height -le 0) { return }
        if ($Below) { return $b.Top -ge $a.Bottom -and $b.Left -lt $a.Right -and $b.Right -gt $a.Left }
        $b.Left -ge $a.Right -and $b.Top -lt $a.Bottom -and $b.Bottom -gt $a.Top
    } | Out-Null
}

function Test-WorkspaceAdmission {
    $first = Get-FirstWorkspaceShell
    $a = $first.Id
    $window = $first.Window
    $workers = @{ $a = $first.Child }
    $grid = Wait-ShellGrid $a
    if ($grid.Rows -le 14) { throw 'The smoke window must initially allow a down split.' }
    $gate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U4.$($owner.Id).split")
    try {
        # A layout-only change keeps the same anchor: remeasure, not just
        # revalidate the ID. Never create a shell for a known impossible fit.
        $null = $gate.Reset()
        Invoke-PadAction $window 'U6Down'
        Wait-Preview 'admitted down split before sizing' { (Find-Preview 'B9Status').Current.HelpText.Contains("target=$a queued=true") } | Out-Null
        Resize-ShellWindow $first.List $grid 0 (10 - $grid.Rows)
        Wait-Preview 'a settled but too short selected pane' {
            $facts = (Find-Preview "B9Row-$a").Current.HelpText
            $facts -match 'grid=\d+x(\d+) .*settled=true' -and [int]$Matches[1] -le 11
        } | Out-Null
        $null = $gate.Set()
        Wait-Preview 'split delivery after the shrink' { (Find-Preview 'B9Status').Current.HelpText.EndsWith('queued=false') } | Out-Null
        $heading = (Find-Preview 'B9Status').Current.Name
        if (!$heading.Contains('1/3') -or !$heading.Contains('空间不足') -or (Find-Preview 'U6Down').Current.IsEnabled) {
            throw "An undersized request was not rejected before launch: $heading"
        }
        $clients = @(Get-CimInstance Win32_Process -Filter "Name='pwsh.exe' AND ParentProcessId=$($owner.Id)" -Property ProcessId)
        if ($clients.Count -ne 1 -or $clients[0].ProcessId -ne $first.Child.Id) { throw 'Refusal launched a second client.' }
        Resize-ShellWindow $first.List $grid 0 ($grid.Rows - 10)
        Wait-Preview 'recovered down split eligibility' { (Find-Preview 'U6Down').Current.IsEnabled } | Out-Null
        Invoke-PadAction $window 'U6Right'
        $list = Wait-ShellSet $window 2 2 2
        $b = $list.Ids[1]
        if ($list.Rows[$b].Number -ne 2) { throw 'An impossible split consumed a shell number.' }
        $workers[$b] = Get-ShellRoot $list $b -Foreground
        $null = Wait-ShellSet $window 2 2 2 -Focus $b
        $null = $gate.Reset()
        Invoke-PadAction $window 'U6Down'
        Wait-Preview 'split captured on the right' { (Find-Preview 'B9Status').Current.HelpText.Contains("target=$b queued=true") } | Out-Null
        Invoke-SplitHeader Activate $window -Number 1
        Wait-Preview 'selection changed to the left' { (Find-Preview 'B9Status').Current.HelpText.Contains("target=$a queued=true") } | Out-Null
        $null = $gate.Set()
        Wait-Preview 'stale new split refused before launch' { (Find-Preview 'B9Status').Current.Name.Contains('目标窗格已改变') } | Out-Null
        $list = Wait-ShellSet $window 2 2 2 -Focus $a
        $null = Assert-SessionBinding $list $a $workers[$a] 2 $false -PaneCount 2
        $before = Assert-SessionBinding $list $b $workers[$b] 2 $true
        $oldView = Find-ShellControl $b $window
        Invoke-PadAction $window "B9Stop-$b"
        Wait-Preview 'armed row' { (Find-Preview "B9Stop-$b").Current.Name -eq '确认终止' } | Out-Null
        Invoke-PadAction $window 'U6Sessions'
        $null = Wait-Workspace 2
        Invoke-PadAction $window 'U6Sessions'
        $null = Wait-Workspace 2 -Expanded
        if ((Find-Preview "B9Stop-$b").Current.Name -ne '终止') { throw 'Hiding the drawer retained an armed stop.' }
        Invoke-PadAction $window "B9Detach-$b"
        $null = Wait-ShellSet $window 2 1 1
        Invoke-PadAction $window "B9Split-$b"
        $list = Wait-ShellSet $window 2 2 2 -Focus $b
        $after = Assert-SessionBinding $list $b $workers[$b] 4 $true
        if ($after.content -ne $before.content -or $after.cookie -eq $before.cookie -or
            (Test-ShellViewLabel $window $b $oldView $before.cookie 'PowerShell 2')) { throw 'Retired presentation survived a same-ID rebind.' }
        Write-Host "U6 rejected retired UIA observation for $b cookie=$($before.cookie)->$($after.cookie)"
        Invoke-PadAction $window "B9Detach-$b"
        $null = Wait-ShellSet $window 2 1 1
        Invoke-PadAction $window "B9Detach-$a"
        $null = Wait-Workspace 2 -Home
        $list = Wait-BackgroundList 2
        foreach ($key in $a,$b) { $list = Stop-BackgroundPad $list $workers $key }
        Close-WorkspaceHome $window
        Write-Host 'U6 no launch on shrink or stale focus; collapsing the drawer disarmed confirmation.'
    } finally { $null = $gate.Set(); $gate.Dispose() }
}

function Test-WorkspaceLayout {
    $first = Get-FirstWorkspaceShell
    $window = $first.Window
    $a = $first.Id
    $workers = @{ $a = $first.Child }
    Invoke-PadAction $window 'U6Right'
    $list = Wait-ShellSet $window 2 2 2
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    Confirm-ShellIdentity $list $b $workers[$b]
    $null = Wait-ShellSet $window 2 2 2 -Focus $b
    Assert-WorkspaceEdge $a $b
    Invoke-PadAction $window 'U6KeyDown'
    $list = Wait-ShellSet $window 3 3 3
    $c = $list.Ids[2]
    $workers[$c] = Get-ShellRoot $list $c -Foreground
    Confirm-ShellIdentity $list $c $workers[$c]
    $list = Wait-ShellSet $window 3 3 3 -Focus $c
    $right = Assert-SessionBinding $list $b $workers[$b] 2 $true -PaneCount 3
    $below = Assert-SessionBinding $list $c $workers[$c] 2 $true -PaneCount 3
    if ($right.anchor -ne $a -or $below.anchor -ne $b -or $first.Binding.tab -ne $below.tab) { throw 'Nested split chose the wrong target.' }
    Assert-WorkspaceEdge $a $b
    Assert-WorkspaceEdge $b $c -Below
    foreach ($id in 'U6Down','U6Right','B9Start') { if ((Find-Preview $id).Current.IsEnabled) { throw "At capacity: $id still enabled" } }
    Invoke-PadAction $window "U5Activate-$a"
    $null = Wait-ShellSet $window 3 3 3 -Focus $a
    Invoke-PadAction $window 'U7Resize'
    $ratio = Wait-Preview 'a non-default split fraction' {
        $value = Get-WorkspaceFraction $a $b
        if ($value -gt 0.525) { $value }
    }
    Invoke-PadAction $window "U5Activate-$b"
    $null = Wait-ShellSet $window 3 3 3 -Focus $b
    $before = New-ShellBarrier $b H
    $after = New-ShellBarrier $b W
    try {
        Invoke-PadAction $window "B9Sample-$b"
        $receipt = Wait-ShellText 'U2-WAIT-H-40-[a-f0-9]{32}' -Session $b
        $stamp = $receipt.Substring($receipt.Length - 32)
        Resume-ShellWork $before
        $null = Wait-ShellText "U2-DONE-H-41-$stamp" -Session $b -Prompt
        Invoke-PadAction $window "B9Sample-$b"
        $partial = [regex]::Escape("`$u2Text='中文'")
        $null = Wait-ShellText $partial -Session $b
        Invoke-PadAction $window 'U6Sessions'
        $null = Wait-Workspace 3
        if ((Find-Preview "B9Row-$a") -or !(Find-ShellControl $c)) { throw 'Hiding the drawer removed a terminal, or left rows behind.' }
        Close-BackgroundWindow $list $workers
        Reopen-BackgroundWindow
        $window = Wait-Workspace 3
        # No Show, Activate or Split action may be needed for reentry.
        $null = Wait-ShellText $partial -Session $b
        Assert-WorkspaceEdge $a $b
        Assert-WorkspaceEdge $b $c -Below
        $restored = Get-WorkspaceFraction $a $b
        if ([Math]::Abs($restored - $ratio) -gt 0.012) { throw "Wrong fraction: $ratio became $restored" }
        Invoke-PadAction $window 'U6Sessions'
        $list = Wait-ShellSet $window 3 3 3 -Focus $b
        foreach ($key in $a,$b,$c) {
            $placed = Assert-SessionBinding $list $key $workers[$key] 4 $false -PaneCount 3
            if ($placed.tab -eq $first.Binding.tab) { throw 'Old tab object reused.' }
        }
        Invoke-PadAction $window "B9Sample-$b"
        $null = Wait-ShellText "U2-WAIT-W-41-$stamp" -Session $b
        Resume-ShellWork $after
        $null = Wait-ShellText "U2-DONE-W-42-$stamp" -Session $b -Prompt
        Write-Host "U7 nested group owner=$($owner.Id) PIDs=$($workers[$a].Id),$($workers[$b].Id),$($workers[$c].Id) ratio=$ratio->$restored focus=$b PSReadLine=42"
    } finally {
        foreach ($signal in @($before.Values) + @($after.Values)) { $signal.Dispose() }
    }
    # An explicit detach must not be undone by automatic layout recovery.
    Invoke-PadAction $window "B9Detach-$c"
    $list = Wait-ShellSet $window 3 2 2
    Close-BackgroundWindow $list $workers
    Reopen-BackgroundWindow
    $window = Wait-Workspace 3 -Home
    $list = Wait-BackgroundList 3
    foreach ($id in $workers.Keys) {
        if ($list.Rows[$id].Client -ne $workers[$id].Id -or (Find-Preview "B9Split-$id").Current.IsEnabled) { throw 'Ambiguous recovery started a session or treated Home as a shell.' }
    }
    Invoke-PadAction $window "B9Show-$a"
    $null = Wait-ShellSet $window 3 1 1 -Focus $a
    Invoke-PadAction $window "U6Below-$b"
    $list = Wait-ShellSet $window 3 2 2 -Focus $b
    Assert-WorkspaceEdge $a $b -Below
    $new = Assert-SessionBinding $list $b $workers[$b] 6 $true
    if ($new.anchor -ne $a -or $new.content -ne $right.content) { throw 'Restoring below created a new session.' }
    Invoke-SplitHeader Detach $window -Number 1
    $null = Wait-ShellSet $window 3 1 1
    Invoke-PadAction $window "B9Detach-$b"
    $null = Wait-Workspace 3 -Home
    $list = Wait-BackgroundList 3
    foreach ($key in $c,$b,$a) { $list = Stop-BackgroundPad $list $workers $key }
    Close-WorkspaceHome $window
    Write-Host 'U6 nested right/down, compact drawer, three-way picker, reattach below and last detach verified.'
}

function Get-WorkspaceFraction([string]$Left, [string]$Right) {
    $a = (Find-ShellControl $Left).Current.BoundingRectangle
    $b = (Find-ShellControl $Right).Current.BoundingRectangle
    if (!$a -or !$b -or $a.Width -le 0 -or $b.Width -le 0) { throw 'No measurable split.' }
    [Math]::Round($a.Width / ($a.Width + $b.Width), 4)
}

function Test-WorkspaceRestoreTabs {
    $first = Get-FirstWorkspaceShell
    $a = $first.Id
    $window = $first.Window
    $workers = @{ $a = $first.Child }
    Invoke-PadAction $window 'U6Right'
    $list = Wait-ShellSet $window 2 2 2
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    Confirm-ShellIdentity $list $b $workers[$b]
    Invoke-SplitHeader Hide $window -Number 2
    $null = Wait-ShellSet $window 2 2 1 -Hidden $b -Focus $a
    Invoke-ForegroundPlus $window
    $list = Wait-ShellSet $window 3 3 1 -Hidden $b
    $c = $list.Ids[2]
    $workers[$c] = Get-ShellRoot $list $c -Foreground
    Confirm-ShellIdentity $list $c $workers[$c]
    Invoke-PadAction $window "U5Activate-$a"
    $list = Wait-ShellSet $window 3 3 1 -Hidden $b -Focus $a
    Close-BackgroundWindow $list $workers
    Reopen-BackgroundWindow
    $window = Wait-Workspace 3 2 -Expanded
    $list = Wait-ShellSet $window 3 3 1 -Hidden $b -Focus $a -Deferred @($b,$c)
    foreach ($key in $a,$b,$c) {
        $index = [int]($key -eq $c)
        if ($list.Rows[$key].Client -ne $workers[$key].Id -or $list.Rows[$key].Presentation -notmatch "binding=4 .*index=$index ") { throw 'Restored tab order, process or binding mismatch.' }
    }
    # Close again before either deferred control has ever been displayed.
    Close-BackgroundWindow $list $workers
    Reopen-BackgroundWindow
    $window = Wait-Workspace 3 2 -Expanded
    $list = Wait-ShellSet $window 3 3 1 -Hidden $b -Focus $a -Deferred @($b,$c)
    $null = Assert-SessionBinding $list $a $workers[$a] 6 $false -PaneCount 2
    Invoke-PadAction $window "B9Restore-$b"
    $list = Wait-ShellSet $window 3 3 2 -Focus $b -Deferred @($c)
    $null = Assert-SessionBinding $list $b $workers[$b] 6 $false -PaneCount 2 -Unpainted 1
    Assert-WorkspaceEdge $a $b
    Confirm-ShellIdentity $list $b $workers[$b]
    Invoke-PadAction $window "U5Activate-$c"
    $list = Wait-ShellSet $window 3 3 1 -Focus $c
    $null = Assert-SessionBinding $list $c $workers[$c] 6 $false -Unpainted 1
    Confirm-ShellIdentity $list $c $workers[$c]
    foreach ($key in $c,$b,$a) {
        Invoke-PadAction $window "B9Detach-$key"
        Wait-Preview 'only this leaf detached' { (Find-Preview "B9Show-$key").Current.IsEnabled } | Out-Null
    }
    $list = Wait-BackgroundList 3
    foreach ($key in $c,$b,$a) { $list = Stop-BackgroundPad $list $workers $key }
    Close-WorkspaceHome $window
    Write-Host 'U7 tab order, selected first tab, hidden sibling and deferred first presentations verified.'
}

function Wait-HeldWorkspace {
    Wait-Preview 'the original owner waiting to stage the saved layout' {
        $wins = [PreviewWindows]::Hosts($owner.Id)
        if ($wins.Count -eq 1 -and (Find-Preview 'B9Status' -Window $wins[0]).Current.Name -match '正在恢复工作区') { $wins[0] }
    }
}

function Test-WorkspaceRetry {
    $first = Get-FirstWorkspaceShell
    $window = $first.Window
    $a = $first.Id
    $workers = @{ $a = $first.Child }
    Invoke-PadAction $window 'U6Down'
    $list = Wait-ShellSet $window 2 2 2
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    Confirm-ShellIdentity $list $b $workers[$b]
    $list = Wait-ShellSet $window 2 2 2 -Focus $b
    $gate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U7.$($owner.Id).restore")
    $inputGate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U7.$($owner.Id).input")
    try {
        Close-BackgroundWindow $list $workers
        $null = $gate.Reset()
        Reopen-BackgroundWindow
        $window = Wait-HeldWorkspace
        $height = [PreviewWindows]::Height($owner.Id, $window)
        if ($height -lt 300 -or ![PreviewWindows]::ResizeHost($owner.Id,$window,0,220-$height)) { throw 'Could not constrain the destination.' }
        $small = Wait-Preview 'an actually reduced workspace' {
            $h = [PreviewWindows]::Height($owner.Id, $window)
            if ($h -gt 0 -and $h -le 235) { $h }
        }
        $null = $gate.Set()
        Wait-Preview 'actual insufficient layout space' { (Find-Preview 'B9Status').Current.Name -match '布局空间不足' } | Out-Null
        if (![PreviewWindows]::ResizeHost($owner.Id,$window,0,$height-$small)) { throw 'Could not enlarge the destination.' }
        $null = Wait-Workspace 2 -Home
        $null = Wait-BackgroundList 2
        Invoke-PadAction $window 'U7Retry'
        # Invoke posts to the owning dispatcher; the old size error remains
        # visible until that one request has actually been consumed.
        Wait-Preview 'retry consumed the original size warning' { !(Find-Preview 'U7Retry' -Window $window) } | Out-Null
        $null = Wait-Workspace 2 -Expanded
        $list = Wait-ShellSet $window 2 2 2 -Focus $b
        Assert-WorkspaceEdge $a $b -Below
        foreach ($key in $a,$b) { $null = Assert-SessionBinding $list $key $workers[$key] 4 $false -PaneCount 2 }
        Write-Host "U7 geometry refusal $height->$small, explicit retry, unchanged claims and original PIDs verified."

        Close-BackgroundWindow $list $workers
        $null = $inputGate.Reset()
        Reopen-BackgroundWindow
        $held = Wait-HeldWorkspace
        Wait-Preview 'both visible frames staged without input admission' {
            (Find-Preview 'B9Status' -Window $held).Current.HelpText -eq 'staged=2 visible=2 interactive=0'
        } | Out-Null
        Close-BackgroundWindow ([pscustomobject]@{ Window=$held }) $workers
        $null = $inputGate.Set()
        Reopen-BackgroundWindow
        $last = Wait-Workspace 2 -Home
        $list = Wait-BackgroundList 2
        foreach ($key in $a,$b) { $list = Stop-BackgroundPad $list $workers $key }
        Close-WorkspaceHome $last
        Write-Host 'U7 closed after two visible frames but before admitting input. No restore leaked to the next window.'
    } finally {
        $null = $gate.Set(); $gate.Dispose()
        $null = $inputGate.Set(); $inputGate.Dispose()
    }
}

function Test-WorkspaceRollback {
    $first = Get-FirstWorkspaceShell
    $window = $first.Window
    $a = $first.Id
    $workers = @{ $a = $first.Child }
    Invoke-PadAction $window 'U6Right'
    $list = Wait-ShellSet $window 2 2 2
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    Confirm-ShellIdentity $list $b $workers[$b]
    $gate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U7.$($owner.Id).failRestore")
    try {
        Close-BackgroundWindow $list $workers
        $null = $gate.Set()
        Reopen-BackgroundWindow
        $window = Wait-Workspace 2 -Home
        if ((Find-Preview 'B9Status').Current.Name -notmatch '布局未恢复.*80004004') { throw 'The post-commit fault did not fire.' }
        $list = Wait-BackgroundList 2
        foreach ($key in $a,$b) {
            if ($workers[$key].HasExited -or $workers[$key].Id -ne $list.Rows[$key].Client) { throw 'Rollback changed the application.' }
        }
        Invoke-PadAction $window "B9Show-$a"
        $null = Wait-ShellSet $window 2 1 1 -Focus $a
        Invoke-PadAction $window "B9Split-$b"
        $list = Wait-ShellSet $window 2 2 2 -Focus $b
        foreach ($key in $a,$b) {
            if ($list.Rows[$key].Presentation -notmatch 'binding=6 .+starts=1 grids=1 ') { throw 'Rollback left an occupied slot.' }
            Confirm-ShellIdentity $list $key $workers[$key]
        }
        Invoke-PadAction $window "B9Detach-$b"
        $null = Wait-ShellSet $window 2 1 1
        Invoke-PadAction $window "B9Detach-$a"
        $list = Wait-BackgroundList 2
        foreach ($key in $a,$b) { $list = Stop-BackgroundPad $list $workers $key }
        Close-WorkspaceHome $window
        Write-Host 'U7 post-commit rollback disarmed the provisional leaf, recovered both original processes at generation 6.'
    } finally { $gate.Dispose() }
}

function Test-WorkspaceWindows {
    $first = Get-FirstWorkspaceShell
    $a = $first.Id
    $workers = @{ $a = $first.Child }
    Invoke-PadAction $first.Window 'U6KeyTab'
    $null = Wait-Workspace 2 2 -Expanded
    $list = Wait-ShellSet $first.Window 2 2 1
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    Confirm-ShellIdentity $list $b $workers[$b]
    $bound = Assert-SessionBinding $list $b $workers[$b] 2 $false
    if ($bound.tab -eq $first.Binding.tab) { throw 'New-tab binding reused the first tab.' }
    Invoke-PadAction $first.Window "B9Detach-$a"
    $null = Wait-ShellSet $first.Window 2 1 1 -Focus $b
    $handoff = Start-Process $Executable -WorkingDirectory $layout -ArgumentList '-w','new' -PassThru
    if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Second-window handoff failed.' }
    $second = Wait-Preview 'a second workspace on the same owner' {
        $windows = [PreviewWindows]::Hosts($owner.Id)
        if ($windows.Count -eq 2) { $windows | Where-Object { $_ -ne $first.Window } }
    }
    $null = Wait-Workspace 2 -Home -Window $second
    $null = Wait-ShellSet $second 2 0 0 -Remote 1
    Invoke-PadAction $second "B9Show-$a"
    $list = Wait-ShellSet $second 2 1 1 -Remote 1
    $resumed = Assert-SessionBinding $list $a $workers[$a] 4 $false
    if ($resumed.content -ne $first.Binding.content) { throw 'Second window did not take the original content.' }
    if (![PreviewWindows]::CloseHost($owner.Id, $first.Window)) { throw 'Could not close the first window.' }
    Wait-Preview 'only the new window' { [PreviewWindows]::Hosts($owner.Id).Count -eq 1 } | Out-Null
    $list = Wait-ShellSet $second 2 1 1
    if ($workers[$b].HasExited) { throw 'Window close ended the other shell.' }
    Invoke-PadAction $second "B9Detach-$a"
    $null = Wait-Workspace 2 -Home
    $list = Wait-BackgroundList 2
    foreach ($id in $b,$a) { $list = Stop-BackgroundPad $list $workers $id }
    Invoke-ForegroundPlus $second
    $null = Wait-Workspace 1
    Invoke-PadAction $second 'U6Sessions'
    $list = Wait-ShellSet $second 1 1 1
    $c = $list.Ids[0]
    $workers[$c] = Get-ShellRoot $list $c -Foreground
    Confirm-ShellIdentity $list $c $workers[$c]
    $null = Stop-BackgroundPad $list $workers $c

    # One unbound record is not enough for automatic resume: an existing
    # workspace (even one showing only Home) owns the choice of destination.
    Invoke-PadAction $second 'B9Start'
    $list = Wait-BackgroundList 1
    $d = @($list.Rows.Keys)[0]
    $workers[$d] = Get-ShellRoot $list $d
    $launch = Start-Process $Executable -WorkingDirectory $layout -PassThru
    if (!$launch.WaitForExit(15000) -or $launch.ExitCode) { throw 'Another ordinary workspace launch failed.' }
    $third = Wait-Preview 'one more chooser, no implicit transfer' {
        $wins = [PreviewWindows]::Hosts($owner.Id)
        if ($wins.Count -eq 2) { $wins | Where-Object { $_ -ne $second } }
    }
    $null = Wait-Workspace 1 -Home -Window $third
    $null = Wait-ShellSet $third 1 0 0
    $null = Wait-ShellSet $second 1 0 0
    Invoke-PadAction $third "B9Show-$d"
    $null = Wait-Workspace 1 -Window $third
    Invoke-PadAction $third 'U6Sessions'
    $list = Wait-ShellSet $third 1 1 1
    $null = Assert-SessionBinding $list $d $workers[$d] 2 $false
    $null = Wait-ShellSet $second 1 0 0 -Remote 1
    if (![PreviewWindows]::CloseHost($owner.Id, $second)) { throw 'Could not close the peer chooser.' }
    Wait-Preview 'only the chosen window' { [PreviewWindows]::Hosts($owner.Id).Count -eq 1 } | Out-Null
    $null = Stop-BackgroundPad $list $workers $d
    Close-WorkspaceHome $third
    Write-Host 'U6 new-tab key binding, selective close, native plus and no singleton theft by a second window verified.'
}
