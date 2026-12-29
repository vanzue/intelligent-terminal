# M0: system boundary, ownership and lifetime

[Overview](README.md) · [Decisions](06-review.md) · [Transitions](09-state-machines.md) · [Evidence](12-validation-and-proof.md)

**Design contract, not current behavior.** The first profile is one already
running Intelligent Terminal process, one native Windows program on a fresh
ConPTY connection, and zero or one interactive view. A build launcher can exit,
a human can show the build, and a later authorized caller can collect its
outcome. None of those steps needs an agent runtime.

## What is in the first round trip?

| Available in the proposed first profile | Not implied by it |
| --- | --- |
| Independent headless launch with explicit cells or trusted defaults | Booting an absent owner, a daemon, cross-process moves or crash recovery |
| Inspect, active grid, bounded wait and explicit close | Replaying raw output, resurrecting a PID or guaranteeing descendant termination |
| Show in a new tab or an exact split, detach and show again | Simultaneous interactive views, arbitrary layout editing or adopting an existing shell command |
| Separately authorized input while detached | Mixing automated input with a user's partially typed command or approving prompts |
| Native executable with a specified argument convention | Direct attached launch, shell parsing, scripts, WSL, replacement or connected transports |

An implementation advertises a row only after its [exit tests](12-validation-and-proof.md)
pass. The wider contracts in 00–05 describe extensions, not fallback behavior.
For example, callers can explicitly request launch and then attach. A server
that cannot launch directly into a split must reject that combined request,
not silently perform the two operations and leave a program running.

## Who owns what?

```text
Application <--> ConPTY <--> terminal core (screen, modes, history, replies)
                               |                        |
                   content record and lifetime     optional presentation
                               |                        |
                  authorized owner operations      one tab / pane / control

Parent <--> provider endpoint and scheduler <--> worker application
```

