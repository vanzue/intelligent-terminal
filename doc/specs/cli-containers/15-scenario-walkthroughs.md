# M0: ten end-to-end scenario walkthroughs

[Overview](README.md) · [Invariants](14-design-resolutions.md) · [Ordering checks](13-interleavings.md) · [Evidence gates](12-validation-and-proof.md)

These are **design traces**, not reports of running Vim, Windows or an agent.
Each starts with a user goal and follows the decision through cleanup. Repeat
from the indicated boundary to inject each alternative; mutually exclusive
branches are not steps in one run. Operation names are not CLI syntax.

| Scope | Scenarios | Review outcome |
| --- | --- | --- |
| Independent native terminal | [S1](#s1-headless-build), [S2](#s2-vim-before-first-paint), [S3](#s3-two-windows), [S8](#s8-the-last-window) | Defined outcomes for the first profile. G1–G4 still require native evidence. |
| Cooperating application | [S4](#s4-five-workers), [S5](#s5-human-takeover), [S6](#s6-a-worker-asks-while-the-parent-waits), [S7](#s7-the-parent-disappears) | Conditional on recipient arbitration and a declared result owner. Do not infer these from terminal I/O. |
| Versioned integration | [S9](#s9-show-an-existing-opencode-worker), [S10](#s10-claude-teams-and-a-tmux-dialect) | Qualification plans only. The first profile must reject unverified integration semantics. |

For each trace, record synthetic identities, generations, ordered decisions,
counts and final dispositions. `R` identifies an operation, `T` a connection,
`V` a committed view, `D` a delegation and `Q` a question. None is a grant.
Count application roots separately from terminal helpers, local clients,
assignments and model starts. Never infer one count from another.

## S1: Headless build

**Goal:** start a build, close the launcher, then recover the actual outcome.
[Launch](01-launch.md) · [Evidence](11-protocol-and-authorization.md#evidence-is-not-interchangeable) · G1/G2/G4 · INV-01/08/09/12

1. The build driver saves `R1` from issue. A separately approved execute hands
   off one native fixture to the owner. Lose the CLI before it prints the
   receipt. Query `R1` from another authorized invocation: pending, then
   started with `T1`. No new terminal view or duplicate build root appears.
2. Let the build outlive both a short wait and the launch receipt retention
   interval. `query(R1)` can now be unknown while `inspect(T1)` still reports
   running. A new authorized wait follows `T1`, not the expired operation.
3. The root exits with code 7. Another console client emits the last marker
   and disconnects. Only after the parser barrier can the waiter see final
   output status. Inspect the sealed grid, then explicitly release the record.

**Forks.** Lose the issue reply instead: no child. Fail the next read with the
marker already staged: preserve it once but report an incomplete drain on an
unconfirmed end. Separately block a parser callback through the drain deadline:
if no safe prefix can be sealed, report incomplete with no screen and defer
resource release. Race removal with finalization: a registered waiter gets the
winning disposition, subject to authorization and a live owner; a later reader
cannot recover discarded text from a receipt. Never retry the build to recover
its output. A complete drain with exit code 7 is not build success.

## S2: Vim before first paint

**Goal:** continue editing one unsaved buffer, not reopen a file or replay a log.
[Grid oracle](10-headless-rendering.md#deterministic-oracle) · [Input](04-observation.md#input-across-a-view-change) · G1–G4 · INV-04/05/07/09/10

1. Launch a disposable native Vim session headless at 120 × 40. Wait for its
   grid, not just `started`. In the initial unbound interval, use authorized
   input to enter insert mode and type marker A. Confirm A in the active grid.
2. Show `T2` in a measured split of the same size. Compare A and its cursor
   position. A human adds B, then detaches `V1`. `T2` is still running.
3. Show `T2` in a different-sized tab as `V2`. After any application redraw,
   verify A and B in the same buffer. Exit without saving, inspect the final
   read-only screen, then close. Returning to the main screen on exit is valid;
   the final grid need not be a snapshot of Vim's former alternate screen.

**Forks.** Delay an automated Enter selected before step 2 until after detach.
The GUID and `attached=false` match again, but the unbound interval does not:
reject the old Enter. If the claim merely aborted, the interval never changed;
a write attempted during the claim is busy, not deferred. Deny a resize over
budget without losing the old grid. Repeat with the silent fixture: a Vim redraw
could conceal a broken first frame, so it cannot substitute for the oracle.

## S3: Two windows

**Goal:** arrange an existing worker without redirecting the user's typing.
[Target identity](03-layout.md#destination-identity) · [Commit](09-state-machines.md#a-view-transaction-is-not-a-process-transaction) · G3/G4 · INV-02–06

1. Select a right split at leaf L in window A. During approval the user starts
   an IME composition in B. Without selecting A or L, stage the split and
   compare the actual leaf, side, anchor and revision to the approved target.
2. Publish one binding. The composition completes in B. Detach from A and make
   a separate request for a tab in B. If successful, the connection is unchanged
   and an old resize from A cannot affect B.

**Forks.** Let a second destination compete: only the winning claim can publish.
Destroy A and reuse its number, change L's revision, or leave insufficient
space: abort with no fallback, focus change or candidate-originated resize.
If step 2's second placement fails, the terminal is unbound; no implicit move
back to A. On postcommit device failure report the committed placement, then
recover or detach only that generation. A lost reply is reconciled by operation;
inspect the current binding before requesting another change.

## S4: Five workers

**Goal:** collect five outcomes with one authorized continuation, even out of order.
[Group policy](00-agent-interaction.md#waiting-for-a-group) · G5 · INV-13–16

Freeze `D1…D5`, verify the five routes and reserve result capacity. Register
one `resume once` for **all settled**, then dispatch. The idle parent has no
question wake; an eligible human handles D4's question. The letters in the
[model](13-interleavings.md) correspond to D1…D5 in order.

| Incoming evidence | Settled members | Parent starts from this continuation |
| --- | ---: | ---: |
| D1 succeeds; its notification repeats | 1 | 0 |
| D2 and D3 succeed; D4 asks Q4 | 3 | 0 |
| Human answers Q4; D4 later reports terminal failure | 4 | 0 |
| D5 succeeds; the parent is eligible and idle | 5 | 1 |
| D5 is redelivered or a worker view reopens | 5 | 1 |

**Forks.** No capacity before dispatch means no assignments. A definitive
refusal for D5 after D1–D4 started settles D5 as not dispatched. An uncertain
send instead stays unresolved: reconcile that assignment or report four known
outcomes and one unknown at the deadline. Do not rerun the four workers or
shrink the set. If Stop wins before scheduling, retain outcomes with zero wakes;
a later Stop cannot unsend a committed invocation. Five settled is not five
successful. A busy parent defers and rechecks eligibility before spending the wake.

## S5: Human takeover

**Goal:** a human intervenes and hands the same run back without reviving old work.
[Human control](00-agent-interaction.md#human-control-and-presentation) · G5 · INV-04/13–16

1. A parent steer for run B9 is queued under automation generation 1. Opening
   the pane changes no scheduling rights. The person requests takeover; show
   pending until the recipient confirms the boundary.
2. The recipient commits manual control. Hold unapplied automation. The person
   edits, detaches and reopens the view. Manual control and the agreed result
   route persist; private drafts do not become parent messages.
3. Explicit handback starts a fresh automation generation. A delayed generation-1
   steer is stale even if the endpoint and B9 are unchanged. The human can
   explicitly authorize a new submission after reviewing the held items.

**Forks.** A tool issued before takeover may still run; show its real status.
Lose the acknowledgment: reconcile control state before allowing more automated
writes. Stop remains available. If native and structured actions have no common
ordering authority, reject takeover rather than simulating it with pane focus.

## S6: A worker asks while the parent waits

**Goal:** unblock the worker without a recursive parent turn or double answer.
[Wait registration](00-agent-interaction.md#ordering-rules-for-a-cooperating-runtime) · G5 · INV-13–16

1. Unlike S4, the parent has a live `await` tool. The worker stores Q8 between
   the parent's initial inbox read and registration. Register and recheck: the
   tool yields Q8 to the existing turn, not a new model invocation.
2. A human and parent answer Q8. Commit one valid answer and one worker resume
   intent. Return already resolved to the loser. Guidance cannot resolve Q8;
   an unrelated permission request remains pending.
3. The parent waits again with the same membership and prior outcomes. A result
   received during the gap is returned once, not also sent as a steer.

**Forks.** If the human answered before the parent inspected Q8, report its
current resolution instead of reopening it. If no eligible responder remains,
expire or report unavailable. A blocking parent unable to yield and an idle
parent authorized only to wake on all results are both insufficient as sole
responders. Require an alternate route before accepting interactive work.

## S7: The parent disappears

**Goal:** know who can collect a result and whether anything should stop.
[Delivery lifetime](05-connected-io.md#who-keeps-the-result) · G4/G5 · INV-01/12–16

Start with an assignment accepted, a declared result owner and a live worker.
Inject each loss separately. These are not interchangeable disconnect signals.

| Loss | What continues | Recovery or terminal outcome |
| --- | --- | --- |
| Launch CLI after independent handoff | Terminal I/O | Reconcile R1 as in S1. No cancellation. |
| Worker view only | Connection, scheduler and result route | Reattach the same terminal. No extra assignment or model start. |
| Original helper, helper-bound delivery | No promise of continued result delivery | Disarm its wake. Report unavailable or unknown; no redirect by tab. |
| Parent or helper, independent framework still owns results | Store a result arriving before or after loss until expiry | Freshly authorized collection only. No automatic wake or restoration of MCP rights. |
| Declared connected owner, extension only | Negotiated grace period for the owned execution | Verified reconnect before expiry can disarm cancellation. Otherwise request cancellation once and report its actual outcome. A late reconnect cannot undo it. |
| Terminal process | No local continuity guarantee | Old grants and waits end. A remote conversation may survive independently; never infer success or resume it automatically. |

**Forks.** A new helper with the old tab label cannot claim the old return
route or cancel the loss timer. If retained delivery is required but only
helper-bound delivery exists, reject before dispatch. Explicit handoff is not
part of the first integration.

## S8: The last window

**Goal:** find a background terminal even when Explorer and the tray are absent.
[Owner policy](08-system-architecture.md#last-window-and-explicit-quit) · G2–G4 · INV-08–12

1. Start or detach `T8` before removing the last window. An unbound terminal
   retains its owner. Closing a still-bound leaf instead is a close request,
   not an implicit detach. Test the two actions separately.
2. Fail icon registration and restart Explorer. An external caller without a
   trusted approval surface gets no content or queued approval. The human
   opens the same instance's local management list. It shows `T8` without
   auto-attaching. Show or close it explicitly.
3. Repeat with natural exit at zero windows. Keep final content through the
   applicable retention period. After actual release and absent another reason
   to stay alive, the owner can quit; a receipt alone cannot keep it alive.

**Forks.** Race last-window shutdown with admission of a source-independent
launch. Shutdown first: zero starts. Admission first: retain the owner through
cleanup. Separately invalidate a required source before handoff: reject despite
the lifetime reference. A different instance cannot adopt `T8`. Without a
qualified local recovery path, do not admit independent background work.

## S9: Show an existing OpenCode worker

**Goal:** show an already dispatched server worker, not a second assignment.
[Existing worker selection](05-connected-io.md#showing-an-existing-worker) · G6 (G5 for structured actions) · INV-02/05/12–16

1. Record the verified backend, conversation and epoch, and baseline assignment
   count of one. Two requests in the same scope ask to show the worker. Reuse
   an eligible local client; if none exists, reserve and launch at most one
   client for these requests. Verify its endpoint before exposing its view.
   Switch conversations between verification and publication in a separate
   run: the provisional client may have started, but no stale view may publish.
2. An existing binding is reported, not stolen. If unbound, apply the ordinary
   exclusive placement transaction. Detach and show elsewhere. Worker dispatch
   count stays one; new model starts attributable to Show stay zero.

**Forks.** A matching history ID on a private ACP backend does not establish
live identity. Refuse that binding. On a lost launch reply reconcile the client
operation before retrying. On split rejection retain the verified client and
retry placement only. A conversation switch invalidates old actions. Closing
a local client is not proof of server cancellation. Without version-specific
proof, report unsupported rather than launching a new worker to mimic Show.

## S10: Claude Teams and a tmux dialect

**Goal:** decide if the requested teammate workflow can run faithfully **before**
creating its first pane. [Profile evidence](05-connected-io.md#evidence-is-specific-to-an-interface) · G6 · INV-01/03–06/12/16

1. Identify the actual mode. An in-process teammate does not imply a separately
   attachable terminal. For a multiplexer profile, record the exact version,
   platform, shell, command sequence, target, working directory and ownership
   expectations. Check the entire required path, not only a version probe.
2. **First profile:** if this path needs shell parsing, WSL or same-pane
   replacement, reject the integration before creating a placeholder. Expected
   additional client, pane and worker counts are all zero. Do not switch modes
   for the caller. This does not preclude running an ordinary native CLI.
3. **Future qualification only:** trace a probe in connection T1, then an
   authorized replacement in that exact leaf. Commit the scoped alias to T2
   only on confirmed replacement. Delayed input or close for T1 must not reach
   T2. Verify the provider receives one assignment and one completion route.

**Forks.** If the target moves or ownership changes before retirement, reject
without touching it. If startup fails after retirement, report that failure,
not a running predecessor. Reconcile an uncertain receipt; never create a
fallback split. Tear down only confirmed owned resources. A working split or
an in-process team is not a pass for this integration.
