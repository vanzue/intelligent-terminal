# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Dot-sourced only from the fresh PowerShell smoke driver. Exercise the native
# tab and pane controls, not a synthetic startup command or desktop input.
function Invoke-ForegroundPlus([IntPtr]$Window) {
    $plus = Wait-Preview 'one visible native New Tab button' {
        foreach ($name in 'U4NewTabHorizontal','U4NewTabVertical','CompactNewTabButton') {
            $button = Find-Preview $name -Window $Window
            if ($button -and $button.Current.IsEnabled) { return $button }
        }
    }
    Assert-Owner
    Write-Host "U4 invoking $($plus.Current.AutomationId)"
    $plus.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Get-GuideHeaders([IntPtr]$Window) {
    Assert-Owner
    if ($Window -notin [PreviewWindows]::Hosts($owner.Id)) { throw 'Guide window changed.' }
    $root = [Windows.Automation.AutomationElement]::FromHandle($Window)
    if ($root.Current.ProcessId -ne $owner.Id) { throw 'Wrong guide owner.' }
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty, 'PaneHeaderActivate')
    $root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition) | Where-Object {
        $_.Current.ProcessId -eq $owner.Id -and !$_.Current.IsOffscreen -and $_.Current.IsEnabled
    } | Sort-Object { $_.Current.BoundingRectangle.Top }
}

function Select-Guide([IntPtr]$Window, [int]$Index, [string]$Previous = '') {
    $buttons = @(Wait-Preview 'two vertically stacked ordinary leaves' {
        $items = @(Get-GuideHeaders $Window)
        if ($items.Count -eq 2 -and $items[0].Current.BoundingRectangle.Top -lt $items[1].Current.BoundingRectangle.Top) { $items }
    })
    Assert-Owner
    $buttons[$Index].GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Wait-Preview 'the selected ordinary pane identity' {
        $heading = (Find-Preview 'B9Status').Current.HelpText
        if ($heading -match '^target=(\{[0-9a-f-]+\}) ' -and $Matches[1] -ne $Previous) { $Matches[1] }
    }
}

function Test-ForegroundShell {
    $list = Wait-BackgroundList 0
    Invoke-ForegroundPlus $list.Window
    $id = Wait-Preview 'a foreground shell without a list Start or Show click' {
        $heading = (Find-Preview 'B9Status').Current.Name
        if ($heading -match '失败|未就绪') { throw $heading }
        if (!(Find-Preview 'U2Shell')) { return }
        $root = [Windows.Automation.AutomationElement]::FromHandle($list.Window)
        if ($root.Current.ProcessId -ne $owner.Id) { throw 'Wrong foreground owner.' }
        $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty, [Windows.Automation.ControlType]::Button)
        foreach ($button in $root.FindAll([Windows.Automation.TreeScope]::Descendants, $condition)) {
            $item = $button.Current
            if ($item.ProcessId -eq $owner.Id -and $item.IsEnabled -and !$item.IsOffscreen -and $item.AutomationId -match '^B9Detach-(\{[0-9a-f-]+\})$') { return $Matches[1] }
        }
    }
    $list = Wait-BackgroundList 1 $id
    $child = Get-ShellRoot $list $id -Foreground
    $first = Assert-SessionBinding $list $id $child 2 $false
    $identity = 'U2-READY-' + $child.Id + '-' + ([guid]$id).ToString('D') + '-Workspace-65001'
    $null = Wait-ShellText $identity -Prompt
    Write-Host "PowerShell owner=$($owner.Id) session=$id PID=$($child.Id)"
    Invoke-ForegroundPlus $list.Window
    Wait-Preview 'second foreground start rejected without a new guide' { (Find-Preview 'B9Status').Current.Name -match '请先把已打开的会话回到后台' } | Out-Null
    $list = Wait-BackgroundList 1 $id
    Invoke-PadAction $list.Window "U4Menu-$id"
    Invoke-PadAction $list.Window 'TabDetach'
    $list = Wait-BackgroundList 1
    Write-Host 'U4 detached via the native tab context menu.'

    # The owner receives a normal layout action with no command text. Both
    # ordinary controls run the fixed guide; neither may be replaced on detach.
    $handoff = Start-Process $Executable -WorkingDirectory $layout -ArgumentList '-w','0','split-pane','-H' -PassThru
    if (!$handoff.WaitForExit(15000) -or $handoff.ExitCode) { throw 'Guide split handoff failed.' }
    $guides = @(Wait-Preview 'the original and second guide processes' {
        $items = @(Get-Process ColdBindPad -ErrorAction SilentlyContinue | Where-Object Path -eq "$layout\ColdBindPad.exe")
        if ($items.Count -eq 2) { $items }
    })
    $bottom = Select-Guide $list.Window 1
    $top = Select-Guide $list.Window 0 $bottom
    $gate = [Threading.EventWaitHandle]::OpenExisting("Local\WT.U4.$($owner.Id).split")
    try {
        $null = $gate.Reset()
        Invoke-PadAction $list.Window "B9Split-$id"
        Wait-Preview 'split captured before selection changes' { (Find-Preview 'B9Status').Current.HelpText -eq "target=$top queued=true" } | Out-Null
        if ((Select-Guide $list.Window 1 $top) -ne $bottom) { throw 'The other leaf changed identity.' }
    } finally {
        $null = $gate.Set()
        $gate.Dispose()
    }
    Wait-Preview 'stale anchor rejected without fallback' { (Find-Preview 'B9Status').Current.Name -match '目标窗格已改变' } | Out-Null
    $list = Wait-BackgroundList 1
    if (@(Get-GuideHeaders $list.Window).Count -ne 2) { throw 'Changed the tree on stale delivery.' }
    Write-Host "U4 rejected stale split: selected $top, current $bottom"
    foreach ($generation in 4,6) {
        $target = if ($generation -eq 4) { $bottom } else { Select-Guide $list.Window 0 $bottom }
        Invoke-PadAction $list.Window "B9Split-$id"
        $list = Wait-BackgroundList 1 $id
        $binding = Assert-SessionBinding $list $id $child $generation $true -PaneCount 3
        if ($binding.anchor -ne $target -or $binding.content -ne $first.content) { throw 'The wrong leaf or shell was mounted.' }
        $null = Wait-ShellText $identity -Prompt
        $null = Wait-ShellGrid $id
        if ($generation -eq 4) {
            Invoke-SplitHeader Hide $list.Window
            $list = Wait-BackgroundList 1 $id -Hidden
            Invoke-PadAction $list.Window "B9Restore-$id"
            $list = Wait-BackgroundList 1 $id
            Invoke-SplitHeader Detach $list.Window
            $list = Wait-BackgroundList 1
            if ($child.HasExited -or ($guides | Where-Object HasExited)) { throw 'Native detach ended a terminal.' }
            Write-Host 'U4 native header detach preserved both guides and the shell.'
        }
    }
    Invoke-SplitHeader Close $list.Window
    if (!$child.WaitForExit(12000)) { throw 'Native pane close did not end PowerShell.' }
    $list = Wait-BackgroundList 0
    if (($guides | Where-Object HasExited) -or @(Get-GuideHeaders $list.Window).Count -ne 2) { throw 'Shell close damaged the ordinary tree.' }
    if (![PreviewWindows]::CloseHost($owner.Id, $list.Window)) { throw 'Could not close the guides.' }
}
