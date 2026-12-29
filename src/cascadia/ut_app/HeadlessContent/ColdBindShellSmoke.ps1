# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Dot-sourced only by the isolated PowerShell smoke driver. All input is a
# sequence of fixed actions on a fresh layout. No global keyboard or clipboard.
. "$PSScriptRoot\ColdBindForegroundSmoke.ps1"

# Single-view cases may omit the ID. Never resolve an ambiguous control by
# tree order, even for a smoke-only read.
function Find-ShellControl([string]$Session, [IntPtr]$Window = [IntPtr]::Zero) {
    if ($Session) { return Find-Preview "U5Shell-$Session" -Window $Window }
    Assert-Owner
    $hosts = [PreviewWindows]::Hosts($owner.Id)
    if (!$hosts.Count) { return }
    if ($hosts.Count -ne 1) { throw 'A multi-window check must identify the session and window.' }
    $root = [Windows.Automation.AutomationElement]::FromHandle($hosts[0])
    if (!$root -or $root.Current.ProcessId -ne $owner.Id) { return }
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, 'TermControl')
    $items = @($root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition) | Where-Object {
        $_.Current.ProcessId -eq $owner.Id -and !$_.Current.IsOffscreen -and $_.Current.AutomationId -like 'U5Shell-*'
    })
    if ($items.Count -gt 1) { throw 'Missing session identifier for concurrent views.' }
    if ($items.Count) { $items[0] }
}

function Get-ShellRoot($List, [string]$Session, [switch]$Foreground) {
    Assert-Owner
    $process = Get-Process -Id $List.Rows[$Session].Client
    $null = $process.Handle # hold the original process across waits, even on exit
    $path = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'PowerShell\7\pwsh.exe'
    $parent = (Get-CimInstance Win32_Process -Filter "ProcessId=$($process.Id)" -Property ParentProcessId).ParentProcessId
    if ($process.Path -ne $path -or $process.StartTime -lt $owner.StartTime -or $parent -ne $owner.Id -or $process.HasExited) {
        throw 'Not the PowerShell child of this test owner.'
    }
    $shellRoots.Add($process)
    $started = 'Local\WT.U2.' + ([guid]$Session).ToString('D') + '.started'
    Wait-Preview 'PowerShell code executing in the original runspace' {
        if ($process.HasExited -or [bool](Find-ShellControl $Session $List.Window) -ne $Foreground.IsPresent) { throw 'Unexpected shell presentation at startup.' }
        $signal = $null
        if ([Threading.EventWaitHandle]::TryOpenExisting($started, [ref]$signal)) {
            try { $signal.WaitOne(0) } finally { $signal.Dispose() }
        }
    } | Out-Null
    return $process
}

function Wait-ShellText([string]$Pattern, [switch]$Prompt, [string]$Session, [IntPtr]$Window = [IntPtr]::Zero) {
    $stage = if ($Pattern -match '^U[23]-([A-Z]+(?:-[HW])?)') { $Matches[1] } else { 'partial input' }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    Wait-Preview "PowerShell $stage in the bound control" {
        $status = (Find-Preview 'B9Status' -Window $Window).Current.Name
        if ($status -match '失败|未就绪') { throw $status }
        $view = Find-ShellControl $Session $Window
        if (!$view -or $view.Current.ClassName -ne 'TermControl') { return }
        $provider = $view.GetCurrentPattern([Windows.Automation.TextPattern]::Pattern)
        $text = $provider.DocumentRange.GetText(32768)
        $atPrompt = $text.TrimEnd().EndsWith('U2>')
        $match = [regex]::Match($text, $Pattern)
        if ($match.Success -and (!$Prompt -or $atPrompt)) { return $match.Value }
        if ($watch.Elapsed.TotalSeconds -gt 15) {
            # Only report structural facts about the fixed test, not buffer text.
            $markers = [regex]::Matches($text, 'U2-(?:READY|(?:WAIT|DONE)-[HW]-\d+|CHECK-(?:中文)?-\d+)')
            $key = $view.Current.AutomationId.Substring('U5Shell-'.Length)
            $facts = (Find-Preview "B9Row-$key" -Window $Window).Current.HelpText
            throw "PowerShell ${stage}: matched=$($match.Success) prompt=$atPrompt cells=$($text.Length) markers=$($markers.Value -join ',') $facts"
        }
    }
}

