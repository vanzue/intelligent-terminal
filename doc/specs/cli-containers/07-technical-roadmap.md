# Technical roadmap: from a live grid to agent integrations

[Overview](README.md) · [Architecture diagram](architecture.svg) · [Open decisions](06-review.md)

**Proposed sequence, not implementation status.** The first deliverable is a
terminal that starts without a view and can acquire one later. Prove this with
a local TUI before involving an agent, a new service or a tmux adapter.

## Dependencies and scope

| Milestone | Deliverable | Depends on |
| --- | --- | --- |
| M1 — Headless terminal | A live, queryable grid before the first UI layout | Cell sizing and content ownership decisions |
| M2 — Attachable terminal | The same running program can move between zero and one views | M1 and exclusive attachment with rollback |
| M3 — Programmable terminal | An authorized external caller can perform the round trip via `wtcli` | M1 lookup and M2 binding semantics |
| M4 — Application integration | A cooperating application advertises state and supported actions | M3 and a provider with a verifiable session endpoint |
| M5 — Ecosystem integration | One tested native backend or versioned compatibility profile at a time | M3; M4 only for structured application actions |

**M1–M3 stand alone.** The P0–P2 labels in the individual specs describe
review priorities, not milestone numbers. Review [agent communication and
scheduling](00-agent-interaction.md) now so that presentation changes cannot
break a parent/worker exchange. Do not make the core depend on a model, an
agent plugin or a new transport. Resolve the applicable [decision gates](06-review.md)
before implementing each part. The milestones below describe the evidence
needed to advance, not a percentage complete or a schedule.

## M1 — Break the UI startup dependency

Today, [TermControl](../../../src/cascadia/TerminalControl/TermControl.cpp)
waits for nonzero panel dimensions. [ControlCore](../../../src/cascadia/TerminalControl/ControlCore.cpp)
uses the renderer and font to derive a grid. Only then does the normal creation
path start the connection. Hiding a tab after this sequence does not solve cold start.

1. Separate **grid initialization in cells** from **view binding and painting**.
   The existing visible path can derive rows and columns from layout; the
   headless path takes validated dimensions or an agreed default. Both must
   initialize the same screen, history, modes and VT parser exactly once.
2. Retain the content in [ContentManager](../../../src/cascadia/TerminalApp/ContentManager.cpp).
   Reuse `ContentId` internally and the current `session_id` externally. Install
   the output consumer and terminal reply path before starting
   [ConptyConnection](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp).
   Do not introduce another public execution ID or a second terminal emulator.
3. Keep draining output and answering terminal queries without a paint cycle.
   Define how the owner stays alive, how retained content is enumerated and
   released, and what happens after the last window closes. First prove the
   core through an internal test path; do not require a public CLI yet.

**Exit test:** start a deterministic fixture at 120 columns × 40 rows with
no view. Have it move the cursor, overwrite cells, query cursor position and
wait. Assert the reply and final grid **before first paint**. Also exercise
Unicode, alternate screen and output larger than a pipe buffer. Fail if a
hidden control or window measurement is required. Recheck visible startup.

## M2 — Attach the content, not a new process

Extend the existing [content transfer path](../../../src/cascadia/TerminalApp/TerminalPage.cpp)
(`_AttachControlToContent`) and `ControlCore` detach/reattach hooks. Reserve one
terminal and verify the exact destination. On the destination UI thread bind
its control, apply measured dimensions and paint current state. Commit the
new route only after successful placement. Roll back a failed claim; never
fall back to launching another command.

Detach invalidates the old view's input and resize callbacks, not the
connection. Retain the last valid cell size, buffer and ordering of I/O.
Reuse whole-tab retention safeguards where available; a retained group is not
a pool of independently claimable leaves. See the [baseline differences](attachable-terminals.md)
and [identity rules](02-identity-and-lifecycle.md).

**Exit test:** attach at the original size while the fixture is silent. The
first frame must show the already computed cells. Detach, let it produce new
output, then reattach in another window at a different size. Verify one launch,
the same connection and one input owner. Race two attaches and reject a split
with insufficient space: the losing request must neither steal focus nor lose
content. Also check that closing a terminal remains distinct from detaching it.

## M3 — Expose the round trip through WT Protocol

- Add capability-negotiated operations across the [protocol types](../../../src/cascadia/TerminalProtocol/TerminalProtocol.idl),
  [COM contract](../../../src/host/proxy/ITerminalProtocol.idl), [server](../../../src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp)
  and [wtcli](../../../src/tools/wtcli/main.cpp). Preserve existing verbs and
  GUID meanings. Reject unsupported actions before changing state.
- Resolve authorized content even when [page-level queries](../../../src/cascadia/TerminalApp/TerminalPage.Protocol.cpp)
  cannot find a visible pane. Keep terminal identity separate from the
  destination window or split anchor. Apply [launch receipts](01-launch.md),
  [focus guarantees](03-layout.md) and [observation rules](04-observation.md).
- Start with launch, discover/inspect, grid capture, authorized input, attach,
  detach, wait and close. Qualify replacement separately: respawn changes the
  connection, while changing views does not. Never let an old writer follow
  the replacement. Keep WTA mutations on the confirmation-gated action path.

**Exit test:** repeat M1–M2 from separate, short-lived CLI invocations. The
launcher exits; another authorized caller finds the original terminal. Verify
a lost launch receipt cannot duplicate work, stale targets cannot hit a focused
sibling, and a denied caller cannot read or modify the session. Cover fast
exit, bounded retention, final output and the agreed last-window policy.

### First end-to-end demonstration

Use Vim in a disposable, unsaved buffer as a human-readable check alongside
the deterministic fixture. These are actions, not proposed command spellings.

| Step | Evidence |
| --- | --- |
| Start Vim headless at 120 × 40 | Record the launch count, root process and `session_id`. No new tab or pane appears. |
| Read the grid and enter a unique marker through authorized input | The marker and cursor are visible in the grid before any GUI attach. |
| Show in a right split and edit by hand | The marker is already present. Add a second one. |
| Detach and show in a new tab in another window | Both markers remain. Resizing may redraw, but the original Vim instance and connection remain. |
| Exit Vim and release retained content | The waiter observes the original exit. No hidden process or orphaned entry remains. |

One successful screenshot is insufficient. A second launch, a replayed log,
a server-side conversation resume or a hidden pre-created tab fails this demo.

## M4 — Bind an application endpoint

Keep agent-specific behavior in a cooperating adapter. Discover the session,
its authority, activity and supported actions independently of the terminal
address. Use an existing [mailbox, extension or RPC interface](05-connected-io.md)
where possible. A TTY-only program stays usable without claiming structured
steering. A view change never schedules a model turn.

**Exit test:** run the [parent/worker interaction cases](06-review.md) with a
cooperating adapter. A worker question releases a waiting parent; competing
answers resolve once. Progress does not wake a model. The result takes one
route even if a human detaches the view during the run.

## M5 — Qualify integrations individually

Prefer a native client or backend when available. For a tmux dialect, support
only the tested command, format, shell and ownership semantics. Keep selection
opt-in and local to the launch. Do not claim general tmux compatibility.

**Exit test:** record the provider version, platform, shell, requested actions,
observed lifecycle and unsupported cases for each profile. For OpenCode, prove
one existing worker is displayed, not dispatched twice. For Claude Teams,
verify the actual launch and same-pane replacement path. For OMX, require
conditional ownership checks and matching receipts or use a native backend.
A successful probe, split or HUD alone is not an integration pass.
