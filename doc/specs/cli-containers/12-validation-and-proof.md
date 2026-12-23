# M0: verification plan and release gates

[Design decisions](06-review.md) · [Roadmap](07-technical-roadmap.md) · [Ordering model](13-interleavings.md)

**What is established?** The [source review](10-headless-rendering.md) identifies
reusable components. The arguments below are conditional on the stated ordering
and ownership rules. The [bounded model](13-interleavings.md) exercises thirteen
ordering cases and three fixed regression sets. The [reverse review](14-design-resolutions.md)
records the failed assumptions and negative tests for each invariant. The
[ten walkthroughs](15-scenario-walkthroughs.md) combine these rules across
components. None of that is a passing native test, a measured resource limit
or a provider qualification. The [M1.1 run](#m11-recording-connection) is
separate native evidence for G1 only.

## Safety arguments and their limits

| Property | Why it follows in the design | What would invalidate the argument |
| --- | --- | --- |
| At most one root per logical operation | The caller saves the reference before execution. Only the winner of `issued → claimed` gets a creation handoff. Queries cannot create work. | Only the disposable CLI knows the reference, insertion on lookup miss or fallback launch on missing content |
| Continuous terminal state | With the same retained definitions, ordered input and protocol deadlines, the same parser produces the same logical state. Binding does not replay bytes. | Paint-driven mode expiry, missing glyph definitions, losing a startup reply or comparing across a resize, focus event or settings change |
| At most one interactive view | The [binding transition](09-state-machines.md) consumes the sole claim. Invalidation precedes reuse. Terminal replies are not a second interactive view. | A second publication path, reentrant commit or a queued callback that looks up the new view instead of checking its own generation |
| No silent retargeting | Compare the staged destination to the original selection, including incarnation, at commit. A failed check cannot choose a sibling or successor. | Checking only exclusivity or resolving the same window number after destruction |
| No missed registered wait | Store the event before notification. Serialize registration with a recheck. An earlier event is found by the recheck; a later one has a registered receiver. | Lost notifications without reconciliation, discarded results, or a runtime unable to process incoming questions while waiting |
| One authorized continuation | Only a current, unconsumed continuation can commit. For `all`, verify the original member set has settled. Order Stop and consumption against that commitment. | Counting notifications or questions, dropping failures, or starting from a second scheduler |
| Old writes stay invalid | A committed bind and a later detach delimit different input intervals. Likewise takeover and handback change recipient authority. Neither operation restores old pending writes. | Checking just the final attached flag or current run ID |

Progress requires a running owner, scheduled dispatchers, bounded resource use
and a responsive peer or a timeout. A timeout limits a caller's wait, not the
life of a process. If the backend cannot provide evidence, return unavailable,
incomplete or unknown as appropriate. Never convert a lack of evidence to success.

## Failure decisions

| Injected failure | Required result | Forbidden result |
| --- | --- | --- |
| Approval denied, source gone or admission over budget | Reject before handoff and release provisional reservations | Launch against a different source or silently evict live content |
| Root created, reader setup fails | Report failed stage, creation evidence and cleanup status; close owned resources | Claim nothing ran or retry automatically |
| Receipt lost, duplicate during execution, then expiry | Return pending or original outcome while retained, unknown after loss | Repeating process creation |
| Destination closes or layout changes during preparation | Abort the matching claim, release staged UI, keep the original terminal and size unless separately closed | Starting a replacement, stealing focus or releasing someone else's claim |
| Resize partially applied or first paint fails after commit | Report the committed binding and size or display error, reconcile or detach the same generation | Pretending an irreversible change was rolled back |
| Exit races attach, close or a slow observer | Fence input; preserve exit and drain evidence or report explicit removal or loss | A writable final view, missing data labeled complete or an orphaned claim |
| Last window closes during launch or detach | Either shutdown rejects admission or the owner survives with local recovery controls | Invisible work with no owner or user close path |
| Worker asks during parent wait, then the parent stops | Resolve the matching wait or retain for an eligible responder; no automatic restart | A recursive model call, treating guidance as approval or silently dropping a blocking request |

## Evidence required to advance

These are acceptance criteria, not a list of available commands. Keep one
fixture identity and log only synthetic test markers, counts and state changes.
Use barriers at the named boundaries instead of sleeps. For each G1–G6 gate
run the corresponding [invariant tests](14-design-resolutions.md) as well as
the baseline cases below. Observe intermediate side effects and destinations,
not just final object counts.

| Gate / responsible component | Required evidence before enabling the capability |
| --- | --- |
| **G1 — ControlCore / Terminal Core** | Follow the [M1.1 handoff](16-architecture-review.md#m11-handoff) and the recording-connection part of the [120 × 40 oracle](10-headless-rendering.md#deterministic-oracle). No `TermControl`, Atlas engine, paint or layout. Include settings reload, both buffer modes, scrolled capture, two ordered replies across readiness, retirement, invalid sizes, repeated initialization and visible startup regression. |
| **G2 — ConPTY / owner lifetime** | Repeat the grid and reply tests with a native process and real pipes. Cover structured argv/cwd/environment, first-byte queries, split UTF-8, a final marker followed by immediate exit, root exit before last client, stalled writes and a drain deadline with a callback still active. Verify no early refund. Without the tray or an agent, reopen the local list after last-window close, explicitly release and verify ordinary shutdown. Measure memory, threads and handles at the [proposed bounds](08-system-architecture.md#resource-policy-for-qualification), over budget, during reflow and after repeated cleanup. |
| **G3 — Presentation / TerminalApp** | Extend [content-transfer and kept-tab tests](../../../src/cascadia/LocalTests_TerminalApp/TabTests.cpp). Verify cold attach while silent, detach, different DPI and size, device loss, last-leaf removal, close at every claim step, simultaneous contenders, IME and stale callback fencing. Check one launch, one binding, unchanged background focus and no mixed group ownership. Run desktop focus cases serially. |
| **G4 — WT Protocol / authorization** | Record an authenticated request, local approval, later separately approved invocation and revocation. Confirm the same access decisions before and after attach through every projection. Test zero windows, conflicting input, lost receipt, removed content, owner restart, disabled capability and old peers. Verify argv/cwd/environment round trip and no private data in diagnostics. Withhold external access until the binding and approval path are reviewed. |
| **G5 — Application adapter** | Run all [interaction scenarios](06-review.md#first-review-can-a-human-and-a-parent-work-with-one-agent) against one cooperating runtime. Record the authoritative recipient, endpoint epoch, safe point, request resolution, continuation count and observed provider receipts. A simulated inbox alone cannot qualify native input ordering. |
| **G6 — Integration owner** | Publish one [versioned profile](07-technical-roadmap.md#m5--qualify-integrations-individually) at a time. Include launch, existing-session attachment, supported and rejected semantics, disconnect, cancellation and teardown. Do not infer compatibility from a successful version probe. |

The [M0 decision](16-architecture-review.md) recommends work toward G1; it is
not evidence for it. M1.1 needs G1; M1 exit additionally needs G2. M2 adds G3;
M3 adds G4. M4 needs G5. M5 needs G6 and G5 only for structured actions. An
unsupported extension stays unavailable; it must not block unrelated internal
experiments or weaken a required gate.

## Review record

Record the [scenario ID and branch](15-scenario-walkthroughs.md) alongside the
gate. Distinguish a clean rejection from a successful supported integration;
for example, rejecting a required tmux operation is correct in S10 but does
not qualify a backend. Record the source revision, Windows and provider versions,
fixture and configuration, observed ordering, expected versus actual evidence,
resource high-water marks where relevant, outcome and reviewer. Record a failed
assumption in the [decision register](06-review.md#decision-register) and revise
the affected contract before broadening the profile. A screenshot is supporting
evidence, not a process count, a grant, a drain acknowledgment or a result.

### M1.1 recording connection

**G1 passed for the internal S1/S2 grid cases.** Windows 11 build 26300,
ARM64 Debug, MSBuild 18.13, TAEF 10.100k. The [cell path](../../../src/cascadia/TerminalControl/ControlCore.cpp#L719)
ran with a [recording connection](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L599),
not a native child process. Source: `a49c5a1a2` plus the following Git blobs:
`ControlCore.cpp` `132e7c01f`, `ControlCore.h` `a63d1cc5b`, `ControlCoreTests.cpp`
`2fc6517ca`, `RenderSettings.cpp` `0f3cd816f`, `RenderSettings.hpp` `4a6e1483b`,
`renderer.cpp` `bbe3d8623`, `renderer.hpp` `c90433492`.

| TAEF suite | Passed / total | Notes |
| --- | --- | --- |
| `Control.Unit.Tests.dll` | 60 / 60 | Eleven headless cases and a separate visible-path regression. Five additional full runs passed 60/60 each. |
| `Terminal.Core.Unit.Tests.dll` | 200 / 200 | Terminal Core regression suite |
| `ConAdapter.Unit.Tests.dll` | 422 / 422 | VT dispatch regression suite |
| `ConParser.Unit.Tests.dll` | 764 / 765 | One [unconditional skip](../../../src/terminal/parser/ut_parser/InputEngineTest.cpp#L555) for GH-4405, no failures |

- One owner start at 120 × 40, `ABxyE` and `ESC[3;9R` before paint. No Atlas
  engine or swap chain. Settings reload and repeated initialization preserved
  cells. Scrolling exposed the distinction between active cursor `(3,2)` and
  visible-relative `(3,4)`; capture uses the active buffer and its own origin.
- Replies stayed ordered through readiness and reentrant input. A replacement
  during handoff initially leaked an old VT notification; the regression now
  verifies no stale notification and correct delivery to the successor. A full
  deferred queue fails the reply stream rather than emitting a truncated batch.
- A [blocked VT observer](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L724)
  saw no early writes, then both ordered replies before it returned. Readiness
  was published on another thread. This does not prove the output reader can
  make progress past a stalled observer or a blocked pipe write.
- **INV-07, protocol:** the initial test exposed a hold surviving disconnect.
  The [clock test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L836)
  now observes `ESC[?2026;1$y` at 99 ms despite repeated set and `ESC[?2026;2$y`
  at 100 ms. Registering a non-painting engine halfway through another interval
  did not extend it. Reset, retirement, late output and replacement released it.
- **INV-07, glyphs:** a late engine initially received no definition despite a
  `U+EF23` cell. The [engine probe](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L914)
  now receives the completed bitmap, dimensions and centering hint, not a
  partial replacement. A failed registration leaves no duplicate subscriber.
  RIS clears the font even for an engine removed and later registered again.
- The [visible control path](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L561)
  waited for nonzero pixels, created Atlas, started at 30 × 20 and resized to
  50 × 20. An initial test timeout was a dispatcher assertion: dispatching
  the resize to the owning queue fixed the test without disabling checks.
  This is not a deployed application launch, first paint or UI attachment.

### M1.2 entry review

**Source review only.** The next isolated test can own a real ConPTY fixture.
Do not admit independent user work yet. Keep these checks separate:

1. **Transport.** Run the [native oracle](10-headless-rendering.md#deterministic-oracle)
   with a fixture that confirms the reply outside the VT stream. Cover both
   immediate and deferred read failure: the [current loop](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L841)
   can break before delivering its previous decoded chunk. A successful
   `WriteInput` return does not acknowledge delivery to the application.
2. **Content boundary.** [TerminalApp](../../../src/cascadia/TerminalApp/TerminalAppLib.vcxproj#L543)
   consumes the [projected control](../../../src/cascadia/TerminalControl/ControlCore.idl#L87),
   not the C++ implementation used by G1. Review a private initialization
   boundary inside TerminalControl before registry integration. Do not cast
   across DLLs, synthesize pixel dimensions or expose a public launch API.
3. **Zero-window recovery.** A same-instance [handoff](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1447)
   can [create a window](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L963)
   even with no surviving page. Independent lifetime must affect **both**
   [quit](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1171) and
   [last-window persistence](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1270):
   otherwise the window count can reach zero with a closing host still in the
   routing list. Order reservation, last release and quit on the owner queue.
   Test opening the registry-backed list with no tray, verify the original
   owner and connection, then close and confirm ordinary shutdown. Neither
   handoff success nor a kept group proves this round trip.