function New-ShellBarrier([string]$Session, [ValidateSet('H','W','X')][string]$Phase) {
    $prefix = 'Local\WT.U2.' + ([guid]$Session).ToString('D') + '.' + $Phase
    $events = @{}
    foreach ($kind in 'resume','done','probe') {
        $created = $false
        $mode = if ($kind -eq 'probe') { 'AutoReset' } else { 'ManualReset' }
        $events[$kind] = [Threading.EventWaitHandle]::new($false, $mode, "$prefix.$kind", [ref]$created)
        if (!$created) { throw 'Unexpected duplicate shell barrier.' }
    }
    return $events
}

function Resume-ShellWork($Barrier) {
    if ($Barrier.done.WaitOne(0)) { throw 'The shell advanced before the fixture released it.' }
    $null = $Barrier.resume.Set()
    if (!$Barrier.done.WaitOne(10000)) { throw 'No acknowledgement from the original PowerShell runspace.' }
}

function Wait-ShellGrid([string]$Session, $Previous = $null, [int]$Direction = 0) {
    # This layout deliberately uses zero padding and no scrollbar. Compare
    # the actual UIA rectangle with the panel, grid and post-panel Atlas frame.
    $grid = Wait-Preview 'a measured PowerShell frame at the new size' {
        $status = (Find-Preview 'B9Status').Current.Name
        if ($status -match '失败|未就绪') { throw $status }
        $facts = (Find-Preview "B9Row-$Session").Current.HelpText
        if ($facts -notmatch 'grid=(\d+)x(\d+) panel=(\d+)x(\d+) cell=(\d+)x(\d+) cursor=(\d+),(\d+) signals=(\d+) settled=true paused=false') { return }
        $cols, $rows, $w, $h, $cw, $ch, $x, $y, $signals = 1..9 | ForEach-Object { [int]$Matches[$_] }
        if ($Direction -and (($cols - $Previous.Columns) * $Direction -le 0 -or ($rows - $Previous.Rows) * $Direction -le 0)) { return }
        $rect = (Find-ShellControl $Session).Current.BoundingRectangle
        if (!$rect -or [Math]::Abs($rect.Width - $w) -gt 2 -or [Math]::Abs($rect.Height - $h) -gt 2) { return }
        if ($cols -ne [Math]::Floor($w / $cw) -or $rows -ne [Math]::Floor($h / $ch) -or $x -ge $cols -or $y -ge $rows) { throw "Panel and grid disagree: $facts" }
        if ($Previous -and $signals -le $Previous.Signals) { throw 'Changed cells without a ConPTY signal.' }
        [pscustomobject]@{ Size = "${cols}x$rows"; Columns = $cols; Rows = $rows; Width = $w; Height = $h; CellWidth = $cw; CellHeight = $ch; Cursor = $x; Signals = $signals; Facts = $facts }
    }
    Write-Host "U3 frame $($grid.Facts)"
    return $grid
}

function Resize-ShellWindow($List, $Grid, [int]$Columns, [int]$Rows) {
    Assert-Owner
    if (!$shellLab -or !(Test-Path "$layout\.cold-bind-powershell-smoke") -or
        ![PreviewWindows]::ResizeHost($owner.Id, $List.Window, $Grid.CellWidth * $Columns, $Grid.CellHeight * $Rows)) {
        throw 'Could not resize the owned PowerShell smoke window.'
    }
}