| Owner | Responsibility | Must not depend on |
| --- | --- | --- |
| Terminal process / `WindowEmperor` | Order admission against shutdown, hold the process alive and provide user access with zero windows | A launcher process staying alive |
| `ContentManager` | Retain content, account for reservations, resolve the exact connection, serialize claims, publish binding and final disposition | A search through `TerminalPage` or the focused tab |
| `ControlCore` and Terminal Core | One parser and grid per connection, application of decoded output, generation of replies and coherent reads | A `TermControl`, a measured panel or a paint callback |
| `ConptyConnection` | Start and stream-end evidence, decoder, single ordered writer, I/O completion and shutdown | Whether the user can see the application |
| WT Protocol at the owner (M3) | Caller binding, scoped decisions and operation records; recheck at handoff and delivery | A disposable CLI as the only record of an operation |
| Destination page and control | Verify placement, present the grid, own human input and measured size while bound | Owning the only reference to a managed terminal |
| Provider runtime or its adapter | Conversation identity and model scheduling | A pane or terminal process as the identity of a conversation |
| Delegating framework | [Return route](05-connected-io.md#who-keeps-the-result), wait, result retention and authorized continuation | A view, original helper or output stream as a reliable result store |

Here **managed** means explicitly created under this profile. Reuse the
[content table](../../../src/cascadia/TerminalApp/ContentManager.h) and its
[creation and close paths](../../../src/cascadia/TerminalApp/ContentManager.cpp).
Do not put an independent execution manager beside it. The content record is
the owner of the live core even while a view borrows it. The view may request
close; releasing a view is not by itself a close request.

Index an authorized live `session_id` to the exact content and connection
incarnation. Make insertion, retirement and lookup consistent with the
[owner transitions](09-state-machines.md). Assign fresh GUIDs to managed
connections; do not accept a caller or restore setting's GUID as the identity
of a fresh launch. A collision with live or retained content is a conflict,
not a new route. Keep final evidence by original connection, not by a mutable
pointer to the current pane. Neither the internal `ContentId` nor a PID is a
second public execution address.

### Internal ownership experiment

The M1.2b [owner entry](../../../src/cascadia/TerminalApp/ContentManager.cpp#L380)
is C++ only. It runs on the `ContentManager` dispatcher, not through the shell,
a protocol verb or the kept-tab UI. Reserve record and grid capacity before
allocation. Activate `ControlInteractivity` and query the [private grid interface](../../../src/cascadia/TerminalControl/HeadlessControl.h)
on its projected core. The control checks the reserved history under its write
lock before resizing the connection. Unsupported controls cannot start.

`_content` owns the control. A session index maps the connection GUID to its
content ID and phase. Ordinary lookup excludes independent records. Only the
`Available` phase is discoverable by independent lookup. A provisional entry
becomes available only after the [launch evidence](01-launch.md#internal-creation-evidence)
shows `Ready`, `S_OK`, a nonzero root PID and the reserved identity and size.
Fast exit does not undo a successful creation. Retirement removes lookup before
worker cleanup and reserves the GUID until the last [lifetime pin](../../../src/cascadia/inc/HeadlessLifetime.h)
is released. This accounts for the grid, an executing observer, an outstanding
final-screen reference and deferred connection destruction. It is not a process
keep-alive or a byte quota.

The [owner sweep](../../../src/cascadia/TerminalApp/ContentManager.cpp#L548)
orders finalized, detached records by monotonic seal time, then content ID.
Lookup enforces the original deadline even if the dispatcher tick is late.
A timer reclaims expired records; an explicit pressure target can retire older
eligible records sooner. This target is an internal input, not an OS memory
pressure detector. Admission never sweeps to make room. The [owner-only bind
experiment](12-validation-and-proof.md#b1-owner-only-binding) adds a separate
presentation slot to the record, not a second content owner. The ordinary
preview does not use this slot.

### Owner-only binding experiment

A [claim](../../../src/cascadia/TerminalApp/ContentManager.cpp#L2182) carries
only the session, content ID and an owner-issued ticket. Its target is stored
by the owner. The ticket is not a reference to the control, a grant or a view
generation. Aborting preparation discards that ticket without changing the
unbound interval. A competing claim cannot steal it. Only a matching
[commit](../../../src/cascadia/TerminalApp/ContentManager.cpp#L2243) publishes
a binding and increments the generation. [Detach](../../../src/cascadia/TerminalApp/ContentManager.cpp#L2323)
increments it again. A stale completion, abort, detach or lookup cannot change
or resolve a successor.

Each [window witness](../../../src/cascadia/TerminalApp/ContentManager.cpp#L2064)
belongs to one manager. The slot keeps only a weak reference. Before commit
compare the exact object, layout revision and planned tab and leaf identities
with the staged destination. A layout change invalidates pending plans, not
existing bindings. Explicit window close retires committed leaves and cancels
preparation without closing the unbound client. Loss of a witness alone is
not consent to terminate work. A future adapter must own the witness in the
real window, advance it on every relevant change, report close before releasing
it and derive staged facts from the actual tree. A test witness cannot prove
the existence, eligibility or layout of a real window.

Both [live claims and bindings](../../../src/cascadia/TerminalApp/ContentManager.cpp#L2115)
protect final content against expiry and pressure. The 30-second claim deadline
is independent of the retention deadline. Lookups use the pin even if the
retention timer is late. Check it at candidate selection and again at
[retirement](../../../src/cascadia/TerminalApp/ContentManager.cpp#L651).
Unpinning never restarts retention. Explicit Close wins over either pin.
Starting Quit cancels pending placements; cancelling Quit permits fresh claims
without reviving an old ticket.

### Resize lifetime

The internal [bound resize](../../../src/cascadia/TerminalApp/ContentManager.cpp)
reserves the exact binding on the owner dispatcher. The record keeps a weak
reference to one operation. While it is live, a second resize returns busy
and view resolution returns no control. No UI object travels to the worker.
It holds the grid interface and a weak window witness, not the manager or a
tab. The caller must revalidate both binding and actual layout on completion.

The fixed B4/B5 resize has no revocable measurement, so Detach returns busy.
For a [measured view](10-headless-rendering.md#u3-live-viewport-sizing),
Detach can immediately withdraw the binding. The control invalidates its
measurement, and the slot still fences the next claim until the worker exits.
An in-flight signal can finish but cannot publish a new view. The session
snapshot reports this interval as unbound and still resizing.

Explicit Close still removes the route immediately. It marks pending work
withdrawn and transfers the preallocated cleanup work to the operation. The
last reference submits cleanup, so cancellation cannot compete for the signal
pipe and the dispatcher does not wait for the resize. An issued resize cannot
be undone. Dropping a completed async result is not required to unpin the
record. The [B5 test](12-validation-and-proof.md#b5-resize-lifecycle) separates
window close, natural EOF and a recoverable presentation error.

### The first shared split adapter

The [U1 adapter](../../../src/cascadia/TerminalApp/IndependentSplit.h) is
compiled into the instrumented host only. For a fixed pad it accepts one
ordinary visible terminal as the sole anchor of a non-kept tab. U4 allows
the [selected leaf of an ordinary tree](03-layout.md#selected-leaf-in-the-powershell-lab)
for the PowerShell workload. Selection captures the tab,
layout content key, runtime content ID, session GUID and a weak reference to
the original connection. The owner also checks its registration sequence at
claim and commit: even reusing the same GUID on restart does not match.

The normal split operation places an [inert pane host](../../../src/cascadia/TerminalApp/IndependentPaneContent.h)
to the right. Verify actual available space, the installed leaf and the
original sibling before borrowing a control. Rollback removes only that leaf.
The foreground guide can reflow during staging; this is not an invisible
background placement API. The pad remains at 88 × 24. The U3 shell requests
half the width subject to a 32 × 6 admission minimum, then measures the
actual panel. No launch recipe, broadcast writer or legacy protocol target
is created for either borrowed view.

Hide and restore use the existing Tab visibility plan, not owner detach. The
same control, Atlas engine and binding survive. After sibling removal, look up
the promoted content rather than caching its old Pane pointer. Explicit pane
close consumes the exact binding generation. Detach disarms close first and
keeps the terminal. Group retention, duplicate, drag transfer and further
ordinary splits of the mixed tab are not supported in this profile.

### Foreground entry without a second launch path

The [native + handlers](../../../src/cascadia/TerminalApp/TerminalPage.cpp)
can opt into the fixed workload only in the PowerShell lab. This is an
explicit UI request, not an interpretation of profile data or a command
line. Recheck reachability, quota, the window and any split selection before
starting. Publish one managed record first, then request the ordinary layout
and binding transaction for that record. Failure to present a launched
shell leaves it in the list; retries are attaches, not new executions.

The shell's native pane header and single-leaf tab menu submit the same
request as the row. They capture the exact display and binding generation,
not the selection at delivery. Disarm the callback before teardown. Hide,
Detach and Close remain three distinct actions. These commands do not adopt
an arbitrary existing terminal or change a normal profile's close policy.

### Concurrent presentations

A session owns at most one presentation. A window or tab can contain several
such sessions. The [owner](../../../src/cascadia/TerminalApp/ContentManager.cpp)
requires a split target in the same window before reusing a tab ID. Checking
a managed anchor uses its own session slot and binding generation, not the
ordinary pane registration sequence. A managed anchor is a placement
precondition, never a lifetime parent or an additional legacy writer.

The [shell controller](../../../src/cascadia/ut_app/HeadlessContent/ColdBindBackground.h)
keeps one optional display per receipt. A failed view, expired record or
natural exit is reconciled locally. A window close first checks all of that
window's text providers before detaching its visible, inactive and hidden
leaves. A stop confirmation belongs to a window, session and binding interval.
The **定位** action resolves the exact current tab and leaf, and cannot promote
an unrelated leaf to input owner. Another window may list the binding but
cannot attach, detach or stop it via its own row.

Only in the instrumented DLLs, the launch reservation also pins a separate
[observation block](../../../src/cascadia/ut_app/HeadlessContent/ColdBindTrace.h)
for each shell. The connection, core, control and Atlas use that block, not
the last session created or focused. A per-presentation cookie distinguishes
callbacks even when two sessions are both at binding generation 2. The fixed
single-client probes retain their existing instrumentation and assertions.

### Three different retention rules

1. Ordinary terminals retain existing close, restore and assistant behavior.
2. A kept tab owns a tree. Its members can only move through the existing group
   restore transaction. A kept or keep-running destination is ineligible for an
   independent attachment in this profile. Conversely, reject enabling group
   retention for a tab containing independent content until a transfer of
   ownership is specified. Never claim a helper, stashed assistant or group leaf.
3. Independent content owns a single terminal, not its page, tab, source HWND,
   helper or parent. It remains independently owned while shown. Explicit pane
   close requests terminal close, not detach. Closing the containing tab or
   window follows its normal close confirmation and closes its attached leaves.
   **Detach first** to keep an independent leaf alive. Detaching the last leaf
   may remove its empty tab and window; that cleanup must not issue a second close.

The [B9 lab](12-validation-and-proof.md#b9-background-list) and the separate
[U2 shell lab](12-validation-and-proof.md#u2-real-powershell-session) request
detach **before** window close for their own bound workload. If composition
is still active the window remains open. On success, regular window teardown
sees an inert test leaf, not a bound terminal. This does not change tab close,
confirmed Quit or any non-lab window. Reopening lists the live records, never
a persisted command. The UI discards closed pages and keeps no view while
windowless.

U2 does not treat a signaled shell root as the end of the terminal. The
[shared list](../../../src/cascadia/ut_app/HeadlessContent/ColdBindBackground.h)
uses the runtime snapshot's parser finalization timestamp to retire the view
on natural exit. The root exit code can be unavailable. Only a complete
[sealed grid](../../../src/cascadia/ut_app/HeadlessContent/ColdBindShellView.h)
can be opened as text on request. This never creates a binding. The logical
record remains subject to owner retention and the original lab deadline;
opening it resets neither. An explicit close is not a request to retain it.

Normal split, drag, restart, close, persistence and restore paths must respect
this distinction too. If an operation cannot preserve it, refuse that operation
for managed content. Never save a launch recipe as a layout placeholder that
would silently execute again on restore.

## Last window and explicit quit

[WindowEmperor](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp) already
checks kept groups and `AllowHeadless` before quitting. `HasKeptSessions()`
counts groups, not arbitrary entries in the content table. Extend the **quit
condition**, not the definition of a kept tab. Do not enable `AllowHeadless`
globally or create an invisible XAML window per terminal.

- Serialize taking an owner lifetime reference with the last-window quit
  decision. Acquire it before admitting a launch and keep it through setup,
  running, attachment, cleanup and bounded final-content retention. If shutdown
  won, reject admission. There must be no interval between owners on detach.
  An unused issue or finished receipt is not a lifetime reference. Admission
  of a launch can keep the process alive but cannot keep a required source
  or approval valid. On pre-handoff rejection release that reservation too.
- With zero windows, keep the owner dispatcher and authorized lookup alive.
  Require a [local recovery route](#recoverability-without-a-tray-icon) before
  admitting independent work. A new instance must not adopt the record.
- Explicit Quit stops admission, reports outstanding work for confirmation,
  invalidates claims and writers, and closes owned connections. A cancelled quit
  before confirmation leaves them intact. Do not report process-tree termination
  without evidence. On owner loss, end grants and waits; no automatic replay.
- On the last release, re-evaluate normal quit conditions. Operation summaries
  alone do not keep the host alive. The retention interval is an upper bound
  within a living owner, not a promise that a later invocation can revive it.

### Three shutdown paths to qualify in M1.2c

The [portable Debug preview](12-validation-and-proof.md#m12c-portable-preview)
connects the projected manager to `WindowEmperor` through a [private lifetime
interface](../../../src/cascadia/inc/IndependentHost.h). No terminal contents,
commands or general-purpose launch operations cross that boundary. The preview
is enabled only for the separately staged unpackaged, portable host with the
`.headless-preview` marker. These requirements still apply to a future product
entry point.

- **Ordinary last close.** Use the same independent-lifetime predicate in the
  [persistence decision](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1382)
  and [automatic quit](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1195).
  When work survives, preserve the ordinary startup snapshot, not the closed
  host in the routing array. A worker releasing the last charge never posts
  `WM_QUIT`. While waiting for shutdown, the preview arms a one-shot 250 ms
  recheck on the owner dispatcher. Every tick checks the current windows and
  reservations, not a cached count. The [quit commit](../../../src/cascadia/TerminalApp/ContentManager.cpp#L257)
  fences admission before the host leaves its message loop.
- **Explicit Quit.** [Page confirmation](../../../src/cascadia/TerminalApp/TerminalPage.cpp#L16106)
  used to lead to a direct quit message. [AppHost](../../../src/cascadia/WindowsTerminal/AppHost.cpp#L1124)
  now routes this to the emperor, preserving immediate quit outside the
  preview. Freeze new independent admissions while
  confirming the outstanding work. A second request during confirmation is
  not consent. Cancellation or loss of the dialog restores admission unless
  shutdown already won. On confirmation retire the records and resolve cleanup
  **before** leaving the message loop: the [exit path](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L860)
  terminates the process and cannot rely on ordinary destructors.
- **OS end session.** Keep [system shutdown](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1594)
  distinct. Do not wait for interactive confirmation or promise recovery across
  process death. Persist ordinary layouts only, never an independent launch
  recipe or a claim of successful worker completion.

### Recoverability without a tray icon

An owner can be alive but unreachable. The [tray path](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L2154)
now separates [requested and registered](../../../src/cascadia/inc/NotificationIconRegistration.h)
state. Only a successful add and version negotiation count as registered.
`TaskbarCreated` invalidates the registration, not the user preference. The
[protocol page list](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1313)
can be empty even with live independent content.

Make the local management list accessible from a normal window opened through
[existing single-instance activation](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L610)
in the same instance scope. Resolve it from the receiving owner's registry,
not the focused pane or launcher. This path needs neither an existing page nor
a working agent. If activation reaches another owner, report that the original
owner is unavailable; do not transfer records. Show independent records with
state and Close; M2 adds Show. Opening the list never auto-attaches or restarts
a worker. A tray action is a shortcut to this list. Check registration results
and retry after Explorer restarts. An authorized external query is optional,
not the only escape hatch.

Qualify a no-icon round trip before allowing zero-window operation. If the
fallback cannot be established, reject independent admission. If it is lost
while running, stop new admissions, preserve the records and keep a local
management window available or restore it without stealing focus. Do not
silently abandon work or reinterpret window close as consent to terminate it.
OS shutdown and owner crash remain outside the availability guarantee.

### Portable preview: loss and repair

The [preview probe](../../../src/cascadia/WindowsTerminal/PreviewRoute.h) records
its launch image's volume and file ID, absolute path and handoff window on the
owner dispatcher. The original path must still open for read and execute on a
fixed drive, identify that file, retain both preview markers and resolve the
same single-instance HWND in this process and thread. This is a health check,
not caller authentication or a guarantee of future activation. No probe
starts a process. A missing initial identity cannot be repaired by accepting a
different binary at the same path.

- Check before reserving capacity and again after provisional registration,
  immediately before `Start`. Neither check holds the registry or grid lock.
  Failure at the second check withdraws the provisional record and cleans up
  without process creation. Loss after handoff cannot undo the launch.
- With a visible preview, disable new starts but preserve the list, Close and
  Quit. At zero normal windows the existing dispatcher recheck also checks the
  route, even if another keep-alive would prevent automatic quit.
- On loss with actionable work, [WindowEmperor](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1223)
  creates one visible, non-activating `IslandWindow` containing the [same list](../../../src/cascadia/TerminalApp/IndependentPreview.h#L194).
  It has no `AppHost`, `TerminalPage`, tab, shell, `TermControl` or launch
  button. It is not a persisted window or a new lifetime reason. Recheck after
  XAML setup, which can pump messages. Closing this surface minimizes it;
  selecting Close on a row retires that exact connection.
- Repair, a returning normal host, confirmed Quit or removal of the last
  actionable row dismisses the fallback. Cleanup still holds its charges.
  An expired record or a borrowed reference alone must not open a window.

## Resource policy for qualification

These are **proposed test limits**, not measured safe defaults or new settings.
Use a monotonic clock. Advertise effective limits before accepting work. Choose
smaller limits on constrained hosts; qualify them before release.

| Resource | Proposed bound and action at the boundary |
| --- | --- |
| Managed content | 16 records per owner, counting starting, claimed, closing and retained content as well as running terminals. Reserve before launch; if capacity is unavailable, reject. A rejected request cannot evict another terminal. |
| Grid and history | Positive dimensions representable by both backends. Check `rows + history <= 32767` and use the [reservation ledger](#buffer-reservations) with checked arithmetic. Initial target: 16,777,216 charged cells across the owner. |
| Row heap storage | [Character arrays and attribute runs](#variable-row-storage) share 64 MiB per terminal and 128 MiB per owner, including growth overlap. No up-front reservation. |
| Decoded images | [Pixel arrays](#image-storage) share 16 MiB per terminal and 64 MiB per owner, including temporary overlap. No up-front reservation. |
| Final content | Detached final content expires 10 minutes after finalization or earlier under independent owner memory pressure, oldest eligible first. Pin while attached or claimed. On unpin use the original deadline. Only the owner's retention sweep can reclaim content for pressure; never evict running content. |
| Operations | At most 1,024 outstanding or retained records per owner. Unused issues expire after 2 minutes; retain finished receipts for 10 minutes unless the owner exits. Reject new operations on exhaustion; reserve a separate path for close, quit and revocation. Never forget an in-flight claim to free a slot. |
| Waiting callers | Use a finite deadline per call (target: default 5 seconds, maximum 30 seconds, zero to poll). Return `pending` for an unfinished operation or timeout for a connection wait. Neither cancels the work. |
| Observers | Per subscriber: 256 queued notifications or 1 MiB, whichever comes first. Mark a gap and require resync or disconnect a slow subscriber; never drop terminal parser input to maintain a preview. |

A cell count is **not** a bound on committed memory. Measure long grapheme
clusters, links, images, reflow workspace, parser buffers, per-core threads and
render resources separately. Reserve temporary space for growth; retain the old
size or report explicit degradation if a resize cannot be admitted. Require
byte limits for variable data and a measured host budget before enabling broad
admission. Reclaiming content removes the screen, not the separate, bounded
operation outcome. Explicit close removes access to the screen without waiting
for expiry. Removal from lookup is not proof of disposal:
[`ControlInteractivity::Close`](../../../src/cascadia/TerminalControl/ControlInteractivity.cpp#L143)
raises `Closed` before closing the core, and the [ordinary close handler](../../../src/cascadia/TerminalApp/ContentManager.cpp#L1606)
can remove the table entry then. For managed content keep the lifetime reference
and charges until callbacks, I/O and presentation resources are released.

### Managed output limits

The [M1.2f checks](12-validation-and-proof.md#m12f-managed-output-limits)
cover two kinds of growth that the cell ledger cannot track. The managed
control opts into these limits before native startup. They are not profile
settings or restrictions on ordinary terminals.

| Resource | Bound in this experiment | Release or refusal |
| --- | --- | --- |
| One continuous VT sequence | 65,536 input UTF-16 units, including introducer and terminator, across reads | Returning to ground starts a new interval. Refuse the next unit beyond the limit and discard the partial OSC body and passthrough cache. Plain output and multiple independent sequences do not share this allowance. |
| Hyperlink table | 4,096 live entries and 1 MiB of UTF-16 URI and stored custom-key text per text buffer | Reusing an identical custom link is free. Removing a mapping refunds its text once. Reflow carries the charge into the replacement. Active alternate and background DEC page buffers have their own limits. |

Exhaustion stops interpretation for this incarnation. It cannot turn the
suffix into commands or a new screen. A live process can remain: the pipe
continues draining and explicit Close stays available. A clean transport EOF
cannot overrule the parser result. These are logical limits, not resident-byte
ceilings. The fragmented sequence and decoded OSC may coexist; old and new
maps can overlap during reflow. String capacity and map overhead are not
included in the link text limit.

### Variable row storage

The inline UTF-16 array and two inline attribute runs are part of the row
arena. Do not charge them twice. The [dynamic account](../../../src/cascadia/TerminalApp/ContentManager.cpp#L96)
counts the **entire** capacity of heap arrays held by rows, including the
scratch row, history, alternate buffer and DEC pages. A narrower view, a
shorter glyph or coalescing two runs is not evidence of deallocation. Admit
old and new arrays together; return the old charge only after freeing them.
The buffer owns the account for the lifetime of its rows. The grid and image
budgets remain independent of this account.

- [Text](../../../src/buffer/out/Row.cpp#L1002): a column can contain multiple
  UTF-16 units. One bit of each offset denotes a wide-glyph continuation. The
  managed row must fit 32,767 units **including blank cells**, even if there
  is unused byte capacity. This is a representation limit, not a limit on
  the total stream or a count of displayed characters.
- [Attributes](../../../src/inc/til/rle.h#L487): determine the required run count
  after accounting for merges and splits, before adjusting any run lengths.
  Reserve the [actual growth capacity](../../../src/inc/til/small_vector.h#L572).
  Extending a glyph without adding a cell does not create an empty run.
- A failed write can reset the affected text row because its offsets were
  being edited. Do not report a clean screen or retry the suffix. A failed
  **candidate** reflow before publication can discard its own allocations
  without changing the live grid.

The account excludes temporary slices used by reflow and extraction, the
arena itself, allocator overhead and other process memory. Measure those
costs separately. [M1.2i](12-validation-and-proof.md#m12i-variable-row-storage)
uses both small, exact budgets and the default limits during native reflow.

### Image storage

A short Sixel can request a full background without transmitting a pixel for
much of it. At the default virtual cell size (10 × 20 pixels), the decoder uses
400 bytes of indexed pixels per full cell and the row uses another 800 bytes
of RGB data. A 256 × 128 screen can therefore need 37.5 MiB before allowing
for temporary growth. The encoded sequence length is not a storage bound.

The [pixel allocator](../../../src/buffer/out/ImageAllocator.hpp) charges the
requested array capacity, not the number of colored pixels. The [owner](../../../src/cascadia/TerminalApp/ContentManager.cpp#L67)
checks both limits under the existing ledger lock before allocation. An
allocation failure rolls back that reservation. Free storage before refunding
it. Row copies, partial-cell copies and growing slices keep the account of the
original terminal. Moving between DEC pages or buffers cannot reset the budget.
The old and new arrays count together, even for an explicit grid resize.

Managed output releases decoder storage on completion or a failed Sixel
command. An interrupted or unfinished stream may retain a charged decoder
until disposal. Ordinary terminals retain their reuse policy and do not enter
the owner ledger. Erasing a few pixels is not a refund. Releasing the last
slice frees its storage, independently of the separate record and cell pin.
These bounds exclude allocator metadata, parser tables, snapshots, graphics
resources, OpenConsole and the application. They are not process memory caps.

### Buffer reservations

`columns × (history + 2 × rows)` is the **initial** cost only: main capacity
plus space for one alternate screen. Never recompute the owner's outstanding
charge from the visible dimensions. [UserResize](../../../src/cascadia/TerminalCore/Terminal.cpp#L326)
can leave the old main buffer alive until [return to the main screen](../../../src/cascadia/TerminalCore/TerminalApi.cpp#L467).
[TextBuffer](../../../src/buffer/out/textBuffer.cpp#L94) reserves capacity and
commits memory separately.

1. Give each allocation or promised future allocation one reservation. Transfer
   it when that allocation materializes; never double charge it. Serialize
   admissions and refunds across all managed terminals in the owner.
2. Before changing either side, reserve the peak overlap of old and new buffers,
   including a deferred main reflow. Reject if the peak cannot fit. When a new
   resize supersedes a pending one, exchange unused reservations atomically;
   a failed exchange leaves the previous plan intact.
3. Refund only discarded plans or genuinely released allocations, including
   temporary buffers. A smaller viewport, `Closed` event or failed resize is
   not a release. Retiring records remain charged until cleanup completes.

The [M1.2d budget callback](../../../src/cascadia/TerminalCore/Terminal.cpp#L545)
uses the original primary viewport and history, not the scroll position or
reloaded profile. For each record let `M` be resident primary capacity, `A`
the current alternate (zero when inactive), `P` the proposed primary if it
would replace `M` (otherwise zero), and `T` the proposed alternate capacity.
Let `B` be the sum of the actual areas of all allocated DEC backing buffers.
Before resize, atomically reserve `max(previous charge, B + M + A + P + T)`.
This replaces an unused promise rather than adding it twice, but retains
enough to restore the previous plan if allocation fails. Once the old alternate
has gone, charge `B + M + P + T`. A return to main spends `P` without a second
admission. Only after the old primary is destroyed does its charge disappear.
A repeated alternate-screen selection temporarily charges both alternates.

[DEC pages](../../../src/terminal/adapter/PageManager.cpp#L242) are lazy. `B`
starts at zero, not six times the viewport. It includes any backing store for
**the visible page**: moving between visible pages copies rows rather than
releasing the destination's backing store. The six slots may have different
dimensions after a resize; none includes history. To replace a slot of area
`old` (zero if empty) with area `next`, [reserve](../../../src/cascadia/TerminalCore/Terminal.cpp#L558)
`B + next` in addition to the non-page charge, then settle to `B + next − old`
only after the old arena is gone. A failed allocation returns its temporary
credit. A multi-slot operation that fails on its second slot still owns and
pays for the first. [RIS](../../../src/terminal/adapter/PageManager.cpp#L106)
destroys the slots before refunding them. Neither switching to the alternate
screen nor reaching EOF releases the page charge.

The [lifetime pin](../../../src/cascadia/inc/HeadlessLifetime.h) implements the
capacity exchange. It enters only a dedicated ledger lock, never the owner
registry, from inside the parser lock. Retirement and a borrowed final screen
still follow the last-reference rule. This is a cell ledger, not a byte quota.

**DC-03 example.** At 40 rows and 10,000 history lines, shrink from 1,000 to
100 columns in the alternate screen. The peak is 10,080,000 old cells plus
1,008,000 new. After freeing the old alternate, 10,040,000 old main cells plus
1,008,000 new cells are still charged. Refuse a second 1,000-column terminal.
After main reflow releases the old main, the same request fits. This is a
capacity test, not a prediction of working set.
