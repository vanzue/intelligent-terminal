# Technical roadmap: from a live grid to agent integrations

[Overview](README.md) · [Architecture diagram](architecture.svg) · [Decisions](06-review.md) · [Verification gates](12-validation-and-proof.md)

**Proposed sequence, not implementation status.** The [final M0 review](16-architecture-review.md)
recommends starting with an internal grid test. Prove the full round trip with
a local TUI before involving an agent, a new service or a tmux adapter.

## Dependencies and scope

| Milestone | Deliverable | Depends on |
| --- | --- | --- |
| M0 — Architecture and feasibility | Defined first profile, decisions, failure semantics and evidence plan | Source review and explicit assumptions |
| M1.1 — Internal grid | A queryable grid and ordered replies with a recording connection, no layout | M0 grid and lifetime boundaries |
| M1.2 — Native headless terminal | The same grid on real ConPTY, retained by its owner | G1 and a reviewed recovery plan |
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

### Terminal Server track

[TS1–TS7](17-terminal-server.md#migration-and-exit-tests) describe how to move
responsibilities, not when to expose capabilities. [TS2.1](17-terminal-server.md#ts21-pane-visibility-and-retention)
keeps Hide distinct from Detach. [TS2.2](17-terminal-server.md#ts22-read-only-session-lookup)
shares process observations with the [TS3 legacy adapter](17-terminal-server.md#ts3-first-change-pane-status)
inside `WindowsTerminal.exe`. [TS4a](17-terminal-server.md#ts4a-legacy-pane-directory)
extracts enumeration, output, status and variable reads for live and kept
pages. [TS4b](17-terminal-server.md#ts4b-live-hosts-and-context) completes
the GUI-dependent read side. [TS4c](17-terminal-server.md#ts4c-pane-commands)
routes pane commands through those same snapshot providers.
[TS4d](17-terminal-server.md#ts4d-event-routing-and-subscriptions) separates
page selection, UI dispatch and bounded subscriber delivery. COM no longer
traverses the GUI. [TS5a](17-terminal-server.md#ts5a-a-cross-process-screen-replica)
tests full and incremental visible grids in a replaceable diagnostic process.
[TS5b](17-terminal-server.md#ts5b-native-atlas-viewer) renders the replica
with native Atlas, compares text frames pixel for pixel, and exercises local
device recovery. [TS5c](17-terminal-server.md#ts5c-interactive-atlas-viewer)
returns ordered interaction to the owning core. A PowerShell runspace and an
unsubmitted line survive viewer replacement. Closing the viewer can leave
that shell working without a window until the same lab is reopened. A complete
GUI, physical input and IME checks, sustained contention and a measured choice
of transport remain open before TS6. A separate executable is neither required
for M1 nor a substitute for the M2/M3 gates.

## M0 — Architecture and feasibility

M0 is a design review, not a requirement to build the entire platform before
starting M1. Review the following in order:

1. **Boundary and ownership:** [scope, record owner, last window and budgets](08-system-architecture.md).
2. **Engine and concurrency:** [cold grid and first frame](10-headless-rendering.md),
   [state transitions, commit points and rollback](09-state-machines.md).
3. **Control:** [grants, receipts and lifetime of evidence](11-protocol-and-authorization.md).
4. **Applications:** [recipient arbitration](00-agent-interaction.md) and
   [independent capability profiles](05-connected-io.md).
5. **Failure review:** [counterexamples and proposed resolutions](14-design-resolutions.md),
   [bounded checks](13-interleavings.md) and [verification gates](12-validation-and-proof.md).
   Challenge the assumptions behind each guarantee, not only the happy path.
6. **End-to-end review:** walk [S1–S10](15-scenario-walkthroughs.md) through
   success, partial failure, races and recovery. Separate the independent
   terminal from actions that require an application runtime or a versioned
   adapter. A required but unavailable action must have a safe rejection path.

**Exit criterion:** each applicable [decision](06-review.md#decision-register)
has an agreed scope, responsible component, rejection behavior and a testable
outcome. A missing mechanism is either a blocker for that capability or an
explicitly unsupported extension. Record review sign-off separately from
runtime evidence. The [decision](16-architecture-review.md) is scoped to
M1.1; the product and integration gates below remain open.

## M1 — Break the UI startup dependency

Today, [TermControl](../../../src/cascadia/TerminalControl/TermControl.cpp)
waits for nonzero panel dimensions. [ControlCore](../../../src/cascadia/TerminalControl/ControlCore.cpp)
uses the renderer and font to derive a grid. Only then does the normal creation
path start the connection. Hiding a tab after this sequence does not solve cold start.

**M1.1 — G1.** Follow the [internal test handoff](16-architecture-review.md#m11-handoff).
Separate grid initialization in cells from view binding and painting. The
visible path can derive cells from layout; the test supplies validated cells.
Both initialize the same screen, history, modes and VT parser exactly once.
Use the [recording-connection oracle](10-headless-rendering.md#deterministic-oracle).
No new product entry point, UI attachment, CLI or application adapter is needed.

**M1.2 — G2.** Start with the [entry review](12-validation-and-proof.md#m12-entry-review).

- **M1.2a — native execution.** Install the consumer and reply path before
  starting [ConptyConnection](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp).
  The [isolated transport tests](12-validation-and-proof.md#m12a-native-conpty)
  cover stalled writes, cancellation, output drain status, bounded VT observer
  delivery, creation-time root evidence and literal CRT argument round trips.
  The launch evidence is not a registry receipt. [Close during initial client connection](01-launch.md#close-during-first-client-connection)
  has its own fixed-client regression. Continue to check the original root and
  console host, not just registry withdrawal, before admitting new workloads.
- **M1.2b — independent ownership.** The [private owner tests](12-validation-and-proof.md#m12b-handoff)
  exercise the real `ContentManager`, exact session lookup, bounded final
  text snapshots, timed retirement, delayed refunds and [reader setup failure](12-validation-and-proof.md#reader-setup-failure-after-creation).
  The [resource runs](12-validation-and-proof.md#retention-and-resource-samples)
  sample the test host, not a safe production budget. Still measure variable
  payloads, reflow and whole-process costs.
- **M1.2c — zero-window recovery.** The [portable Debug preview](12-validation-and-proof.md#m12c-portable-preview)
  exercises the [owner policy](08-system-architecture.md) with a real window,
  a fixed native counter and a local management list. This is not a general
  launch UI or a substitute for the M3 protocol and authorization gate.
- **M1.2d — resize and deferred reflow.** The [native budget test](12-validation-and-proof.md#m12d-deferred-reflow)
  changes the live alternate grid, supersedes its pending main size, checks
  admission during the overlap, and measures reflow and cancellation. This is
  an owner-serialized grid operation, not a user resize command or a view.
- **M1.2e — recovery loss.** The [portable recovery tests](12-validation-and-proof.md#m12e-local-recovery-loss)
  exercise blocked activation before and after closing the last window, a
  management-only fallback, recovery of the original route and tray registration
  failures. Separate the fixed workload from arbitrary user admission. A targeted
  shell notification is not a full desktop restart.
- **M1.2f — recovery resources and managed output.** Compare like-for-like
  [idle windows](12-validation-and-proof.md#m12f-recovery-resources) instead of
  assuming immediate post-close handle counts are leaks. Bound unfinished VT
  sequences and retained hyperlink text independently of the cell ledger.
  [Quota refusal](12-validation-and-proof.md#m12f-managed-output-limits) is a
  failed interpretation, not an instruction to stop draining the pipe.
- **M1.2g — DEC page capacity.** [Count backing pages](12-validation-and-proof.md#m12g-dec-page-capacity)
  against the same owner limit, including old and new page storage during lazy
  resize. Refuse an unaffordable page operation without parsing its suffix on
  the wrong page. Ordinary terminals do not opt into this ledger.
- **M1.2h — decoded images.** Bound [Sixel pixel allocations](12-validation-and-proof.md#m12h-decoded-images)
  per terminal and across the owner. Count both decoder and row storage, even
  while expanding or copying a row. Distinguish an explicit resize that can
  discard its candidate from a failure inside a running VT command.
- **M1.2i — variable row storage.** Charge [heap text and attribute runs](12-validation-and-proof.md#m12i-variable-row-storage)
  separately from inline cell storage. Reserve growth before changing run
  lengths. Check the packed row offset even when the byte budget has room.

**M1 exit:** both G1 and G2. Any hidden control or required window measurement
fails the headless test. M2, not M1, is responsible for showing the first frame.

## M2 — Attach the content, not a new process

### Scope of the first experiment

The [release gates](12-validation-and-proof.md#evidence-required-to-advance)
do not change. While G2 is open, an **isolated test** may probe a presentation
assumption without making Attach available in the preview. Record the test
as feasibility evidence, not M1 exit or a partial G3 pass.

| Scope | Entry conditions | Stop condition |
| --- | --- | --- |
| [B1: owner-only claim tests](12-validation-and-proof.md#b1-owner-only-binding) | Fixed native fixture, same dispatcher and owner, existing admission and cleanup paths, no UI or external control | Stop if a stale claim can release another claim, if expiry can retire a pinned record, or if abort affects the running client. |
| [B2: first frame in a disposable Debug host](12-validation-and-proof.md#b2-silent-first-frame) | Claim tests pass. One ordinary test window, one destination, same dimensions, [silent oracle](10-headless-rendering.md#deterministic-oracle), separate explicit Close. Instrument start, grid initialization, resize, focus, input and presentation. | Stop on a second start, replacement grid, premature side effect, missing original output or inability to detach and clean up. No live-shell, DPI, split or agent claims follow from this test. |
| [B3: cross-window reattachment](12-validation-and-proof.md#b3-cross-window-reattachment) | B2 plus a second disposable window on the same dispatcher. Let the fixed client advance only while detached. Check both rows on B's first frame, then close A. | Stop on stale input or callbacks, changed client identity, missing output or a resize. Reject a mismatched B explicitly. |
| [B4: measured reflow](12-validation-and-proof.md#b4-measured-reflow) | B3 plus an 80 × 25 destination. After commit, measure the empty leaf and resize off the dispatcher. Require the original client to confirm its dimensions and the wrapped cursor before painting. | Stop on early paint, clipped text, a second resize signal, or replacing the client. Refusing a deliberately smaller panel must not undo the reflow. |
| [B5: resize lifecycle](12-validation-and-proof.md#b5-resize-lifecycle) | Hold the resize after submission. Explicitly close B or let the native client exit. Separately retry the failed B4 presentation six times on the same client. | Stop on a late frame, a hanging dispatcher, a false complete screen, extra launch or resize, or outstanding engine or owner charges. |
| [B6: fixed interaction round trip](12-validation-and-proof.md#b6-fixed-interaction-round-trip) | B3 or B4 with a fixed VT client. After each first-frame check, exercise local scrollback and a specific character, arrow, click and wheel sequence. Require client receipts in both windows. | Stop on an early, stale, missing or duplicated event, local scrolling that writes to the program, or a focus change. No desktop input or arbitrary shell. |
| [B7: focus and selection](12-validation-and-proof.md#b7-focus-and-selection) | B6 plus explicit XAML focus after the silent first frame. Verify local drag selection, switch to the shell and back, then detach the focused control. | Stop on the wrong focus or text provider, active composition, extra input, missing focus reports or incorrect shell restoration. No global keys, language switching or real IME automation. |
| [B8: hands-on input pad](12-validation-and-proof.md#b8-hands-on-input-pad) | Dedicated instrumented Debug layout, one fixed line editor, two windows, same 88 × 24 size, 15 minutes. Check unfinished input, explicit detach, new window and return. | Stop on a second pad, stale input, a queued detach during composition, changed PID, lost line or orphaned work. Manual candidate checks are not automated evidence. |
| [B9: background list](12-validation-and-proof.md#b9-background-list) | Separate instrumented layout, up to three fixed pads and one borrowed view. Window X explicitly detaches the B9 view first. Reopen through the original executable with no auto-attach. | Stop on a new owner, extra pad, lost unfinished line, stale view, incorrect clock or termination of another row. No recovery across owner death. |
| [U1: one terminal in a split or a tab](12-validation-and-proof.md#u1-one-terminal-in-a-split-or-a-tab) | Reuse the real pane tree and visibility controls. Hide and restore without rebinding; detach while hidden, attach in a tab, then show in another window. | Reject a stale anchor or a split that cannot fit. Check exact leaf promotion, stale close, zero-window recovery and startup cancellation separately. |
| [U2: real PowerShell session](12-validation-and-proof.md#u2-real-powershell-session) | On a separate instrumented layout, launch one fixed PowerShell 7 profile headless. Resume the same interactive runspace across hide, split, tab and zero windows. | Require client-owned state and output, not just a PID or elapsed timer. Verify active and windowless exit, final inspection and selective close. No arbitrary command-line launcher. |
| [U3: measured PowerShell viewport](12-validation-and-proof.md#u3-measured-powershell-viewport) | Fit that shell to the actual panel, reuse the engine during a live resize and remeasure on restore. Compare the rendered cells with the client's own console size. | Reject old measurements, premature input and an attach that overtakes a withdrawn resize. Preserve history, unfinished input, prompt and final output. Distinguish window detach from pane close. |
| [U4: native entry and detach](12-validation-and-proof.md#u4-native-entry-and-detach) | Select the fixed workload via the normal + button in the lab. Reuse the row's detach transaction from native pane and tab actions. Allow a selected leaf in a visible ordinary tree. | Check the exact split and siblings before and after insertion. Reject a changed selection and a second interactive view. This is ownership from launch, not conversion of a running unmanaged connection. |
| [U5: concurrent shell views](12-validation-and-proof.md#u5-concurrent-shell-views) | Allow different sessions to own views simultaneously. Use managed peers as split anchors. Close only the views in the requested window. | Reject a duplicate binding, stale peer and cross-window confirmation. Exercise simultaneous reflow, input isolation, root promotion and windowless recovery with distinct clients. |
| [U6: managed workspace](12-validation-and-proof.md#u6-managed-workspace) | Start a plain lab window with a managed PowerShell rather than a console guide. Separate a compact management surface from tab and pane lifetime. Admit a right or lower neighbor from the toolbar or a layout chord. | Reject stale selection and insufficient room before launch. Reopen the sole live record after zero windows. Require explicit selection for multiple records, other windows or a sealed result. Last detach must leave a usable chooser with no extra application. |
| [U7: whole-window recovery](12-validation-and-proof.md#u7-whole-window-recovery) | For one complete managed window, restore value-only layout, order, proportions, focus and hidden leaves on a plain reopen. | One owner revision for the group. No input before the selected projection is ready. Exercise smaller destinations, explicit retry, member exit, cancellation and rollback after publication. Never relaunch, steal a view or resurrect an explicit detach. |
| [U8: native actions](12-validation-and-proof.md#u8-native-actions) | Route local tab and split commands to the same runtime, with a session button instead of a permanent lab toolbar. | Cover leading edges, a non-half fraction, tab bursts, isolated windows, native close, multiple chrome layouts, idle wake and repeated recovery. Keep the test profile and normal launch surfaces distinct. |
| Local interactive preview | G2 reviewed and passed for the intended workload. Verify claim, first frame, input revocation, local recovery, close and postcommit failure handling on that exact path. | Keep the entry hidden if any required path is missing. A fixed counter is not qualification for user-selected executables. |
| General command admission | Qualify actual whole-process costs and pressure policy for the broader workload. Public control also requires G3 and G4. | Do not treat test budgets, a GUID or a successful preview as permission to launch. |

B1 exercises the owner slot against synthetic destinations. B2 checks the
[actual test window and staged leaf](10-headless-rendering.md#b2-a-same-size-first-presentation)
and samples the first Atlas submission, not just the binding. B3 exercises
[reattachment](10-headless-rendering.md#b3-same-size-reattachment-in-another-window)
with fresh callbacks, not a second call to the first-bind initializer.
[B4](10-headless-rendering.md#b4-resize-before-reattachment) separates the
resize signal from confirmation and the first frame. [B5](08-system-architecture.md#resize-lifetime)
checks the lifetime of that operation when the target closes or the client exits.
A failed presentation gets a fresh binding, not another client. B6 tests
control-level input only in the instrumented host. B7 separates [XAML focus,
text services and terminal reports](10-headless-rendering.md#b7-focus-across-tab-switches-and-detach).
B8 is a separate [manual test](README.md#try-the-b8-input-pad). B9 adds an
[owner-backed list](README.md#try-the-b9-background-list) to a separate layout,
not an interactive counter preview. Only the [opt-in PowerShell workload](README.md#try-the-u5-powershell-sessions)
uses a real shell in the list. Its [measured path](10-headless-rendering.md#u3-live-viewport-sizing)
is not a change to the fixed B2–B9 fixtures. Keep Attach disabled in the normal preview.
Physical keyboard and pointer routing, real IME composition and the resource
gate still need separate qualification.

### Binding and detach

Reuse the ownership and rollback rules from the [content transfer path](../../../src/cascadia/TerminalApp/TerminalPage.cpp),
not its early binding of a live control. Reserve one terminal and verify the
[exact destination](03-layout.md#destination-identity). On the destination UI
thread prepare an inert candidate and validate the layout. Commit the binding
and route only on successful placement. Then apply measured dimensions and paint current
state. Roll back a failed claim; report a [postcommit presentation error](09-state-machines.md)
separately. Never fall back to launching another command.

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
- Start with independent headless launch, scoped discovery/inspect, grid
  capture, authorized detached input, attach, detach, wait and close. Require
  the [authorization and compatibility gate](11-protocol-and-authorization.md).
  Qualify replacement separately: respawn changes the connection, while
  changing views does not. Never let an old writer follow the replacement.
  Keep WTA mutations on the confirmation-gated action path.

**Exit test:** repeat M1–M2 from separate, short-lived CLI invocations. Save
the issued reference outside `wtcli`, lose the execute invocation after handoff
and reconcile the original operation from another invocation. Verify one root,
no retargeting after window-number reuse and no access for a denied caller.
Cover fast exit, bounded retention, final output and the agreed last-window policy.

### First end-to-end demonstration

Use Vim in a disposable, unsaved buffer as a human-readable check alongside
the deterministic fixture. These are actions, not proposed command spellings.

| Step | Evidence |
| --- | --- |
| Save the operation reference, then start Vim headless at 120 × 40 | Record the launch count, root process and `session_id`. No new tab or pane appears. |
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
route even if a human detaches the view during the run. Repeat [S4–S7](15-scenario-walkthroughs.md#s4-five-workers)
with partial dispatch, handback, parent Stop and actual helper loss.

## M5 — Qualify integrations individually

No provider is qualified by this proposal. For each candidate record the
exact version, platform, launch mode, stream owner, endpoint identity source,
[capability level](05-connected-io.md#qualify-capabilities-independently),
supported actions, rejection cases and evidence of teardown. Requalify when
those assumptions change.

Prefer a native client or backend when available. For a tmux dialect, support
only the tested command, format, shell and ownership semantics. Keep selection
opt-in and local to the launch. Do not claim general tmux compatibility.

**Exit test:** record the provider version, platform, shell, requested actions,
observed lifecycle and unsupported cases for each profile. For OpenCode, prove
one existing worker is displayed, not dispatched twice. For Claude Teams,
verify the actual launch and same-pane replacement path. For OMX, require
conditional ownership checks and matching receipts or use a native backend.
A successful probe, split or HUD alone is not an integration pass.