function Confirm-ShellSize($Barrier, [string]$Phase, [int]$Index, $Grid, [string]$Session) {
    $null = $Barrier.probe.Set()
    $marker = Wait-ShellText "U3-SIZE-$Phase-$Index-\d+x\d+" -Session $Session
    if ($marker -ne "U3-SIZE-$Phase-$Index-$($Grid.Size)") { throw "ConPTY client reported $marker instead of $($Grid.Size)." }
    Write-Host "PowerShell confirmed $marker"
}

function Suspend-ShellResize($List, [string]$Session, $Grid, $Gate) {
    $null = $Gate.Reset()
    Resize-ShellWindow $List $Grid -20 -4
    Wait-Preview 'live resize parked after the unlocked signal write' {
        (Find-Preview "B9Row-$Session").Current.HelpText -match 'settled=false paused=true'
    } | Out-Null
}

function Test-ShellInterruptedResize($List, $Workers, [string]$Session, [string]$Identity, [bool]$ClosePane) {
    $action = if ($ClosePane) { 'B9Split' } else { 'B9Show' }
    Invoke-PadAction $List.Window "$action-$Session"
    $List = Wait-BackgroundList 1 $Session
    $first = Assert-SessionBinding $List $Session $Workers[$Session] 2 $ClosePane
    $null = Wait-ShellText $Identity -Prompt
    $grid = Wait-ShellGrid $Session
    $gate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U5.$Session.resize")
    try {
        Suspend-ShellResize $List $Session $grid $gate
        if ($ClosePane) {
            Invoke-SplitHeader Close $List.Window
            $List = Wait-BackgroundList 0
            if ($Workers[$Session].HasExited) { throw 'Pane close raced the in-flight resize worker.' }
            $null = $gate.Set()
            if (!$Workers[$Session].WaitForExit(12000)) { throw 'Deferred resize cleanup did not close PowerShell.' }
            Write-Host 'Pane withdrawn mid-resize; worker released the deferred close.'
            return $List
        }
        Close-BackgroundWindow $List $Workers
        Reopen-BackgroundWindow
        $List = Wait-BackgroundList 1
        if ((Find-Preview "B9Show-$Session").Current.IsEnabled -or (Find-Preview "B9Split-$Session").Current.IsEnabled) {
            throw 'A successor could overtake the submitted resize.'
        }
    } finally {
        $null = $gate.Set()
        $gate.Dispose()
    }
    Invoke-PadAction $List.Window "B9Split-$Session"
    $List = Wait-BackgroundList 1 $Session
    $second = Assert-SessionBinding $List $Session $Workers[$Session] 4 $true
    if ($second.content -ne $first.content -or $second.leaf -eq $first.leaf) { throw 'Wrong retained shell after resize withdrawal.' }
    $null = Wait-ShellText $Identity -Prompt
    $null = Wait-ShellGrid $Session
    Write-Host 'Window detached mid-resize; successor waited for the same session.'
    Invoke-SplitHeader Close $List.Window
    if (!$Workers[$Session].WaitForExit(12000)) { throw 'Interrupted-resize shell did not exit.' }
    Wait-BackgroundList 0
}

