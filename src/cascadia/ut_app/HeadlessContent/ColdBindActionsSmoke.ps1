# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Only for freshly staged workspace smokes. Drive real native menus on the
# owned window; no keyboard, mouse or clipboard injection.
function Invoke-WorkspaceMenu([IntPtr]$Window, [string]$Id) {
    $before = (Find-Preview 'B9Status' -Window $Window).Current.HelpText
    Invoke-PadAction $Window 'U8KeyMenu'
    # Leave the menu alone across several 200 ms presentation ticks. A
    # command which only works if invoked faster than a human must fail.
    if ($owner.WaitForExit(650)) { throw 'Owner exited with the dropdown open.' }
    $time = [Diagnostics.Stopwatch]::StartNew()
    $item = Wait-Preview "native dropdown $Id" {
        $entry = Find-Preview $Id -Window $Window
        if ($entry -and $entry.Current.IsEnabled) { return $entry }
        if ($time.Elapsed.TotalSeconds -ge 10) {
            $root = [Windows.Automation.AutomationElement]::FromHandle($Window)
            if (!$root -or $root.Current.ProcessId -ne $owner.Id) { throw 'Lost menu owner.' }
            $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::MenuItem)
            $items = foreach ($m in $root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition)) {
                $v = $m.Current
                if ($v.ProcessId -eq $owner.Id) { "$($v.AutomationId):off=$($v.IsOffscreen)" }
            }
            $after = (Find-Preview 'B9Status' -Window $Window).Current.HelpText
            $receipt = (Find-Preview 'U8KeyMenu' -Window $Window).Current.ItemStatus
            throw "Missing menu $Id, owner=$($owner.Id) key=$receipt foreground=$([PreviewWindows]::IsForeground($owner.Id)) from=[$before] to=[$after] items=[$($items -join ',')]"
        }
    }
    Write-Host "U8 dropdown: $($item.Current.Name) [$Id]"
    Assert-Owner
    $item.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Test-WorkspaceNative {
    $first = Get-FirstWorkspaceShell
    $a = $first.Id
    $window = $first.Window
    $workers = @{ $a = $first.Child }
    Invoke-PadAction $window "U4Menu-$a"
    $split = Wait-Preview 'the real tab context menu split item' {
        if (!(Find-Preview 'TabDetach' -Window $window)) { return }
        Find-Preview 'U8TabSplit' -Window $window
    }
    Write-Host "U8 native '$($split.Current.Name)' enabled=$($split.Current.IsEnabled)"
    if (!$split.Current.IsEnabled) { throw 'The native Split tab command is disabled for a live managed terminal.' }
    Assert-Owner
    $split.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    $list = Wait-ShellSet $window 2 2 2
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    Confirm-ShellIdentity $list $b $workers[$b]
    $list = Wait-ShellSet $window 2 2 2 -Focus $b
    Assert-WorkspaceEdge $a $b
    $bound = Assert-SessionBinding $list $b $workers[$b] 2 $true
    if ($bound.anchor -ne $a -or $bound.tab -ne $first.Binding.tab) { throw 'Native split missed its original leaf.' }
    Invoke-PadAction $window 'U8KeyClose'
    if (!$workers[$b].WaitForExit(10000) -or $workers[$a].HasExited) { throw 'Close pane did not release just the selected shell.' }
    $workers.Remove($b)
    $list = Wait-ShellSet $window 1 1 1 -Focus $a
    $remaining = Assert-SessionBinding $list $a $workers[$a] 2 $false
    if ($remaining.tab -ne $first.Binding.tab -or $remaining.cookie -ne $first.Binding.cookie) { throw 'Neighbor promotion rebound the survivor.' }
    Write-Host 'U8 native Split tab and Close pane preserved the original active leaf.'
    Invoke-WorkspaceMenu $window 'U8MenuProfile'
    $null = Wait-Workspace 2 2 -Expanded
    $list = Wait-ShellSet $window 2 2 1
    $c = $list.Ids[1]
    $workers[$c] = Get-ShellRoot $list $c -Foreground
    Confirm-ShellIdentity $list $c $workers[$c]
    $list = Wait-ShellSet $window 2 2 1 -Focus $c
    $other = Assert-SessionBinding $list $c $workers[$c] 2 $false
    if ($other.tab -eq $first.Binding.tab -or $other.content -eq $first.Binding.content -or $c -eq $b) { throw 'Profile selection did not create one new managed tab.' }
    Invoke-PadAction $window 'U8KeyClose'
    if (!$workers[$c].WaitForExit(10000)) { throw 'Close pane on a single leaf did not retire the selected tab.' }
    $workers.Remove($c)
    $list = Wait-ShellSet $window 1 1 1 -Focus $a
    Confirm-ShellIdentity $list $a $workers[$a]
    Write-Host 'U8 exact profile menu and Ctrl+Shift+W closed only the requested tab.'
    $null = Stop-BackgroundPad $list $workers $a
    Close-WorkspaceHome $window
}

