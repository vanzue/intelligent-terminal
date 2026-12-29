# M0: state transitions and concurrent operations

[Ownership](08-system-architecture.md) · [Grid and view](10-headless-rendering.md) · [Authority](11-protocol-and-authorization.md) · [Checks](12-validation-and-proof.md)

These are observable facts and transition rules, not a proposed WinRT enum.
A single `Running` flag cannot answer whether a pane exists, whether input is
safe, or whether an assignment finished.

## Independent state

| Dimension | Values or evidence | Rule |
| --- | --- | --- |
| Content lifetime | Reserved → live → retiring → released | One release authority. A retained final screen is still live content. Retirement is irreversible. |
| Connection | Existing `ConnectionState`, plus root creation, root exit, stream end and drain evidence | `Failed` alone does not distinguish launch failure from a nonzero exit. Exit never implies successful work. |
| Grid | Absent → initialized → disposed | Create once per fresh connection. Only parsed output, input effects, settings and explicit resize change it, never view construction itself. |
| Presentation | Unbound → claimed → bound → unbound; abort returns claimed → unbound | A claim holds the only available slot, not input rights. A bound view can be awaiting first paint or have a display error. |
| View resources | Never created, prepared, active, suspended or lost | Cached graphic resources do not own the grid or prove a binding. |
| Application | Provider endpoint, epoch, current run and unresolved requests, or unavailable | Never inferred from the other rows. |

A running connection requires a grid. A retained final connection may have a
read-only view. Released content has no claim, view, I/O route or session index
entry. An outcome record may still answer a request query. `attached` reports
the **committed** view only. A claim can additionally report `busy`.

## Where changes take effect

Use one ordering point per content record. Coordinate changes to a destination
layout on its owning UI thread. In the first profile, require owner and layout
commits to share a dispatcher; reject an incompatible destination before
mutation. [ContentTransfer](../../../src/cascadia/TerminalApp/ContentTransfer.h)
already checks thread identity. A shared process alone is not proof of affinity.
Preparation may yield; a commit must not yield, call an external sink or admit
reentrant mutations. Queue or reject reentrant requests. Each row below names
the point after which a concurrent operation must see the new state.

