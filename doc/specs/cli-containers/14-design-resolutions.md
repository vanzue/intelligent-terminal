# M0 design review: counterexamples and acceptance criteria

[Overview](README.md) · [Decision register](06-review.md#decision-register) · [Release gates](12-validation-and-proof.md) · [Reproduce the models](13-interleavings.md)

**Disposition: proposed design changes, not implementation sign-off.** DC numbers
identify findings from the reverse review. INV numbers are properties that must
hold across every path, not extra APIs. The linked contracts define the rules.
The last column is a test that should fail if the indicated rule is removed.
A bounded check supports only the part it models. It does not pass a native gate.

## Launch and placement

| Finding / invariant | Counterexample and decision | Negative test and required observation |
| --- | --- | --- |
| DC-04 · INV-01 — One root per logical operation | A dying CLI loses its private R1; its replacement allocates R2. [Return R1 to the logical caller before execute](11-protocol-and-authorization.md#the-logical-caller-keeps-the-reference). | **G4:** drop the issue reply: zero starts. Drop the execution reply after handoff: a fresh authorized query finds R1 or reports unknown, never starts R2. Two intentional requests with identical arguments remain distinct. |
| DC-10 · INV-01 — Launch the approved recipe | A legacy command line can expand `%TEST_LABEL%` even inside quotes. Use [structured native launch](01-launch.md#structured-native-launch), not profile text. | **G2/G4:** define different host and child values. The fixture must see the literal argument and the approved child environment. Also cover empty arguments, quotes, trailing backslashes and Unicode. |
| DC-01 · INV-02 — One interactive owner | Two contenders can both observe a free slot. [Claim it once](09-state-machines.md#where-changes-take-effect); a prepared control is not an owner. | **G3:** pause both after lookup, allow both to proceed, and count live input owners after each step. At most one can write; an aborted claim cannot release a later one. |
| DC-01 · INV-03 — Exact placement | A single view can still be the wrong view. Compare the actual publication with the [immutable destination](03-layout.md#destination-identity). | **G3:** swap A and B, or suppress publication on successful placement. Each mutation must fail even when a later close erases all evidence. Verify the exact tab, leaf, side and route in the native tree. |
| DC-02 · INV-04 — No stale delivery | Window 2 dies, another window becomes 2. [Bind incarnations](02-identity-and-lifecycle.md), never numbers alone. | **G3/G4:** recreate the window during approval or between claim and commit. Abort, including when the layout revision also matches. Deliver stale resize, input and exit callbacks; no successor may change. |
| DC-06 · INV-05 — Attach cannot launch | A missing content lookup can reach a [legacy creation fallback](../../../src/cascadia/TerminalApp/TerminalPage.cpp#L18850). Managed attachment has no launcher. | **G3:** retire the target after lookup. Verify no new root, no replacement shell, no extra assignment and no fallback tab. Count application starts separately from opt-in helper prewarming. |
| DC-06 · INV-06 — Preparation is inert | Existing `Prepared` controls can bind callbacks before insertion. [Stage destination-local resources only](09-state-machines.md#a-view-transaction-is-not-a-process-transaction). | **G3:** inject failure after each preparation step. Record zero candidate-originated resize, reparent, focus, input or automation calls, even if reversed later. Independent output must still advance the grid. |

## Terminal state and lifetime

| Finding / invariant | Counterexample and decision | Negative test and required observation |
| --- | --- | --- |
| DC-05 · INV-07 — No paint dependency | An unpainted mode can miss its timeout; a new engine can miss a downloaded font. [Retain protocol state and definitions](10-headless-rendering.md#what-survives-without-an-engine). | **G1/G3:** omit the end of a synchronized frame and advance a test clock. Query before and after expiry, attach while silent, reset a downloaded glyph and recreate the engine. Compare replies and current glyph definitions, not only cell text. |
| DC-07 · INV-08 — Truthful final output | An immediate next-read failure can precede dispatch of the prior chunk. [Seal behind the parser](10-headless-rendering.md#finalization-barrier), not on root exit. | **G2:** force immediate and pending read completion paths with a staged marker. Observe it exactly once. Error, truncation or forced cancellation must not report complete. No later banner may change the sealed revision. |
| DC-08 · INV-09 — Final views cannot restart | Profile close policy or Enter can destroy or replace retained content. Apply [managed final-view rules](02-identity-and-lifecycle.md#final-content-is-not-a-restart-prompt). | **G2/G3:** test successful and failed exits bound and unbound with every close policy. Enter and Ctrl+D neither start nor release; explicit close releases once. Ordinary panes retain their behavior. |
| DC-03 · INV-10 — Refund only released resources | A smaller alternate screen hides a still-large primary buffer. Charge [old, new and promised space](08-system-architecture.md#buffer-reservations). | **G2:** shrink 1,000 columns to 100 in the alternate screen, then request a second large terminal. Reject before main reflow, admit after release. Compare balances after cancellation, supersession and cleanup even when both admissions would fit. |
| DC-09 · INV-11 — User recovery | A live process and a requested tray icon do not prove reachability. Require [same-owner management without the icon](08-system-architecture.md#recoverability-without-a-tray-icon). | **G2/G3:** fail icon registration, restart Explorer, close the last window. Reach the original owner, list and close, or show the same content. Without a qualified local fallback, refuse independent admission. |

## Authority and agent behavior

| Finding / invariant | Counterexample and decision | Negative test and required observation |
| --- | --- | --- |
| DC-04/09 · INV-12 — An address grants no rights | A new invocation knows R1 or the GUID. Require [fresh authorization](11-protocol-and-authorization.md#authorization-lifecycle) independent of the operation record. | **G4:** repeat with approval withheld, expired or revoked. No private data or new action; a previously committed independent launch survives. Repeat after attaching and through legacy projections. |
| DC-11 · INV-13 — Presentation never schedules work | Opening a client could inadvertently submit the original assignment. [Bind the existing endpoint](00-agent-interaction.md#address-a-session-not-a-rectangle). | **G5/G6:** count assignments, model starts and wake intents while showing, hiding and moving a worker. No additional dispatch even if focus changes. |
| DC-12 · INV-14 — A view is not the result owner | The original helper may disappear before the reply. [Declare the delivery lifetime](05-connected-io.md#who-keeps-the-result) before dispatch. | **G5:** first detach only, then separately disconnect the helper before and after storage. Detach never loses the route. Retained mode yields one authorized result; helper-bound mode cannot promise that survival. No result goes to a replacement tab by position. |
| DC-11/12 · INV-15 — Delivery is not consumption or completion | A prompt receipt could be mistaken for a result or wake. Require [recipient evidence](00-agent-interaction.md#ordering-rules-for-a-cooperating-runtime). | **G5:** duplicate an acknowledgment and race Stop against a ready continuation. No invented consumption, result or second wake. A committed answer resolves only its matching question. |
| DC-10/11 · INV-16 — No silent downgrade | A legacy launcher, separate server or ACP adapter can accept a different operation. [Qualify each interface](05-connected-io.md#evidence-is-specific-to-an-interface). | **G4/G6:** request unsupported argv semantics or steering on a busy, unverified endpoint. Reject before mutation; no shell-text fallback, second worker, synthetic keys or billable follow-up. |

## What remains open

The [final M0 decision](16-architecture-review.md) permits the internal grid
experiment without requiring a working host or opening any product path.

- **Before independent admission (M1.2):** review the lifecycle, timeout and
  capacity policies. Confirm that the no-tray recovery entry point can target
  the existing instance. If it cannot, withhold independent admission rather
  than silently changing the lifetime guarantee.
- **Before M2–M3:** demonstrate inert staging on the destination dispatcher and
  qualify the trusted caller and approval binding, including its behavior when
  no window exists. A memory model cannot prove either property.
- **Before M4–M5:** name a versioned provider and an actual result owner for
  each claimed delivery lifetime. Without evidence, keep the affected action
  unsupported. No new scheduler or daemon follows from these requirements.