function Test-WorkspaceDirections {
    $first = Get-FirstWorkspaceShell
    $window = $first.Window
    $a = $first.Id
    $workers = @{ $a = $first.Child }
    Invoke-WorkspaceMenu $window 'U8Menu-Workspace.TestLeft'
    $list = Wait-ShellSet $window 2 2 2
    $b = $list.Ids[1]
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    Confirm-ShellIdentity $list $b $workers[$b]
    $list = Wait-ShellSet $window 2 2 2 -Focus $b
    Assert-WorkspaceEdge $b $a
    $ratio = Get-WorkspaceFraction $b $a
    if ([Math]::Abs($ratio - 0.35) -gt 0.012) { throw "Left split got the wrong share: $ratio" }
    Invoke-WorkspaceMenu $window 'U8Menu-Terminal.SplitPaneUp'
    $list = Wait-ShellSet $window 3 3 3
    $c = $list.Ids[2]
    $workers[$c] = Get-ShellRoot $list $c -Foreground
    Confirm-ShellIdentity $list $c $workers[$c]
    $list = Wait-ShellSet $window 3 3 3 -Focus $c
    $new = Assert-SessionBinding $list $c $workers[$c] 2 $true -PaneCount 3
    if ($new.anchor -ne $b) { throw 'The upper pane landed on a different branch.' }
    Assert-WorkspaceEdge $c $b -Below
    Assert-WorkspaceEdge $b $a
    $before = (Find-ShellControl $a $window).Current.BoundingRectangle.Height
    Invoke-WorkspaceMenu $window 'U8MenuSessions'
    $null = Wait-Workspace 3
    if ((Find-Preview 'B9Status') -or (Find-Preview 'U6Right') -or (Find-Preview 'B9Start')) { throw 'Lab controls remained in the compact terminal.' }
    Wait-Preview 'reclaimed vertical space with no drawer' { (Find-ShellControl $a $window).Current.BoundingRectangle.Height -gt $before + 20 } | Out-Null
    Close-BackgroundWindow $list $workers
    $clock = [Diagnostics.Stopwatch]::StartNew()
    Reopen-BackgroundWindow
    Write-Host "U8 reentered owner=$($owner.Id) after zero windows; waiting for the compact layout."
    $window = Wait-Workspace 3
    Write-Host "U8 compact recovery ready in $($clock.ElapsedMilliseconds)ms."
    Assert-WorkspaceEdge $c $b -Below
    Assert-WorkspaceEdge $b $a
    $restored = Get-WorkspaceFraction $b $a
    if ([Math]::Abs($restored - $ratio) -gt 0.012) { throw "Restored the wrong leading pane: $ratio->$restored" }
    Invoke-PadAction $window 'U6Sessions'
    $list = Wait-ShellSet $window 3 3 3 -Focus $c
    foreach ($id in $a,$b,$c) {
        $null = Assert-SessionBinding $list $id $workers[$id] 4 $false -PaneCount 3
        Confirm-ShellIdentity $list $id $workers[$id]
    }
    foreach ($id in $c,$b,$a) {
        Invoke-PadAction $window "B9Detach-$id"
        Wait-Preview 'withdraw just the chosen leaf' { (Find-Preview "B9Show-$id").Current.IsEnabled } | Out-Null
    }
    $list = Wait-BackgroundList 3
    foreach ($id in $c,$b,$a) { $list = Stop-BackgroundPad $list $workers $id }
    Close-WorkspaceHome $window
    Write-Host "U8 native left/up ratio=$ratio->$restored, compact chrome and identity verified."
}

