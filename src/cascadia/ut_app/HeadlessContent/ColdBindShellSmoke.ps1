# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Dot-sourced only by the isolated PowerShell smoke driver. All input is a
# sequence of fixed actions on a fresh layout. No global keyboard or clipboard.
function Get-ShellRoot($List, [string]$Session) {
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
    Wait-Preview 'PowerShell code executing before first attach' {
        if ($process.HasExited -or (Find-Preview 'U2Shell')) { throw 'Expected a running shell without a view.' }
        $signal = $null
        if ([Threading.EventWaitHandle]::TryOpenExisting($started, [ref]$signal)) {
            try { $signal.WaitOne(0) } finally { $signal.Dispose() }
        }
    } | Out-Null
    return $process
}

function Wait-ShellText([string]$Pattern, [switch]$Prompt) {
    $stage = if ($Pattern -match '^U2-([A-Z]+(?:-[HW])?)') { $Matches[1] } else { 'partial input' }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    Wait-Preview "PowerShell $stage in the bound control" {
        $status = (Find-Preview 'B9Status').Current.Name
        if ($status -match '失败|未就绪') { throw $status }
        $view = Find-Preview 'U2Shell'
        if (!$view -or $view.Current.ClassName -ne 'TermControl') { return }
        $provider = $view.GetCurrentPattern([Windows.Automation.TextPattern]::Pattern)
        $text = $provider.DocumentRange.GetText(8192)
        $atPrompt = $text.TrimEnd().EndsWith('U2>')
        $match = [regex]::Match($text, $Pattern)
        if ($match.Success -and (!$Prompt -or $atPrompt)) { return $match.Value }
        if ($watch.Elapsed.TotalSeconds -gt 15) {
            # Only report structural facts about the fixed test, not buffer text.
            $markers = [regex]::Matches($text, 'U2-(?:READY|(?:WAIT|DONE)-[HW]-\d+|CHECK-(?:中文)?-\d+)')
            throw "PowerShell ${stage}: matched=$($match.Success) prompt=$atPrompt cells=$($text.Length) markers=$($markers.Value -join ',')"
        }
    }
}

function New-ShellBarrier([string]$Session, [ValidateSet('H','W','X')][string]$Phase) {
    $prefix = 'Local\WT.U2.' + ([guid]$Session).ToString('D') + '.' + $Phase
    $events = @{}
    foreach ($kind in 'resume','done') {
        $created = $false
        $events[$kind] = [Threading.EventWaitHandle]::new($false, 'ManualReset', "$prefix.$kind", [ref]$created)
        if (!$created) { throw 'Unexpected duplicate shell barrier.' }
    }
    return $events
}

function Resume-ShellWork($Barrier) {
    if ($Barrier.done.WaitOne(0)) { throw 'The shell advanced before the fixture released it.' }
    $null = $Barrier.resume.Set()
    if (!$Barrier.done.WaitOne(10000)) { throw 'No acknowledgement from the original PowerShell runspace.' }
}

function Test-PowerShellSession([ValidateSet('PowerShellMultiTab','PowerShellRoundTrip','PowerShellWindowlessExit','PowerShellStop')][string]$Scenario) {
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
    if ($Scenario -in 'PowerShellStop','PowerShellMultiTab') {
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
            if ((Find-Preview "B9Show-$id").Current.IsEnabled -or (Find-Preview "B9Split-$id").Current.IsEnabled) { throw 'A second simultaneous view was offered.' }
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
            Invoke-SplitHeader Hide $list.Window
            $list = Wait-BackgroundList 1 $id -Hidden
            if ((Find-Preview "B9Sample-$id") -or (Find-Preview "B9Show-$id")) { throw 'Input or second binding available while hidden.' }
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
            Invoke-PadAction $list.Window "B9Detach-$id"
            $list = Wait-BackgroundList 1
            Invoke-PadAction $list.Window "B9Show-$id"
            $list = Wait-BackgroundList 1 $id
            $tab = Assert-SessionBinding $list $id $child 4 $false
            $null = Wait-ShellText $partial
            Invoke-PadAction $list.Window "B9Sample-$id"
            $null = Wait-ShellText "U2-WAIT-W-41-$stamp"
            $list = Reopen-BackgroundList $list $workers $zero
            Invoke-PadAction $list.Window "B9Split-$id"
            $list = Wait-BackgroundList 1 $id
            $last = Assert-SessionBinding $list $id $child 6 $true
            if ($last.content -ne $first.content -or $tab.content -ne $first.content -or $last.anchor -eq $first.anchor) { throw 'Reopen changed content or reused a stale anchor.' }
            $null = Wait-ShellText "U2-DONE-W-42-$stamp" -Prompt
            Write-Host 'Zero-window result and prompt verified; querying live variables.'
            Invoke-PadAction $list.Window "B9Sample-$id"
            $check = "U2-CHECK-中文-42-nested-$stamp"
            $null = Wait-ShellText $check -Prompt
            Write-Host 'Original runspace, cwd, Chinese input/output and zero-window work verified.'
            Invoke-PadAction $list.Window "B9Sample-$id"
            $null = Wait-ShellText "U2-WAIT-X-42-$stamp"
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
            if ((Find-Preview 'U2Shell') -or (Find-Preview "B9Show-$id") -or (Find-Preview "B9Split-$id")) { throw 'Dead shell still offered a binding.' }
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
