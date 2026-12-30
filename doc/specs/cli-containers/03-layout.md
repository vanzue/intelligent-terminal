# P1: layout, titles and focus

[Overview](README.md) · [Identity](02-identity-and-lifecycle.md)

**Goal:** keep a usable main terminal while workers appear, move and disappear.
A user typing in another pane must not submit their command to a new worker.
The focus rules below apply to [P0 launch](01-launch.md) and [attaching a
view](attachable-terminals.md) even without layout APIs.

## The four targets are not interchangeable

The originating pane, the requested split anchor, the selected tab in each
window and the keyboard focus owner can all differ. Anchor placement to the
explicit target. A background operation must not activate a window, switch a
tab, move keyboard focus, change which leaf will receive input when a tab is
revisited, or redirect an in-progress text composition. Do not save a stale
focus snapshot and restore it over a newer user selection.

A foreground request may select the new leaf only after it is installed.
Report creation separately from any failure to activate the window. A title
change must never be interpreted as a focus request. Keep keyboard navigation
and accessible pane names usable; do not announce streaming text as repeated
focus changes. Status cannot depend on color alone.

A headless terminal has a grid size, not a rectangle in this layout. It does
not occupy a hidden split. Attach names **both** the terminal to show and a
separate destination (a window for a new tab, or an anchor for a split).
Validate both at commit. A rejected placement leaves the terminal headless.
Stage the destination without changing live size or focus. After publication,
report a display or resize error separately; never claim that an already
observed resize was undone. See the [binding transaction](09-state-machines.md).
Detaching a leaf lets its neighbors reclaim the space; reattaching elsewhere
does not restore an obsolete rectangle or undo a user's intervening resize.

## Destination identity

[Window creation](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L308)
can reuse an ID: close window 2 while 1 remains and the next window can be 2.
A fresh lookup of `2` after approval is **not** revalidation.

- At target selection, resolve the current owner and window to a non-reused
  incarnation or a weak reference to that exact registered object. Carry it
  through approval, claim, layout and publication. Do not keep a closing window
  eligible by retaining an object reference. If the user selected a target in
  an earlier snapshot, carry its owner-bound selection reference, not just an
  integer. A bare number identifies a candidate for fresh selection only.
- For a new tab, verify the installed tab belongs to that window. For a split,
  also capture the stable tab ID, anchor connection and binding generation,
  requested side and fraction, and layout revision. Verify the new leaf is at
  that anchor in the staged tree, not merely somewhere under the right window.
- Compare the observed destination to the immutable selection **before**
  publishing it. A destroyed or replaced window, moved anchor, changed layout
  or inconsistent insertion aborts the claim. Require a new selection; no
  fallback to the current window. Keep the committed binding distinct from
  a later location snapshot.

### Selected leaf in the PowerShell lab