function Test-WorkspaceBurst {
    $first = Get-FirstWorkspaceShell
    $a = $first.Id
    $window = $first.Window
    $workers = @{ $a = $first.Child }
    Invoke-PadAction $window 'U8KeyBurst'
    $null = Wait-Workspace 3 3 -Expanded
    $c = (Find-ShellControl).Current.AutomationId.Substring('U5Shell-'.Length)
    $b = Wait-Preview 'the middle tab created in the same dispatcher turn' {
        $root = [Windows.Automation.AutomationElement]::FromHandle($window)
        $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::Text)
        foreach ($item in $root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition)) {
            $label = $item.Current
            if ($label.ProcessId -eq $owner.Id -and $label.Name -match '^PowerShell 2\s+·' -and $label.AutomationId -match '^B9Row-(\{[a-f0-9-]+\})$') { return $Matches[1] }
        }
    }
    if ($c -eq $b -or $a -eq $c) { throw 'A tab was coalesced or selected out of order.' }
    Invoke-PadAction $window "U5Activate-$b"
    $list = Wait-ShellSet $window 3 3 1 -Focus $b
    $workers[$b] = Get-ShellRoot $list $b -Foreground
    $workers[$c] = Get-ShellRoot $list $c
    for ($i = 0; $i -lt 3; ++$i) {
        $id = @($a,$b,$c)[$i]
        $view = Assert-SessionBinding $list $id $workers[$id] 2 $false
        if ([int]$view.index -ne $i -or $list.Rows[$id].Number -ne $i+1) { throw 'Wrong new-tab order.' }
    }
    foreach ($id in $b,$c) {
        Invoke-PadAction $window "U5Activate-$id"
        $list = Wait-ShellSet $window $workers.Count $workers.Count 1 -Focus $id
        Confirm-ShellIdentity $list $id $workers[$id]
        Invoke-PadAction $window 'U8KeyClose'
        if (!$workers[$id].WaitForExit(10000)) { throw 'Closing a new tab did not release its root.' }
        $workers.Remove($id)
        $null = Wait-ShellSet $window $workers.Count $workers.Count 1
    }
    $list = Wait-ShellSet $window 1 1 1 -Focus $a
    $null = Stop-BackgroundPad $list $workers $a
    Close-WorkspaceHome $window
    Write-Host 'U8 two Ctrl+Shift+T actions in one turn preserved distinct tabs, order and PIDs.'
}

function Get-WorkspaceRevision([IntPtr]$Window, [ValidateSet('menu','delivered','deferredFocus')][string]$Field) {
    $facts = (Find-Preview 'B9Status' -Window $Window).Current.HelpText
    if ($facts -notmatch " $Field=(\d+) ") { throw "Missing $Field in '$facts'" }
    [int]$Matches[1]
}

function Wait-WorkspaceMode([IntPtr]$Window, [string]$Expected, [int]$PreviousMenu = 0) {
    $time = [Diagnostics.Stopwatch]::StartNew()
    Wait-Preview "settled tab layout $Expected" {
        $bar = Find-Preview 'B9Status' -Window $Window
        $facts = $bar.Current.HelpText
        # The layout changes synchronously, then the settings watcher rebuilds
        # the menu. Never invoke the old flyout in that intermediate interval.
        if ($facts -match " ready=true .*mode=($Expected) changing=false menu=(\d+) " -and [int]$Matches[2] -gt $PreviousMenu) {
            if ($PreviousMenu) { Write-Host "U8 settings flyout revision $PreviousMenu->$($Matches[2])" }
            return $Matches[1]
        }
        if ($time.Elapsed.TotalSeconds -ge 15) { throw "Missing tab layout $Expected after menu $PreviousMenu in $Window, $($bar.Current.Name) $facts" }
    }
}