| Operation | Check at the ordering point | Change and losing case |
| --- | --- | --- |
| Launch | [Caller-held operation reference](11-protocol-and-authorization.md#the-logical-caller-keeps-the-reference), approved immutable recipe, live source if required, capacity reserved | Claim the operation exactly once. Commit permission to create the process separately, immediately before handing it to the launcher. Cancellation before that handoff prevents creation; later cancellation is a stop request, not rollback. |
| Inspect or wait | Same grant and connection incarnation | Read current facts or register a waiter and recheck the outcome under the same ordering. Timeout removes only the waiter. |
| Claim attach | Unbound live connection or retained final grid, live grant, exact destination | Reserve a unique claim and pin the content. A contender sees `busy` or `already attached`; it never replaces the winner. Reject a starting or draining connection as `busy`. |
| Commit attach | Same claim, connection, grant, destination, anchor and layout revision; placement prepared successfully | Install the exact leaf and publish one binding, route and fresh view generation together. Invalidate the claim. On precommit failure discard only the prepared view. |
| Detach | Same bound view and eligible layout, no unresolved composition or transfer | Invalidate the view generation, remove its route and leaf, publish unbound. Keep grid, last valid cells and connection. A stale request cannot detach a later view. |
| Input or resize | Current source generation, connection and allowed operation at the last reversible point | Check the bound view or the [specific unbound interval](04-observation.md#input-across-a-view-change), not the connection alone. Discard invalidated work; already issued I/O cannot be recalled. |
| Natural disconnect | Event belongs to this connection | Stop input, record process and stream evidence separately, drain and publish final status. Commit racing with drain must fail busy or revalidate after finalization. Only a sealed grid can then bind, read-only. No screen means no attach. |
| Close or expiry | Close authorized, or retention expired and unpinned | Mark retiring, invalidate claims and writers and remove the interactive route first. Drain or report incomplete, release once. Close wins over an uncommitted attach; an already committed view is removed by close. |
| Replace (extension) | Explicit replacement authority and expected old incarnation | Fence and retire the old route before installing a fresh one. Old waits end as replaced. Failure after retirement cannot restore the old running program. |

### A view transaction is not a process transaction

1. **Prepare.** Work from the [approved destination](03-layout.md#destination-identity)
   and a read-only snapshot of content settings. Validate size, focus policy and
   budget. Construct only destination-local resources and a placement plan.
   Do not bind a control to the live core or register callbacks. Ordinary
   output, replies and independent user actions must continue during preparation.
2. **Commit or abort.** After the last asynchronous step, recheck eligibility,
   stage fallible insertion with undo and compare the **actual** staged leaf and
   destination to the original request. Until publication, observers see the old
   tree. Publish binding, route and view generation together. If staging would
   trigger unguarded layout, focus, prewarm or close callbacks, do not use that
   path. On failure remove only staged nodes and release the matching claim.
   Never restore an obsolete user selection. Expiry, close and destination
   destruction invalidate the claim; a late completion cannot release a newer one.
3. **Present.** Only after commit connect the control to content, attach the
   dispatcher and automation peer, reparent the HWND and enable view callbacks
   for that generation. Then apply size, visibility, focus and painting. A
   declined foreground activation is separate from a successful placement.
   For a background request, preserve tab selection, focus and IME composition
   throughout. If the target cannot do that, reject before commit. First paint
   is not required to acknowledge a background tab.
4. **Recover.** A postcommit failure is a display failure on an installed
   binding, not `rejected`. Report the committed location and current state.
   On unrecoverable presentation failure, detach that exact generation and
   report the resulting location. Never re-execute the application. A resize
   or focus report already sent to a TUI cannot be undone by restoring pixels.

**Why not reuse `Prepared` as the boundary?** The current [control factory](../../../src/cascadia/TerminalControl/TermControl.cpp#L602)
invokes [attach initialization](../../../src/cascadia/TerminalControl/TermControl.cpp#L672),
which binds a swap chain and registers layout work. [Page setup](../../../src/cascadia/TerminalApp/TerminalPage.cpp#L18716)
can set visibility and the owning HWND. A control that is merely *borrowed*
for cleanup is not inert. Reuse the ownership and undo pattern, not these
side effects. A placeholder that receives layout may measure itself only.
Count calls into the live core and ConPTY before publication, not just their
final values: restoring the original size cannot undo a delivered resize.

A move, when supported, reserves source and destination together and performs
one binding change. Before commit the source owns input; after commit the new
generation does. If the source is lost, leave independently retained content
unbound. The first round trip can instead use two explicit operations, detach
and attach, with a visible unbound interval and no promise to restore the old
location.

### What the owner slot proves

The [B1 experiment](12-validation-and-proof.md#b1-owner-only-binding) orders
claims, commit and detach on the existing owner dispatcher. Projected control
and final-screen calls are outside the registry mutex. The owner checks the
same record and ticket again before publication. An expired or superseded
ticket cannot withdraw the current reservation. The [pin model](13-interleavings.md#owner-only-bind-experiment-retention-and-stale-tickets)
checks the ordering even if a sweep is split across two dispatcher turns.

The [access probe](../../../src/cascadia/TerminalApp/ContentManager.cpp#L2143)
requires a connected transport and pending parser, or a sealed screen for the
same session. If a live claim becomes final, fail the old commit and require
a fresh read-only selection. If a bound session later seals, resolving the
same generation yields read-only content. A failure without a screen is not
viewable. This is a lookup result, **not** authority for a later input write.
The [B2 probe](10-headless-rendering.md#b2-a-same-size-first-presentation)
rechecks the test destination and binding at layout and swap-chain delivery.
It uses `Prepared` only as a borrowed cleanup policy **after** commit.
[B3](12-validation-and-proof.md#b3-cross-window-reattachment) uses two commits
separated by a detach, not an atomic move. A's generation cannot release B's
binding, even when A's control still holds the core. During a [bound resize](08-system-architecture.md#resize-lifetime),
B cannot activate a new view. B4/B5 block detach; U3 can withdraw a measured
view and revoke its ticket. In that case `Bound + Resizing` becomes
`Unbound + Resizing`, not `Available for attach`, until the worker releases
its lease. Close withdraws B immediately; only the worker's cleanup is
deferred. EOF during the unresolved handoff does not certify the
new grid as a complete final screen. A production adapter must
fence all UI callbacks at delivery, including the interval between transport
termination and owner notification.

[U1](12-validation-and-proof.md#u1-one-terminal-in-a-split-or-a-tab) adds a
layout transition **within** Bound. Hide keeps the slot, control and engine;
restoration must paint again but does not increase the binding generation.
Detach is valid from either visible or hidden. A delayed pane close must
match the currently bound generation before it can retire content.

## Thread and I/O rules

- Bind queued callbacks to the original connection object and generation.
  Bind UI work additionally to the view generation, including scheduled IME,
  focus, resize, clipboard and automation callbacks. Never resolve an old event
  against the current focused control. An invalidation also fences work already
  queued before event revocation. Do not recycle generation values.
- Keep registry critical sections short. Never hold a registry or grid lock
  while waiting for the UI, a process, pipe I/O, subscriber, renderer shutdown
  or a reply. Read a bounded snapshot under the grid lock, release it, then
  verify the same binding and authority before delivery. Retry a changed
  snapshot or report a conflict. Do not mix generations.
- Serialize parsing per connection. Collect effects under the terminal lock.
  After unlocking, submit replies to the [ordered writer](10-headless-rendering.md#start-and-drain-in-this-order)
  before optional notifications. A blocked observer must not stall the reader.
  Do not join an output thread from its own callback. On close, fence new work
  before draining callbacks and dropping references. A deadline can end the
  wait but cannot transfer ownership of storage still used by a callback.
- An **attachment** claim has a deadline (qualification target: 30 seconds).
  Claim expiry before commit releases only its own reservation. A shorter
  caller timeout after dispatch instead requires reconciliation. Shutdown does
  not wait indefinitely for a subscriber, a hung target window or a provider
  acknowledgment.

## Why the safety properties hold

Starting from an unbound slot, only a successful claim can consume it. Only
its current holder can publish a view; commit consumes the claim and abort
cannot affect a successor. Detach advances the generation before reuse. Close
removes eligibility before releasing resources. By induction over these
serialized transitions, at most one view **per terminal** can own input, and
no old callback can acquire a new binding. Different sessions can each be
bound in the same tab without sharing input, timers or resize operations.
This alone says nothing about **which** view won. Exact
placement follows from comparing the installed leaf to the original destination
in the same non-reentrant commit. Reusing a window number cannot satisfy the
incarnation check. No attach transition invokes application process creation.

This argument assumes **every** path, including user close, group operations,
settings changes and recovery, obeys the same ordering. It does not prove that
a dispatcher runs promptly, a pipe drains, or a device paints. Those are
separate [implementation obligations](12-validation-and-proof.md).