[U4](12-validation-and-proof.md#u4-native-entry-and-detach) admits a right
split beside the selected ordinary terminal in a visible non-zoomed tree.
[U5](12-validation-and-proof.md#u5-concurrent-shell-views) also accepts an
already mounted shell as the anchor. Exclude hidden panes, agents including
stashed helpers, group retention, content transfers and views still awaiting
their first frame. This is placement beside existing terminals, not adoption
of unmanaged connections.

[Capture](../../../src/cascadia/TerminalApp/IndependentSplit.h) records the
tab and selected anchor, a preorder sequence of weak pane identities, branch
orientations and ratios, and every terminal's layout, content and connection
identity. Recheck those facts at delivery. Measure the selected pane, not the
whole tab. After staging, the only permitted difference is the selected leaf
becoming a vertical split with the original terminal first and the new host
second. If verification fails, remove only that host. Do not reconstruct the
other terminals or fall back to the newly focused pane.

For a managed anchor, compare the exact window witness, tab, leaf GUID,
content ID, session and **binding generation** at claim and commit. The
generation matters even with an unchanged session, leaf and content ID. A
new tab cannot reuse an occupied tab ID. Once installed, neither sibling
owns the other. An original root can become a branch and a split child can
be promoted to the root. Resolve the layout content key and original
`IPaneContent` again for focus, detach and close.

### U6 workspace destinations

[The workspace](README.md#try-the-u8-workspace) is a separate instrumented
layout. The unqualified first new-tab request gets a synchronous XAML-only
landing tab. It has no terminal, process, binding or entry in the session
registry. Once the page has an HWND and a stable layout, the first launch
uses the same `StartIndependent` and binding path as **+**. Remove only the
landing tab, by identity, after the real presentation succeeds. On an
explicit last detach or natural exit install the landing surface before
removing the leaf. Never do that during window shutdown.

Reopening from zero windows may capture exactly one live unbound record.
Pin its GUID and generation, wait for any outstanding resize and consume the
request only once. Missing, changed, sealed, ambiguous or already mounted
work does not authorize launching a replacement. A separate window starts
as a chooser when there is another live window. A collapsed list has no
bearing on binding or visibility of the underlying terminals.

A U6 request captures **right** or **below** with the original anchor. Check
both the selected leaf's actual rectangle and native split eligibility before
launch. Account for two sets of headers and borders even on the first split.
A geometry change need not change the tree identity, so check again at
delivery. Placement still validates the actual new leaf after XAML layout.
The original child stays first; the branch is vertical for right, horizontal
for below. An unforeseen failure after a successful start leaves the one
record available to open, not an automatic second launch.

### U7 whole-window recovery

U7 extends the U6 singleton rule, not Keep Running. **Window X** may leave
one in-memory plan if the last window covers *every* independent record with
live managed leaves. Do not infer a tree from list order or include a session
that the user explicitly put in the background. An unsupported, incomplete,
pinned, zoomed, transferring or multi-window layout falls back to individual
selection. A closed pane or tab is not an instruction to recreate a process.

**Capture before detach, publish after detach.** First let every affected
text provider veto closure. The [plan](../../../src/cascadia/TerminalApp/WorkspaceLayout.h)
records tab order and selection, per-tab active session, a postorder binary
tree with the exact first-child fraction, per-leaf hide reason and the drawer
state. Each leaf identifies its original GUID, content ID and the next
unbound generation. No XAML object, command, input, output, PID or window
handle survives in that plan. Validate distinct sessions and contents, finite
fractions strictly between zero and one, exactly one root per tab and a
visible focus target in each tab. Publish only after all original leaves
have been withdrawn.

**Prepare, publish, present.** On plain reentry, consume the plan once.
Check every original record, waiting only for outstanding resize work. Keep
the chooser while [staging](../../../src/cascadia/ut_app/HeadlessContent/ColdBindRecovery.h)
new inert trees in the original order. Assign fresh tab/leaf identities,
project hidden branches **before** measuring, and verify actual placement,
selection and space. Do not synthesize a sequence of `new-tab` or `split-pane`
commands. Existing single-leaf claims reserve all members. The runtime's
`CommitIndependentLayout` rechecks their tickets, unbound generations, live
access, window incarnation, revision, unique destinations and occupancy.
Sibling leaves may share a **new** tab, never an existing one. Publish the
bindings under one lock and advance the destination revision once. A failure
aborts only these exact claims. Single-leaf commit retains its original rules.

A committed group is not yet interactive. Require a matching post-panel
Atlas frame from *every visible leaf in the selected tab* before enabling
input. Unselected and hidden leaves retain a binding, not a fictitious
successful frame. Their first real projection uses the normal frame gate.
Do not arm close callbacks during staging: losing the target must not kill
an application. On failure disarm the provisional controls, withdraw their
bindings, and remove only the tabs created by the transaction. No earlier
keystroke is resent. A size refusal **before** publication keeps the exact
plan for explicit retry in that chooser; a manual choice supersedes it. A
changed generation, application exit, post-commit failure or cancelled
window cannot silently retry. Rollback is of presentation only: it does not
rewind application output or try to undo a resize already delivered.

### U8 native actions

**One local launch path.** In the instrumented workspace the tab-row plus,
profile picker, split shortcuts, selected tab's split command and drawer
split buttons go through `ShortcutActionDispatch` and the native new-tab or
split handlers. The [adapter](../../../src/cascadia/ut_app/HeadlessContent/ColdBindActions.h)
checks the sender, original tab or focused view, and the [placement and profile
rules](../../../src/cascadia/TerminalApp/WorkspaceActions.h). The dedicated
staged profile supplies presentation settings, not the executable. Its GUID
must still be the active default, and a menu index must still resolve to it.
A missing profile cannot qualify by falling back to the default. Explicit
command lines, directories, transfer identities and agent payloads are not
workspace launches. Command-line action replay is not a click. The only
startup exception remains U6's plain initial window. No changes to the
legacy protocol's pane set, normal profile admission or restart behavior.

**Capture geometry and intent separately.** Resolve automatic direction
using the native tab's `PreCalculateCanSplit` at the original selection.
Before launch check the exact anchor, tree and *current* space on both sides.
For a requested share `s` the new leaf is the first child for left/up and
the second for right/down. As `Pane::_Split` assigns `1 - splitSize` to the
first child, pass `1 - s` for left/up and `s` for right/down. Check order,
ratio and membership again after insertion. Do not turn the request into a
half split or choose a different edge on a later dispatcher turn.

**Windows do not share a pending click.** Each window has a bounded queue.
Only consecutive new-tab actions can queue together; no split, keystroke or
stop confirmation is implicitly repeated. Closing a window cancels its own
pending requests. An unpainted tab displaced by a second new tab is deferred,
not input-ready. The tab row and the compact rail have distinct XAML buttons
for the same window's list. Collapsing the list hides its entire panel, not
just its rows; it does not detach any session. While no window is present,
the presentation controller backs off until its next lifetime deadline or a
30-second check, whichever comes first. A new page wakes it immediately.
The owner's independent retention sweep and application I/O continue.

## Proposed operations

| Operation | Contract |
| --- | --- |
| Layout snapshot | Return a consistent snapshot of one authorized tab: owning window, stable tab context, layout revision, grid bounds, selected tab/leaf state, and each attached eligible leaf's `session_id`, rectangle and display title. Distinguish keyboard focus from selection. |
| Split | Support right, left, down or up relative to an exact leaf. Fraction describes the new leaf. Absolute row/column sizes require advertised support. Preserve minimum sizes and dividers. |
| Resize | Target a specific leaf. Specify one axis and one unit: cells or fraction of the available parent split. Return actual geometry after rounding, or reject an unsatisfiable request. No unrelated layout changes. |
| Rename | Set or clear a pane-local display override without renaming the tab, changing the process command or sending input. Treat labels as text. Clearing reveals the application's title. |
| Arrange | Optional preset for a caller-owned group, e.g. a leader at left and workers stacked at right. Never rearrange unrelated user panes. Fail if ownership, available space or requested layout cannot be established. |

Use zero-based cell coordinates, with the top-left at `(0,0)`. A rectangle
covers `[left, left + width)` and `[top, top + height)`. Report divider gaps
explicitly in the layout or leave them outside all leaf rectangles. Do not use
pixel coordinates as columns. Distinguish unavailable measurements from zero.
If zoom, mixed font scales or an unmeasured tab prevent a reliable common grid,
report geometry unavailable rather than inventing an 80-by-24 terminal.

The first profile requires exact tab or split placement, not the full layout
editor. Validate the anchor's binding and the layout revision again after any
wait. The [existing protocol split path](../../../src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L849)
can focus an anchor before splitting. A new background operation must instead
address the leaf without selecting it and verify the insertion result. Refuse
unmeasured or incompatible destinations rather than guessing a target. A new
tab may defer painting, but it must already be installed in the exact window.

## Example: three leaves, one tab

```text
201 columns x 41 rows, one-cell dividers
+-----------------------+---------------+
|                       | A (121,0)     |
| Lead (0,0)            | 80 x 20       |
| 120 x 41              +---------------+
|                       | B (121,21)    |
|                       | 80 x 20       |
+-----------------------+---------------+
```

The caller can split Lead to the right, then **A** downward. Both requests
can originate in Lead without selecting A. A repeated split of Lead is not an
implicit instruction to stack under A; that policy belongs to an explicit
layout preset or adapter.

## Review examples

- Submit two changes against the same layout revision. If the first changes
  the layout, the second must replan or return a conflict, not resize the
  pane now occupying an old index.
- While a delayed background split targets A, select B in another window.
  Finish typing in B. The text, active tab and focus remain in B. Returning to
  A's tab restores its prior selection, not the new worker.
- A hidden prewarmed helper, a stashed assistant or an unrelated user leaf does
  not become a managed worker. Do not split, replace or close the assistant.
  A layout that cannot be represented without moving it is rejected.