function Test-WorkspaceChrome {
    $first = Get-FirstWorkspaceShell
    $window = $first.Window
    $a = $first.Id
    $workers = @{ $a = $first.Child }
    $mode = Wait-WorkspaceMode $window 'horizontal|compact|vertical'
    foreach ($target in 'horizontal','vertical','compact','horizontal') {
        if (($target -eq 'horizontal') -ne ($mode -eq 'horizontal')) {
            $revision = Get-WorkspaceRevision $window menu
            Invoke-PadAction $window 'U8Layout'
            $mode = Wait-WorkspaceMode $window $(if ($target -eq 'horizontal') { 'horizontal' } else { 'compact|vertical' }) $revision
        }
        if ($mode -ne $target) {
            $revision = Get-WorkspaceRevision $window menu
            Invoke-PadAction $window 'U8RailToggle'
            $mode = Wait-WorkspaceMode $window $target $revision
        }
        Write-Host "U8 checking chrome=$mode on $window"
        $wanted = switch ($mode) {
            'compact' { 'CompactNewTabButton' }
            'vertical' { 'U4NewTabVertical' }
            'horizontal' { 'U4NewTabHorizontal' }
        }
        $entry = Wait-Preview "one accessible session button in $mode" {
            $plus = Find-Preview $wanted -Window $window
            $toggle = Get-WorkspaceButton $window
            if (!$toggle -or !$plus -or !$toggle.Current.IsEnabled -or !$plus.Current.IsEnabled) { return }
            $rect = $toggle.Current.BoundingRectangle
            if ($rect.Width -lt 20 -or $rect.Height -lt 16 -or $rect.IntersectsWith($plus.Current.BoundingRectangle)) { return }
            $toggle.Current.AutomationId
        }
        if ($entry -ne @{ horizontal='U6Sessions'; vertical='U8VerticalSessions'; compact='U8RailSessions' }[$mode]) { throw "Wrong island in $mode" }
        $delivered = Get-WorkspaceRevision $window delivered
        Invoke-PadAction $window "U5Activate-$a"
        Wait-Preview 'activation delivered before opening the flyout' { (Get-WorkspaceRevision $window delivered) -gt $delivered } | Out-Null
        $list = Wait-ShellSet $window 1 1 1 -Focus $a
        $requests = Get-WorkspaceRevision $window deferredFocus
        Invoke-WorkspaceMenu $window 'U8MenuSessions'
        $null = Wait-Workspace 1
        Invoke-PadAction $window 'U6Sessions'
        $null = Wait-Workspace 1 -Expanded
        $list = Wait-ShellSet $window 1 1 1 -Focus $a
        $deferred = (Get-WorkspaceRevision $window deferredFocus) - $requests
        if ($deferred -lt 1) { throw 'The popup never exercised its focus guard.' }
        $current = Assert-SessionBinding $list $a $workers[$a] 2 $false
        if ($current.tab -ne $first.Binding.tab -or $current.cookie -ne $first.Binding.cookie) { throw 'Chrome change rebound the terminal.' }
        Write-Host "U8 chrome=$mode plus=$wanted toggle=$entry PID=$($first.Child.Id) cookie=$($current.cookie) deferred=$deferred"
    }
    $null = Stop-BackgroundPad $list $workers $a
    Close-WorkspaceHome $window
}

