# Attachable terminals in Intelligent Terminal

**[G1 passed](12-validation-and-proof.md#m11-recording-connection); G2 is open.**
The [M1.2a native fixture](12-validation-and-proof.md#m12a-native-conpty) ran
through real ConPTY without a view. It verified structured CRT arguments,
creation evidence after fast exit, continued I/O after root exit and
[drain under backpressure](12-validation-and-proof.md#backpressure-cancellation-and-output-evidence).
The [M1.2b owner tests](12-validation-and-proof.md#m12b-handoff) use
`ContentManager` to retain and retire the same projected content without a
view. They cover [failure after root creation](12-validation-and-proof.md#reader-setup-failure-after-creation),
[sealed text screens, expiry and full-budget samples](12-validation-and-proof.md#retention-and-resource-samples).
The [M1.2c portable Debug preview](12-validation-and-proof.md#m12c-portable-preview)
now exercises the real window manager with a fixed native counter. The
[M1.2d native resize test](12-validation-and-proof.md#m12d-deferred-reflow)
checks that shrinking an alternate screen does not free the old primary's
budget. The [M1.2e recovery tests](12-validation-and-proof.md#m12e-local-recovery-loss)
block reopening the real preview executable and verify that existing work is
still manageable. M1.2f adds [matched recovery samples](12-validation-and-proof.md#m12f-recovery-resources)
and [limits on unfinished sequences and retained links](08-system-architecture.md#managed-output-limits).
[M1.2g](12-validation-and-proof.md#m12g-dec-page-capacity) charges DEC page
buffers only when allocated and includes temporary overlap during resize.
[M1.2h](12-validation-and-proof.md#m12h-decoded-images) limits decoded image
storage per terminal and across the owner, including copies and reallocation.
[M1.2i](12-validation-and-proof.md#m12i-variable-row-storage) accounts for
heap-backed row text and attributes. [B1](12-validation-and-proof.md#b1-owner-only-binding)
exercises exclusive claims, generation changes and retention in the real
owner with synthetic layout targets. [B2](12-validation-and-proof.md#b2-silent-first-frame)
uses a separate instrumented Debug build to show a silent retained grid in a
real tab and detach it without restarting the client. [B3](12-validation-and-proof.md#b3-cross-window-reattachment)
shows the same client in a second, same-size window, including output received
while detached. Closing the first window leaves the second one intact.
[B4](12-validation-and-proof.md#b4-measured-reflow) shrinks the destination
from 120 × 40 to 80 × 25 and verifies the wrapped text and cursor in the
first frame. [B5](12-validation-and-proof.md#b5-resize-lifecycle) checks
window close and client exit during resize, then separately retries a failed
presentation six times without restarting the client. [B6](12-validation-and-proof.md#b6-fixed-interaction-round-trip)
checks fixed keyboard and mouse events against the native client's own input
handle in both windows, and checks that local scrollback stays local.
[B7](12-validation-and-proof.md#b7-focus-and-selection) checks XAML focus,
selection and text services across tab switches and focused detach. It exercises
a fixed Chinese text commit, not a real IME candidate session. [B8](#try-the-b8-input-pad)
provides a separate hands-on Debug fixture for that manual check.
[B9](#try-the-b9-background-list) keeps several fixed pads in the same owner
with no visible windows. [U1](12-validation-and-proof.md#u1-one-terminal-in-a-split-or-a-tab)
places one of those same pads in a real split or a new tab. [U2](12-validation-and-proof.md#u2-real-powershell-session)
uses the same runtime and presentation path with a real local PowerShell 7.
[U3](12-validation-and-proof.md#u3-measured-powershell-viewport) fits that shell
to the available panel. [U4](12-validation-and-proof.md#u4-native-entry-and-detach)
starts a managed shell directly from the tab bar. [U5](#try-the-u5-powershell-sessions)
lets distinct shells occupy adjacent panes, separate tabs or different windows
of the same owner. [U6](12-validation-and-proof.md#u6-managed-workspace) starts
directly in a managed shell, with a collapsible session list, two split
directions and a process-free chooser. [U7](12-validation-and-proof.md#u7-whole-window-recovery)
restores a complete live window. [U8](#try-the-u8-workspace) uses native tab
commands, a dedicated profile menu entry and four split directions. Collapsing
the session list returns its full height to the terminal. These tests do not
enable a public Attach button, general launch or external input.
Production resource limits remain open.

**A terminal is independent of its presentation.** Start a shell, a build or
an agent once. Show it in a pane now, later, or never. Detach the view and
the program continues. Reattach to the same screen, not a replay of its log.

```text
Application  <---->  Terminal  <---->  View (optional)
TUI behavior         VT and grid       pane in a tab
```

Here, “container” means an interactive terminal, not a sandbox or an agent
runtime. Headless is the same terminal with **zero attached views**, not a
second execution engine. The initial scope is one Terminal process and at most
one attached view per terminal. No new daemon is required. A live terminal
does not survive the exit of the Terminal process.

The [Terminal Server design](17-terminal-server.md) maps today's COM calls
to their owners. All nine GUI-dependent reads share a presentation directory:
[five pane reads](17-terminal-server.md#ts4a-legacy-pane-directory) and
[four window and context reads](17-terminal-server.md#ts4b-live-hosts-and-context).
[Legacy commands](17-terminal-server.md#ts4c-pane-commands) and
[event routing](17-terminal-server.md#ts4d-event-routing-and-subscriptions)
use the same snapshot providers, not a second index of sessions. COM no
longer searches a window or dispatches to a page. The runtime and the
legacy pane adapter share process observations. [Hide, Keep Running and Detach](17-terminal-server.md#ts21-pane-visibility-and-retention)
retain different things; none creates a second execution record. There is no
new public command or separate runtime executable. The [session smoke test](12-validation-and-proof.md#ts4c-pane-commands)
checks the same counter in a visible split, hidden split, kept group and
windowless owner, plus a separate unbound terminal that is not a pane.
It verifies input using acknowledgements from the addressed counter, not
just the return value of a dispatch call. The [event checks](12-validation-and-proof.md#ts4d-event-routing-and-subscriptions)
verify per-tab delivery and distinguish live from kept notifications.
[TS5a](17-terminal-server.md#ts5a-a-cross-process-screen-replica) tests a
separate read-only **viewer process**, not a separate production server.
[TS5b](17-terminal-server.md#ts5b-native-atlas-viewer) uses the real Atlas
renderer in that process and compares its pixels with a local terminal.
[TS5c](17-terminal-server.md#ts5c-interactive-atlas-viewer) runs a real
PowerShell behind a replaceable, interactive Atlas window.

Start with [the terminal and its view](attachable-terminals.md) and
[agent interaction and scheduling](00-agent-interaction.md). A user showing
or hiding a worker must not change who receives its result or wake the model.

## Try the TS5c PowerShell viewer

**A real local PowerShell 7, not a sandbox.** Use this for short experiments,
not important work. This separate Debug layout hosts one shell for up to
15 minutes **including detached time**. It does not adopt an existing shell,
use the installed Terminal or connect to the U5 preview. PowerShell 7 with
its bundled PSReadLine must be installed under Program Files.

In a native ARM64 or x64 VS developer PowerShell 7 at the repository root:

```powershell
$lab = '.\src\cascadia\UnitTests_Control\Run-ScreenReplica.ps1'
$launch = & $lab -Atlas -PowerShell -StageOnly
& $launch  # keep this path: staging again creates a different owner
```

1. Compare the application, owner and viewer PIDs in the title with `$PID`
   and `$env:WT_SESSION` in the shell. Run `$x = 40` and, optionally, create
   and enter a subdirectory under the lab's `Workspace`.
2. Type `$word = '中文'` but **do not press Enter**. Finish choosing any IME
   candidate first. Press **Ctrl+Shift+R**. Only the viewer PID and binding
   should change. Press Enter in the new window, then try `$word; $x; $PWD`.
3. Resize the window. Check `[Console]::WindowWidth` and
   `[Console]::WindowHeight` against the header. Try scrolling the history
   and dragging a selection. Clipboard integration is not part of this lab.
4. Run `Start-Sleep 10; $x += 2; $x` and close the viewer with **X**. After
   ten seconds, launch **the very same** `ScreenPowerShell.cmd` again. The
   output should include `42`. Check `$PID; $env:WT_SESSION; $word; $x`
   again. A second launch while already attached does not start another shell.
5. Type `exit` to finish, or press **Ctrl+Shift+Q** twice within five seconds
   to request termination. A subsequent launch starts a new shell. The hidden
   test host must stay alive for reattachment to work.

The updated **TS5c.1** window uses Terminal's Campbell ANSI palette. Wait
for the `PS>` prompt before typing. A click, restored focus or a display
change asks Atlas to redraw even on a quiet shell. **Ctrl+Shift+F5** requests
that same local redraw; it does not send a command or restart PowerShell.
If the header says input is paused, wait for a visible frame before typing.

The [test results](12-validation-and-proof.md#ts5c-interactive-powershell)
distinguish an actual window submission, [readable command text](12-validation-and-proof.md#ts5c1-powershell-text-visibility),
offscreen rendering and application input receipts. The counter shortcuts
below do **not** apply in this viewer.

## Try the TS5 screen replica

This is a fixed native counter in a real ConPTY, not an interactive shell.
It runs for up to two minutes. The test host owns the parser and grid.
Choose `AtlasViewer.exe` with `-Atlas` or the simpler GDI `ScreenViewer.exe`
without it. Neither viewer has a connection to the application or a VT parser.
From a native ARM64 or x64 VS developer PowerShell 7 at the repository root:

```powershell
$lab = '.\src\cascadia\UnitTests_Control\Run-ScreenReplica.ps1'
& $lab -Atlas -Demo # build and open a disposable Atlas viewer
# Or create a reusable manual directory without starting it:
$launch = & $lab -Atlas -SkipBuild -StageOnly
& $launch
```

- **Space** freezes only the viewer. Resume and watch the application tick
  jump ahead. **D** discards one frame. On the next update, the viewer
  detects the missing revision and requests a complete screen.
- **F5** in the Atlas viewer exercises device recovery. The viewer rebuilds
  its own graphics resources without replacing the process or requesting
  another screen from the owner. Watch the `rebuilds` counter.
- **R** exits the viewer process. The owner waits for another real application
  tick with no viewer, then starts a replacement. Compare the owner and viewer
  PIDs in the title bar and the application PID in the grid. Only the viewer
  PID and binding should change. Screen revisions restart at the new binding.
- **Esc** or the window's **X** ends the demo. Leave the test runner alive
  while using it. These keys are local display actions, not terminal input.

The [Atlas tests](12-validation-and-proof.md#ts5b-native-atlas-viewer) distinguish
actual HWND submissions from offscreen pixel comparisons. F5 simulates a
device-removed result for this one renderer; it does not reset a system GPU.
This lab does not attach to U5 or any existing shell.

## Try the U8 workspace

This is the multi-pane Windows Terminal experiment, **not** the standalone
Atlas viewer. Use it for short tests only. It starts a **real local PowerShell
7** in the layout's `Workspace` directory. The three-record and 15-minute
limits from U5 still apply, including time in the background. No existing
shell, installed Terminal or other lab is adopted.

From a native ARM64 or x64 VS developer PowerShell 7 at the repository root:

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
$exe = & $probe -Workspace -StageOnly # add -SkipBuild if binaries are current
& $exe
```

1. The first terminal is already PowerShell. Run `$x = 40; $PID` and type
   `$word = '中文'` without pressing Enter. Finish choosing any IME candidate.
   Close the **window**, then run `& $exe` again. With one live detached
   record and no other window it opens that same session. Press Enter and
   check `$word; $x; $PID`. Repeating `-StageOnly` creates a different owner.
2. Right-click the selected tab and choose **Split tab** for an automatic
   split. For a specific edge, open the menu beside **+** (or press
   **Ctrl+Shift+Space**) and choose right, down, left or up. **Alt+Shift+Plus**
   and **Alt+Shift+Minus** split right and down. **+**, **Ctrl+Shift+T** and
   the **PowerShell 7 · 工作区 (15 分钟)** menu entry create a managed tab.
   All use the same fixed recipe, not the command line of another profile.
3. Use **会话** in the tab row or compact sidebar to open the list. The time
   is the active session's remaining lifetime; reattachment does not reset it.
   **收起** returns the space to the terminal. The **+** dropdown also toggles
   the list. **新建后台** starts a shell without a view. For a background
   record choose **打开**, **右侧打开** or **下方打开**. **回到后台** withdraws
   only the chosen view. Detaching the last one shows **会话中心**, not
   another console.
4. In a single window with **all** the live sessions attached, move a divider,
   choose a pane other than the last one created, then close the **window**.
   Run `& $exe` again. Check the tab order, selected tab, split directions,
   proportions and focused pane. Check `$PID` and variables in each shell.
   Hidden panes stay hidden. A restored inactive tab or hidden pane only
   becomes interactive after it has been shown and painted.
5. If the new window is too small, enlarge it and click **重试恢复布局**.
   You can instead choose a single session. Explicitly detached sessions,
   multiple live windows, mixed or changing layouts and ended applications
   are not silently combined. A second window (`& $exe -w new`) is a chooser,
   not a request to take over another window's views.
6. **Ctrl+Shift+W** closes the selected pane, including its shell. Closing
   a tab ends its shells. A natural `exit 37` leaves a record for explicit
   final-screen review and removal. The **window's X** is different: it
   detaches its views and lets the sessions keep running.

This is **live recovery**, not persistence. The same owner must be alive;
it does not recover after the host exits or Windows restarts. Pinned tabs,
zoom, multiple-window restoration and custom profiles are out of scope.
See [local actions](03-layout.md#u8-native-actions), [layout recovery](03-layout.md#u7-whole-window-recovery)
and [automated evidence](12-validation-and-proof.md#u8-native-actions).
The earlier `-PowerShell` lab below still uses a guide and a fixed list.

## Try the U5 PowerShell sessions

**This is a real local shell, not the B9 text pad or a sandbox.** Use only
short experiments. The lab stops each session after 15 minutes, allows up to
three records and permits **one view per shell**, not one per application.
Each shell starts without a view at 88 × 24. Its first measured view and
later resizes change that grid.
It requires PowerShell 7 and its bundled PSReadLine under the standard Program
Files installation. No existing shell or installed Terminal is adopted.

From a restored native ARM64 or x64 VS developer PowerShell 7 at the repo root:

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
$exe = & $probe -PowerShell -StageOnly # add -SkipBuild if binaries are current
& $exe
```

1. In the **PowerShell lab only**, click the native **+** to open shell A.
   Choose **新建 PowerShell** to start shell B in `Workspace` without a view.
   With A selected, click **分屏打开** on B. Alternatively, **Alt + click** the
   native **+** to start a new shell beside the selected terminal. Click **+**
   again to open a third shell in another tab. Use **定位** on a row to select
   its tab and pane without creating another binding. The + button will not replace it.
2. Run `$x = 42; $PID`. Resize the window and compare the row's **columns × rows**
   with `"$([Console]::WindowWidth) × $([Console]::WindowHeight)"`. Leave
   `$s = '中文'` unsubmitted. Hide via the pane header, resize the window and
   choose **恢复**. Choose **回到后台** from the shell's pane header, its
   single-pane tab's context menu or the session row. Open the same row in
   the other placement, then press Enter and run `$s; $PID; $x`. Hiding or
   detaching does not shrink the application to zero cells.
3. Run `Start-Sleep 10; $x++; $x` and close the **window** with X. Its
   attached sessions go back to the list, including hidden and inactive
   leaves. Reopen **the same executable** with `& $exe`. Use **打开** to put
   A in a tab, then run `$PID; $x`: expect its original PID and 43. Running
   the staging script again creates another owner, not a connection to this one.
4. Run `exit 37`. After finalization, the row shows the exit code. Choose
   **查看末屏** for a text-only view of the sealed screen and **移除记录** to
   release it. The screen is not a restart prompt or complete scrollback.
   Closing a **pane** requests termination of that shell. Closing a **tab**
   closes all of its attached shells. **终止** requires a second click on the
   same row within five seconds in the same window.
5. For two windows, run `& $exe -w new` while one window is open. A shell
   bound elsewhere is labeled **另一窗口已打开**. Detach it there before
   reopening it here. Closing one window leaves the other window's views alone.

The foreground and background paths start the same fixed PowerShell. The
ordinary profile menu, startup, shortcuts and command-line `new-tab` are not
alternate entry points for the lab; the default ordinary tab is a guide.
The experiment skips user profiles and PSReadLine history saving. It does
not persist live sessions across owner exit. Stop all sessions before
removing the layout; keep any files you created in `Workspace`. The
[automated smoke cases](12-validation-and-proof.md#u5-concurrent-shell-views)
use separate disposable directories, never the hands-on executable.

## Try the B9 background list

Use the same native VS developer PowerShell 7 as B8. Keep the path printed
by this command; running the script again creates a **different** owner.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
$exe = & $probe -Background  # -StageOnly prepares it without opening a window
# Add -SkipBuild if the instrumented DLLs and OpenConsole are current.
```

1. Choose **新建后台终端**. The row is a fixed line editor, not a shell. Note
   its PID and clock. Choose **分屏打开** to show it beside the guide. Enlarge
   the window or choose **打开** for a new tab if the split cannot fit.
2. Type sample text without Enter. Use Hide on the exercise pane header. The
   row says **已隐藏** and its clock advances. Choose **恢复** to reveal the
   same leaf. Hiding a split does **not** free its binding.
3. Choose **回到后台**. The guide reclaims its space. Choose **打开** on the
   same row. The new tab should show the same PID and unfinished line. Detach
   again before showing a different pad.
4. Close the **window** with X. Finish IME composition first if prompted.
   Reopen that exact executable with `& $exe` or by double-clicking it. The
   same pads should be listed with higher clocks and no automatic attach.
5. Closing the exercise **pane** or its **tab** ends the pad. Alternatively,
   use **终止** then **确认终止** within five seconds to stop a specific row.
   Stop all pads before deleting the disposable layout.

The [B9 experiment](12-validation-and-proof.md#b9-background-list) allows three
88 × 24 pads, one visible at a time, for up to 15 minutes per pad. No text is
saved for restart. Killing the owner or rebooting loses the sessions. The
installed Terminal, B8 and the ordinary counter preview keep their own rules.

## Try the B8 input pad

From a restored native ARM64 or x64 VS developer PowerShell 7 at the repo root:

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
$exe = & $probe -Manual  # add -SkipBuild if the instrumented DLLs are current
```

The script opens one disposable portable Debug layout. The first tab is a
static guide. **输入练习** is a fixed line editor, not a shell. Use only sample
text. There is no command execution in the pad, file save or session recovery.

1. Type `你好` in window A without pressing Enter. Note the PID and `T+…s`.
2. Choose **解绑**. Wait for the client's clock to advance, then choose
   **新窗口继续**. The same unfinished line and PID should appear in B.
3. Continue typing, use Backspace, press Enter and check the next numbered
   prompt. To return, detach in B, switch to A and choose **在此继续**.
4. Follow the [manual IME checks](12-validation-and-proof.md#b8-hands-on-input-pad).
   **结束实验** stops the pad. Closing its attached tab/window or the last
   window also stops it. The experiment ends after 15 minutes.

Close **all** lab windows before relaunching with `& $exe` or deleting its
portable directory. The installed app and the counter preview below are
separate. `-ManualSmoke` instead drives fresh test copies with fixed text and
removes them; it never drives the operator's `-Manual` layout.

## Try the local preview

Use the [staged executable](12-validation-and-proof.md#m12c-portable-preview),
not the installed app or a new build directory. In **Background terminals / Preview**:

1. Select **Start counter** and **Run 10s**. Note both session IDs. Neither
   counter opens a tab. The ordinary shell below the list is separate.
2. Close the window with **X**, wait about 15 seconds, then reopen **the same
   executable**. The long counter should have advanced with its original PID
   and session. The brief one should read **Finished · Counter 10**.
3. **Close** removes only that row and stops its program if still running.
   **Quit preview** asks before stopping all work. Try **Cancel** first.

The long counter runs for up to 15 minutes. Finished screens normally expire
10 minutes after sealing. A different portable directory starts a different
owner. This experiment does not recover work after the owner process dies.

If the launcher becomes inaccessible, the preview pauses new starts. With
no ordinary window left, **Background terminal recovery** appears without
starting another shell. Its **Close** buttons still work. **X** minimizes
this fallback; it goes away when the original route is available again or
there is nothing left to manage.

## M0: what must be true before implementation?

Start with the [ten end-to-end scenarios](15-scenario-walkthroughs.md) for the
user-visible outcomes. The [decision register](06-review.md#decision-register)
and [reverse review](14-design-resolutions.md) explain their constraints.

The first profile is deliberately narrow: a native Windows program starts
independently in an existing Terminal process. An authorized caller can inspect the live
grid, show it, detach it and wait for the original connection. Provider support
is optional. A hidden tab, replayed log or second launch does not qualify.

| Design question | Authoritative contract |
| --- | --- |
| Who owns a terminal with no window? What is bounded? | [System boundary, ownership and lifetime](08-system-architecture.md) |
| Which operation wins a race? What may be rolled back? | [State transitions and transactions](09-state-machines.md) |
| How can the first query and the first frame work without prior layout? | [The grid before first paint](10-headless-rendering.md) |
| How does a later caller get authority without launching twice? | [Authorization and reconciliation](11-protocol-and-authorization.md) |
| What follows from the design, and what still needs runtime evidence? | [Verification gates](12-validation-and-proof.md) and [reproducible ordering checks](13-interleavings.md) |
| What can the first change do, and where must it stop? | [M1.1 handoff](16-architecture-review.md#m11-handoff) |

The [M0–M5 roadmap](07-technical-roadmap.md) separates design review from
native, UI, protocol and provider qualification. Sections 00–05 also describe
optional extensions. When in doubt, the [first profile](08-system-architecture.md)
limits what may be advertised.

## Two examples

1. **Fire-and-forget.** A build tool saves a [request reference](11-protocol-and-authorization.md#the-logical-caller-keeps-the-reference),
   starts the test runner headless, receives its `session_id` and exits. The user
   opens the running tests in a split, detaches, then checks final output if
   retained. No new test run is started.
2. **Connected (extension).** A coding agent starts a worker. The user can steer it from
   its pane while the worker can ask the parent a question. The parent receives
   the result through the application protocol. Finishing a task does not have
   to end the conversation, exit the CLI, or close the pane.

A server-backed application may already have created the worker. In that case
start **one client attached to that session**, not another worker with the
same prompt. The local terminal hosts the client, not the remote execution.

## Architecture at a glance

![Current layout-dependent startup and three gaps: headless grid initialization, lookup without a pane and attaching one terminal at a time](architecture.svg)

[Open the vector diagram](architecture.svg) · [中文大图 (PNG)](architecture.zh-CN.png)

The top strip shows today's startup dependency. The diagram below it maps the
[reviewed baselines](06-review.md) to the proposed first round trip. Reuse
means a building block exists, not that the end-to-end behavior is working.

```text
Presentation    Human <-> pane / native TUI or structured controls
                                       | input and state
Communication   Parent <-> scoped session endpoint / inbox <-> human controls
                                       | typed intents and receipts
Scheduling      Recipient runtime: answer a wait, steer, queue, start or stop

Control         Authorized caller -> wtcli -> WT Protocol -> terminal content
View binding    Terminal content <-> TermControl in a window/tab, if attached
```

This diagram shows responsibilities, not a required process tree. In the
stdio-only case an adapter owns the worker's pipes and provides the human UI.
There is no requirement for a new broker or for application data to pass
through the Terminal UI thread.

- **Terminal** owns the logical screen, process evidence and optional view.
  Terminal operations address a connection; agent messages address a conversation.
- **The agent framework** owns delegation, task state and completion. The
  recipient runtime orders human and agent actions for each session. Steer is
  one possible scheduling action, not the transport or the default for results.
- **Adapters** bind authorized endpoints to views, report supported actions and
  translate them into a particular provider protocol. A terminal address alone
  grants no read, write or process-control authority.

Do not conflate a background tab (attached but not selected), a headless
terminal (no attached view), and a fire-and-forget launch (no ongoing caller
required). A connected parent can exchange application messages while the
terminal has no view. A fire-and-forget CLI can still use its own mailbox.

## Reading order and scope

| Priority | Contract | Question for review |
| --- | --- | --- |
| P0 | [Attachable terminals](attachable-terminals.md) | How does a full-screen application keep working without a view? |
| P0 | [Agent interaction and scheduling](00-agent-interaction.md) | What is shown, what is sent, and when does the receiving agent act? |
| P0 | [Launch and receipts](01-launch.md) | What exactly may the caller conclude when creation returns? |
| P0 | [Identity and lifecycle](02-identity-and-lifecycle.md) | What survives a move, exit, restart or replacement? |
| P1 | [Layout and focus](03-layout.md) | Can a second caller arrange workers without stealing input? |
| P0–P2 | [Observation and input](04-observation.md) | Which snapshots, events and streams are safe to consume? |
| P0 design / P2 optional transport | [Connected I/O](05-connected-io.md) | Which interface carries each interaction, and who owns the streams? |
| Review | [Evidence and decision register](06-review.md) | Which decisions have a proposed answer, and what must still be demonstrated? |

P0 reviews both the terminal contract and the agent interaction contract. A plain
CLI needs no agent support to launch or inspect a process. Replacement is a
separate extension. An agent integration must say how it receives, schedules
and displays messages before claiming interactive support. P1 adds richer layout and observation. A new
transport is a separate P2 decision, not a prerequisite for that discussion.
Priorities are discussion order, not a release commitment. Contract examples
use proposed operation names and illustrative values, **not** runnable flags.

## Compatibility and authority

Keep [existing wtcli behavior](../../wtcli-commands.md) for ordinary panes and
preserve connection-based identifiers. Managed content must also satisfy the
[legacy compatibility gate](11-protocol-and-authorization.md#authorization-lifecycle).
New contracts must be discoverable through capabilities. Reject unsupported
semantics before mutation rather than ignoring fields or silently changing a
split into a tab. No global replacement of tmux, implicit
agent routing or changes to normal shell and assistant-pane behavior.

Follow the [Terminal security model](../../security-model.md). A request from a
WTA agent stays on the owning helper's confirmation-gated session action path;
a proposal accepted for review is **not** a launch receipt. External integrations
need explicit scoped authorization, not ambient trust from a GUID, environment
variable or command name. The draft does not enable any new integration by default.