function Test-PowerShellSession([ValidateSet('PowerShellReflow','PowerShellResizeClose','PowerShellResizeStop','PowerShellMultiTab','PowerShellRoundTrip','PowerShellWindowlessExit','PowerShellStop')][string]$Scenario) {
    $list = Wait-BackgroundList 0
    if ($Scenario -eq 'PowerShellMultiTab') {
        # Reopening this exact executable with a visible window creates a
        # second guide tab, not another PowerShell session or another owner.
        $handoff = Start-Process $Executable -WorkingDirectory $layout -ArgumentList 'new-tab' -PassThru
        if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Guide handoff failed.' }
        $guides = @(Wait-Preview 'two guide tabs in this owner' {
            $items = @(Get-Process ColdBindPad -ErrorAction SilentlyContinue | Where-Object Path -eq "$layout\ColdBindPad.exe")
            if ([PreviewWindows]::Hosts($owner.Id).Count -ne 1) { throw 'Expected one window with two guides.' }
            if ($items.Count -eq 2) { $items }
        })
    }
    Invoke-PadAction $list.Window 'B9Start'
    $list = Wait-BackgroundList 1
    $id = @($list.Rows.Keys)[0]
    $child = Get-ShellRoot $list $id
    $workers = @{ $id = $child }
    $identity = 'U2-READY-' + $child.Id + '-' + ([guid]$id).ToString('D') + '-Workspace-65001'
    Write-Host "PowerShell owner=$($owner.Id) session=$id PID=$($child.Id)"
    $reflow = $Scenario -eq 'PowerShellReflow'
    if ($Scenario -in 'PowerShellResizeClose','PowerShellResizeStop') {
        $list = Test-ShellInterruptedResize $list $workers $id $identity ($Scenario -eq 'PowerShellResizeStop')
    } elseif ($Scenario -in 'PowerShellStop','PowerShellMultiTab') {
        Invoke-PadAction $list.Window 'B9Start'
        $list = Wait-BackgroundList 2
        $other = @($list.Rows.Keys | Where-Object { $_ -ne $id })[0]
        $workers[$other] = Get-ShellRoot $list $other
        if ($workers[$other].Id -eq $child.Id) { throw 'Two rows resolved to one shell.' }
        if ($Scenario -eq 'PowerShellMultiTab') {
            foreach ($target in $id, $other) {
                $show = (Find-Preview "B9Show-$target").Current.IsEnabled
                $split = (Find-Preview "B9Split-$target").Current.IsEnabled
                Write-Host "Two guides and two shells: open=$show split=$split"
                if (!$show -or !$split) {
                    $list = Stop-BackgroundPad $list $workers $other
                    $list = Stop-BackgroundPad $list $workers $id
                    throw 'Extra guide tab disabled an eligible action.'
                }
            }
            Invoke-PadAction $list.Window "B9Show-$other"
            $list = Wait-BackgroundList 2 $other
            $null = Wait-ShellText ('U2-READY-' + $workers[$other].Id + '-' + ([guid]$other).ToString('D')) -Prompt
            if (!(Find-Preview "B9Show-$id").Current.IsEnabled -or !(Find-Preview "B9Split-$id").Current.IsEnabled) { throw 'A different session blocked this one.' }
            Invoke-PadAction $list.Window "B9Detach-$other"
            $list = Wait-BackgroundList 2
            if ($guides | Where-Object HasExited) { throw 'Detach closed a guide instead of the new tab.' }
        }
        $list = Stop-BackgroundPad $list $workers $other
        Invoke-PadAction $list.Window "B9Split-$id"
        $list = Wait-BackgroundList 1 $id
        $null = Wait-ShellText $identity -Prompt
        Invoke-SplitHeader Close $list.Window
        if (!$child.WaitForExit(12000)) { throw 'Pane close left PowerShell alive.' }
        $list = Wait-BackgroundList 0
        if ($Scenario -eq 'PowerShellMultiTab' -and ($guides | Where-Object HasExited)) { throw 'Split close damaged a sibling tab.' }
    } else {
        $hidden = New-ShellBarrier $id H
        $zero = New-ShellBarrier $id W
        $finish = New-ShellBarrier $id X
        try {
            Invoke-PadAction $list.Window "B9Split-$id"
            $list = Wait-BackgroundList 1 $id
            $first = Assert-SessionBinding $list $id $child 2 $true
            $null = Wait-ShellText $identity -Prompt
            Write-Host 'PowerShell prompt and WT_SESSION verified.'
            Invoke-PadAction $list.Window "B9Sample-$id"
            $receipt = Wait-ShellText 'U2-WAIT-H-40-[a-f0-9]{32}'
            $stamp = $receipt.Substring($receipt.Length - 32)
            if ($reflow) {
                $original = Wait-ShellGrid $id
                Confirm-ShellSize $hidden H 1 $original
                # Change the available space repeatedly while the first signal
                # is still outstanding. Only the latest panel should follow it.
                $gate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U5.$id.resize")
                try {
                    Suspend-ShellResize $list $id $original $gate
                    Resize-ShellWindow $list $original 10 2
                    Resize-ShellWindow $list $original -6 -1
                    Resize-ShellWindow $list $original -10 -2
                    # SetWindowPos returning is not a XAML layout barrier. Wait
                    # for the final half-width panel before releasing the worker.
                    Wait-Preview 'last burst geometry while the first signal is parked' {
                        $rect = (Find-ShellControl $id).Current.BoundingRectangle
                        if (!$rect -or [Math]::Abs($rect.Width - ($original.Width - 13 * $original.CellWidth)) -gt 2 -or
                            [Math]::Abs($rect.Height - ($original.Height - 5 * $original.CellHeight)) -gt 2) { return }
                        $facts = (Find-Preview "B9Row-$id").Current.HelpText
                        if (!$facts.Contains("signals=$($original.Signals + 1) settled=false paused=true")) { throw "Burst overtook the first signal: $facts" }
                        return $true
                    } | Out-Null
                } finally {
                    $null = $gate.Set()
                    $gate.Dispose()
                }
                $small = Wait-ShellGrid $id $original -1
                if ($small.Signals -ne $original.Signals + 2) { throw "Intermediate sizes were signaled: $($small.Facts)" }
                Confirm-ShellSize $hidden H 2 $small
                Resize-ShellWindow $list $small 26 5
                $normal = Wait-ShellGrid $id $small 1
                Confirm-ShellSize $hidden H 3 $normal
                $null = Wait-ShellText "U3-HISTORY-$stamp"
                $null = Wait-ShellText "U3-LONG-w{90}中文-$stamp"
            }
            Invoke-SplitHeader Hide $list.Window
            $list = Wait-BackgroundList 1 $id -Hidden
            if ((Find-Preview "B9Sample-$id") -or (Find-Preview "B9Show-$id")) { throw 'Input or second binding available while hidden.' }
            if ($reflow) {
                Resize-ShellWindow $list $normal -16 -3
                $elapsed = $list.Rows[$id].Tick
                Wait-Preview 'hidden layout has settled without a resize' {
                    $row = (Find-Preview "B9Row-$id").Current
                    if ($row.Name -match '已隐藏.+T\+(\d+)s' -and [int]$Matches[1] -gt $elapsed) {
                        if (!$row.HelpText.Contains("grid=$($normal.Size) ") -or !$row.HelpText.Contains("signals=$($normal.Signals) ")) { throw 'A hidden pane resized its grid.' }
                        return $true
                    }
                } | Out-Null
            }
            Resume-ShellWork $hidden
            $list = Wait-BackgroundList 1 $id -Hidden
            Invoke-PadAction $list.Window "B9Restore-$id"
            $list = Wait-BackgroundList 1 $id
            $restored = Assert-SessionBinding $list $id $child 2 $true
            if ($restored.leaf -ne $first.leaf -or $restored.content -ne $first.content -or $restored.anchor -ne $first.anchor) { throw 'Hide changed the bound leaf.' }
            $null = Wait-ShellText "U2-DONE-H-41-$stamp" -Prompt
            Write-Host 'Command completed while hidden. Checking the unfinished PSReadLine input.'
            Invoke-PadAction $list.Window "B9Sample-$id"
            $partial = [regex]::Escape("`$u2Text='中文'")
            $null = Wait-ShellText $partial
            if ($reflow) {
                $null = Wait-ShellText "U3-END-H-$($normal.Size)"
                $restoredSize = Wait-ShellGrid $id $normal -1
                Resize-ShellWindow $list $restoredSize 16 3
                $editing = Wait-ShellGrid $id $restoredSize 1
                $null = Wait-ShellText $partial
                if ($editing.Cursor -ne 18) { throw "Wrong cursor column after reflow of unfinished Chinese input: $($editing.Cursor)" }
                $null = Wait-ShellText "U3-LONG-w{90}中文-$stamp"
            }
            Invoke-PadAction $list.Window "B9Detach-$id"
            $list = Wait-BackgroundList 1
            Invoke-PadAction $list.Window "B9Show-$id"
            $list = Wait-BackgroundList 1 $id
            $tab = Assert-SessionBinding $list $id $child 4 $false
            $null = Wait-ShellText $partial
            Invoke-PadAction $list.Window "B9Sample-$id"
            $null = Wait-ShellText "U2-WAIT-W-41-$stamp"
            if ($reflow) {
                $wide = Wait-ShellGrid $id $editing 1
                Confirm-ShellSize $zero W 1 $wide
                $null = Wait-ShellText "U3-HISTORY-$stamp"
                $null = Wait-ShellText "U3-LONG-w{90}中文-$stamp"
            }
            $list = Reopen-BackgroundList $list $workers $zero
            Invoke-PadAction $list.Window "B9Split-$id"
            $list = Wait-BackgroundList 1 $id
            $last = Assert-SessionBinding $list $id $child 6 $true
            if ($last.content -ne $first.content -or $tab.content -ne $first.content -or $last.anchor -eq $first.anchor) { throw 'Reopen changed content or reused a stale anchor.' }
            $null = Wait-ShellText "U2-DONE-W-42-$stamp" -Prompt
            if ($reflow) {
                $null = Wait-ShellText "U3-END-W-$($wide.Size)"
                $narrow = Wait-ShellGrid $id $wide -1
                $null = Wait-ShellText "U3-HISTORY-$stamp"
                $null = Wait-ShellText "U3-LONG-w{90}中文-$stamp"
            }
            Write-Host 'Zero-window result and prompt verified; querying live variables.'
            Invoke-PadAction $list.Window "B9Sample-$id"
            $check = "U2-CHECK-中文-42-nested-$stamp"
            $null = Wait-ShellText $check -Prompt
            Write-Host 'Original runspace, cwd, Chinese input/output and zero-window work verified.'
            Invoke-PadAction $list.Window "B9Sample-$id"
            $null = Wait-ShellText "U2-WAIT-X-42-$stamp"
            if ($reflow) { Confirm-ShellSize $finish X 1 $narrow }
            if ($Scenario -eq 'PowerShellWindowlessExit') { Close-BackgroundWindow $list $workers }
            Resume-ShellWork $finish
            if (!$child.WaitForExit(12000) -or $child.ExitCode -ne 37) { throw 'Expected exit 37 from the original PowerShell.' }
            if ($Scenario -eq 'PowerShellWindowlessExit') {
                Reopen-BackgroundWindow
                Write-Host 'Shell exited with zero windows; same owner reopened.'
            }
            $window = Wait-Preview 'the sealed PowerShell result' {
                $label = (Find-Preview "B9Row-$id").Current.Name
                if ($label -match "已结束.*PID $($child.Id).*退出码 37" -and (Find-Preview "U2Review-$id").Current.IsEnabled) {
                    [PreviewWindows]::Hosts($owner.Id)[0]
                }
            }
            if ((Find-ShellControl $id) -or (Find-Preview "B9Show-$id") -or (Find-Preview "B9Split-$id")) { throw 'Dead shell still offered a binding.' }
            Invoke-PadAction $window "U2Review-$id"
            Wait-Preview 'final grid from the original shell' {
                $final = (Find-Preview 'U2FinalText').Current.Name
                $final -like "*$check*" -and $final -like "*U2-DONE-X-43-$stamp*"
            } | Out-Null
            Invoke-PadAction $window "U2Remove-$id"
            $list = Wait-BackgroundList 0
            if (Find-Preview 'U2FinalText') { throw 'Removed record still displayed.' }
        } finally {
            foreach ($event in @($hidden.Values) + @($zero.Values) + @($finish.Values)) { $event.Dispose() }
        }
    }
    if (![PreviewWindows]::CloseHost($owner.Id, $list.Window)) { throw 'Could not close the guide.' }
}
