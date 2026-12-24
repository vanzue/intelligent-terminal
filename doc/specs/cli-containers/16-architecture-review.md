# M0 final architecture review: decision for M1

[Overview](README.md) · [Decisions](06-review.md#decision-register) · [Gates](12-validation-and-proof.md) · [Scenarios](15-scenario-walkthroughs.md)

**GO for M1.1, an internal grid experiment. NO-GO for declaring M1 complete,
freezing a public interface or enabling managed launches.** The review selects
an engineering baseline for the experiment. It is not product approval, a
native test result or a promise that later work will require no refactoring.

Reviewed against the source at `983da8d85` and the M0 contracts in this tree.
The [first profile](08-system-architecture.md#what-is-in-the-first-round-trip)
is the eventual M1–M3 round trip, not the scope of the first change.

## Five decisions

1. **Is a redesign required?** No blocker to a cell-first experiment was found.
   [Terminal::Create](../../../src/cascadia/TerminalCore/Terminal.cpp#L43)
   accepts cells and a logical renderer. [Painting](../../../src/renderer/base/renderer.cpp#L55)
   starts separately. This supports testing without a panel; it does not prove
   that every mode, callback or graphic resource is independent of painting.
2. **Who owns the state?** The [responsibility table](08-system-architecture.md#who-owns-what)
   separates lifetime, grid, writer, binding, authorization and results. The
   test harness temporarily owns the core in M1.1. It does not impersonate a
   production registry, issue grants or become a new execution manager.
3. **Which rule wins when contracts overlap?** Use the boundaries below. An
   extension described in a scenario does not override a first-profile refusal.
4. **What is proven?** The [arguments](12-validation-and-proof.md#safety-arguments-and-their-limits)
   require serialized commits. [Ordering checks](13-interleavings.md) test
   specific races and their negative controls. Neither establishes real thread
   ordering, resource bounds, first-frame fidelity or provider interoperability.
5. **Can later work build on this?** Yes, if M1 exposes the facts below internally
   without taking dependencies on its consumers. Freeze these responsibilities
   for the experiment, not C++ signatures, ABI, CLI grammar, quotas or timings.

## Boundaries settled by review

| Potential conflict | Decision |
| --- | --- |
| Headless grid versus zero-window host | No view is required for G1. An owner dispatcher is allowed; parser progress must not require pumping a window. Keeping a host alive and reachable with no windows is a separate G2 obligation. |
| Launch success versus activation | Only the owner starts the connection. A creation handoff is irreversible, not proof of success. Placement consumes existing content, not a launch recipe. First paint is a G3 test, not a prerequisite for G1 or G2. |
| Active grid versus viewport | Capture the mutable grid, not the renderer's scrolled rectangle. Do not change the user's scroll offset to obtain a sample. |
| Rejection versus cleanup | A failed admission may release its own reservations, not another terminal. Owner retention policy runs independently. Close removes access; it does not authorize early resource refunds. |
| Drain deadline versus immutable output | A sealed prefix can be incomplete. If a writer is still mutating the grid at the deadline, report incomplete with no screen. Never publish an unsafe snapshot or release an in-use object to meet a timeout. |
| Pending approval versus absent UI | An existing application question can remain pending without a view. A new external action with no trusted approval surface is unavailable, not queued for execution on the next attach. |
| Terminal support versus application support | Terminal exit is not an assignment result. S4–S7 need a cooperating recipient. A refusal in S9 or S10 is not evidence of provider compatibility. |

## M1.1 handoff

Start in [ControlCoreTests](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L37).
The [test project](../../../src/cascadia/UnitTests_Control/Control.UnitTests.vcxproj#L31)
already links the control and core libraries; [test access](../../../src/cascadia/TerminalControl/ControlCore.h#L542)
allows inspection without adding a public WinRT member. Use the production
cell-initialization path, not a second emulator or a test-only parser.

1. **Record a failing boundary first.** Use a recording `ITerminalConnection`
   with independent output, readiness and retirement controls. Record size at
   start, start count, write order and closure. The existing program-status
   double starts connected and `_standardInit` uses pixels; neither by itself
   tests this boundary. The fake supplies events and records handoffs; it must
   not implement the ordering rule being tested. Exercise the same readiness
   logic intended for the native writer. Run with normal callback dispatch too:
   [the unit-test switch](../../../src/cascadia/TerminalControl/ControlCore.cpp#L2300)
   changes scroll notification behavior. Keep lock checks enabled.
2. **Separate the cell step.** Share grid creation and settings application
   with [visible initialization](../../../src/cascadia/TerminalControl/ControlCore.cpp#L935).
   Validate size before mutation. A repeated initialization must not recreate
   the grid, erase a marker, resize the connection or invoke a second start.
   Grid readiness cannot be the guard for operations requiring an Atlas engine.
3. **Observe the same instance.** Run the [120 × 40 oracle](10-headless-rendering.md#deterministic-oracle)
   with no `TermControl`, measured panel, Atlas engine or paint. Require `ABxyE`
   and one `ESC[3;9R`. Test distinguishable replies across readiness and a late
   callback after retirement. Verify alternate and primary grids, scrolling,
   settings reload and close. Recheck ordinary visible initialization separately.
4. **Stop at the test boundary.** No new production launch entry, managed user
   content, protocol verbs, package behavior, agent integration or public IDL.
   Record the native run and failures against G1. A recording writer does not
   establish that [ConPTY writes](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L739)
   progress or that [shutdown](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L946)
   completes under backpressure.

## Conditions for advancing

| Next decision | Evidence and owner | If the assumption fails |
| --- | --- | --- |
| M1.1 → M1.2, native execution and retention | ControlCore: G1 without hidden UI or a second parser. TerminalApp: review the proposed same-owner recovery route before admitting independent work. | Stop and revisit the grid/engine split if a live view is necessary. Do not substitute an invisible tab. |
| M1 exit → M2 | ConPTY and owner: G2 on real pipes, truthful exit and drain, charged lifetimes, measured cleanup, and local recovery without the tray. | Keep independent launch unavailable. Revisit the writer or owner boundary rather than exposing a partially working launch. |
| M2 exit → M3 | TerminalApp: G3 proves a silent first frame, exact binding, inert staging and rollback. | Reject placements that cannot be made safely. Do not launch a replacement. |
| Expose WT Protocol | Protocol and approval UI: G4 establishes the real caller binding and legacy coverage. | Withhold external operations. Internal grid tests are not authorization evidence. |
| Claim application or provider support | Recipient: G5 for structured actions. Integration owner: G6 per versioned profile. | Advertise only separately qualified capabilities. Never translate missing actions into keystrokes. |

Reopen the affected decision if a later consumer needs to recreate the grid,
start a process from a view, derive identity from placement or use the renderer
as the protocol clock. Otherwise keep changes local: M2 consumes live state and
supplies measured size; M3 consumes bounded copies and connection evidence;
M4–M5 route application intents outside the core. Track actual test evidence
in the [review record](12-validation-and-proof.md#review-record), not by changing
this design verdict into a runtime pass.