function Test-WorkspaceReplay {
    $first = Get-FirstWorkspaceShell
    $a = $first.Id
    $window = $first.Window
    $workers = @{ $a = $first.Child }
    # An argument-free new-tab sent through ordinary command-line replay is
    # deliberately NOT a local click. It must run the fixed guide as before.
    $handoff = Start-Process $Executable -WorkingDirectory $layout -ArgumentList '-w','0','new-tab' -PassThru
    if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Ordinary replay handoff failed.' }
    $guide = Wait-Preview 'one guide, no implicit managed start for replay' {
        $items = @(Get-Process ColdBindPad -ErrorAction SilentlyContinue | Where-Object Path -eq "$layout\ColdBindPad.exe")
        $label = Find-Preview 'B9Status' -Window $window
        if ($items.Count -eq 1 -and $label.Current.Name.Contains('1/3') -and $label.Current.HelpText.StartsWith('tabs=2 ')) { $items[0] }
    }
    $null = $guide.Handle
    $clients = @(Get-CimInstance Win32_Process -Filter "Name='pwsh.exe' AND ParentProcessId=$($owner.Id)" -Property ProcessId)
    if ($clients.Count -ne 1 -or $clients[0].ProcessId -ne $first.Child.Id) { throw 'Replay launched a managed client.' }
    $null = Stop-BackgroundPad $first.List $workers $a
    if ($guide.HasExited -or ![PreviewWindows]::CloseHost($owner.Id,$window) -or !$guide.WaitForExit(10000)) { throw 'Ordinary tab lifetime was not independent.' }
    Write-Host 'U8 ordinary new-tab replay kept the guide; only the local profile click starts a managed peer.'
}

function Test-WorkspaceIsolation {
    $first = Get-FirstWorkspaceShell
    $window = $first.Window
    $a = $first.Id
    $workers = @{ $a = $first.Child }
    $gate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U4.$($owner.Id).split")
    try {
        $null = $gate.Reset()
        Invoke-PadAction $window 'U6KeyDown'
        Wait-Preview 'a held split in window A' { (Find-Preview 'B9Status' -Window $window).Current.HelpText.Contains("target=$a queued=true") } | Out-Null
        $launch = Start-Process $Executable -WorkingDirectory $layout -ArgumentList '-w','new' -PassThru
        if (!$launch.WaitForExit(15000) -or $launch.ExitCode) { throw 'Second-window handoff failed.' }
        $other = Wait-Preview 'second window of the exact owner' {
            $wins = [PreviewWindows]::Hosts($owner.Id)
            if ($wins.Count -eq 2) { $wins | Where-Object { $_ -ne $window } }
        }
        $null = Wait-Workspace 1 -Home -Window $other
        Invoke-ForegroundPlus $other
        $list = Wait-ShellSet $other 2 1 1 -Remote 1
        $b = $list.Ids[1]
        $workers[$b] = Get-ShellRoot $list $b -Foreground
        Confirm-ShellIdentity $list $b $workers[$b]
        if (!(Find-Preview 'B9Status' -Window $window).Current.HelpText.Contains("target=$a queued=true")) { throw 'The other window consumed the pending split.' }
        if (![PreviewWindows]::CloseHost($owner.Id,$window)) { throw 'Could not cancel the held destination.' }
        Wait-Preview 'only the peer window after cancellation' { [PreviewWindows]::Hosts($owner.Id).Count -eq 1 } | Out-Null
        $null = $gate.Set()
        $list = Wait-ShellSet $other 2 1 1 -Focus $b
        if ($workers[$a].HasExited -or $list.Rows[$a].State -ne '后台运行') { throw 'Window X did not preserve the first client.' }
        Invoke-PadAction $other "B9Split-$a"
        $list = Wait-ShellSet $other 2 2 2 -Focus $a
        $moved = Assert-SessionBinding $list $a $workers[$a] 4 $true
        if ($moved.anchor -ne $b) { throw 'The cancelled destination leaked into the new binding.' }
        Confirm-ShellIdentity $list $a $workers[$a]
        Invoke-PadAction $other 'U8KeyClose'
        if (!$workers[$a].WaitForExit(10000)) { throw 'The moved pane did not close.' }
        $workers.Remove($a)
        $list = Wait-ShellSet $other 1 1 1 -Focus $b
        $null = Stop-BackgroundPad $list $workers $b
        Close-WorkspaceHome $other
        Write-Host 'U8 peer launch was independent of a held split; cancellation retired only the old destination.'
    } finally { $null = $gate.Set(); $gate.Dispose() }
}
