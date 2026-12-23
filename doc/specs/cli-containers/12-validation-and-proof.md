# M0: verification plan and release gates

[Design decisions](06-review.md) · [Roadmap](07-technical-roadmap.md) · [Ordering model](13-interleavings.md)

**What is established?** The [source review](10-headless-rendering.md) identifies
reusable components. The arguments below are conditional on the stated ordering
and ownership rules. The [bounded model](13-interleavings.md) exercises thirteen
ordering cases and three fixed regression sets. The [reverse review](14-design-resolutions.md)
records the failed assumptions and negative tests for each invariant. The
[ten walkthroughs](15-scenario-walkthroughs.md) combine these rules across
components. None of that is a passing native test, a measured resource limit
or a provider qualification. See the [M1.1 grid tests](#m11-recording-connection)
and the [M1.2a transport tests](#m12a-native-conpty) for the actual native runs.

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
ARM64 Debug, MSBuild 18.13, TAEF 10.100k. The [cell path](../../../src/cascadia/TerminalControl/ControlCore.cpp#L752)
ran with a [recording connection](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L632),
not a native child process. Source: `56abd49b3`.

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
- A [blocked VT observer](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L761)
  saw no early writes, then both ordered replies before it returned. Readiness
  was published on another thread. This does not prove the output reader can
  make progress past a stalled observer or a blocked pipe write.
- **INV-07, protocol:** the initial test exposed a hold surviving disconnect.
  The [clock test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L974)
  now observes `ESC[?2026;1$y` at 99 ms despite repeated set and `ESC[?2026;2$y`
  at 100 ms. Registering a non-painting engine halfway through another interval
  did not extend it. Reset, retirement, late output and replacement released it.
- **INV-07, glyphs:** a late engine initially received no definition despite a
  `U+EF23` cell. The [engine probe](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1052)
  now receives the completed bitmap, dimensions and centering hint, not a
  partial replacement. A failed registration leaves no duplicate subscriber.
  RIS clears the font even for an engine removed and later registered again.
- The [visible control path](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L594)
  waited for nonzero pixels, created Atlas, started at 30 × 20 and resized to
  50 × 20. An initial test timeout was a dispatcher assertion: dispatching
  the resize to the owning queue fixed the test without disabling checks.
  This is not a deployed application launch, first paint or UI attachment.

### M1.2 entry review

**Source review.** Separate the test-owned transport from admission of
independent user work. The latter is still unavailable.

1. **Transport.** Run the [native oracle](10-headless-rendering.md#deterministic-oracle)
   with a fixture that confirms the reply outside the VT stream. Cover both
   immediate and deferred read failure. A successful `WriteInput` return does
   not acknowledge delivery to the application.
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

### M1.2a native ConPTY

**S1/S2 transport evidence, not a G2 pass.** Windows 11 build 26300, ARM64
Debug, MSBuild 18.13, TAEF 10.100k. Source: `56abd49b3` plus these Git blobs:

| Component | Sources |
| --- | --- |
| Launch | `NativeLaunch.h` `7ec91d686`, `ConptyLaunch.h` `9a3f8ebb4`, `ConptyConnection.cpp` `5025e01d2`, `ConptyConnection.h` `e4173245d` |
| Transport | `ConptyInput.h` `22a1c1e1a`, `ConptyOutput.h` `6f008c351`, `ConptyDrain.h` `75f2c0c25` |
| Parser and control | `stateMachine.hpp` `0adf26e8c`, `ControlCore.cpp` `164871391`, `ControlCore.h` `b557db0e0`, `HeadlessVtQueue.h` `f928273a0` |
| Tests | `ControlCoreTests.cpp` `2acc7d466`, `HeadlessConptyClient.cpp` `af09a6014`, `Run-HeadlessConpty.ps1` `a2a8b846d` |

From a native Visual Studio developer PowerShell after restore:

```powershell
.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1 -Repeat 10
& ".\bin\$env:VSCMD_ARG_TGT_ARCH\Debug\UnitTests_Control\te.exe" `
    ".\bin\$env:VSCMD_ARG_TGT_ARCH\Debug\UnitTests_Control\Control.Unit.Tests.dll" /logOutput:Low
```

The [runner](../../../src/cascadia/UnitTests_Control/Run-HeadlessConpty.ps1)
builds the solution targets and stages the matching connection DLL under its
WinRT namespace, OpenConsole, TAEF and a [native console client](../../../src/cascadia/UnitTests_Control/HeadlessConptyClient.cpp)
in a temporary build directory. No package registration, Terminal window,
`TermControl`, Atlas engine or swap chain is required. The eight opt-in tests
are excluded from normal unit runs. All eight passed **10/10 runs each**;
the ordinary Control suite passed **68/68** in each of five runs. Earlier
M1.2a regressions passed 200/200 in Terminal Core, 422/422 in VT Adapter
and 764/765 in VT Parser with the same unconditional GH-4405 skip as G1.
No staged process or directory remained at the post-run check. This is not
a memory or handle budget test.

- **Launch failure:** injected `E_ACCESSDENIED` before process creation.
  The caller received the original HRESULT, `Failed`, `ProcessStarted=false`
  and zero output. The internal `applicationOutputOnly` option keeps localized
  launch and exit notices out of the stream. The ordinary profile retains them.
- **[Native arguments](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1321):**
  the client verified its CRT argv including an empty value, spaces, a tab,
  Unicode, quotes, backslashes, a semicolon and literal `%SystemRoot%`. Both
  the executable path and cwd contained spaces. Clearing the request after
  initialization did not alter the launch. Literal, empty and removed environment
  entries were distinct. Relative paths, scripts, WSL, mixed command strings,
  invalid types, NULs, oversized commands and conflicting or reserved environment
  names failed before root creation. Legacy command expansion still worked.
- **[Fast exit](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1377):**
  a root exited with code 37 before the test requested its process handle.
  The original handle had already been cleared. The creation-time PID matched
  the wait/query-only duplicate; the application failed but transport startup
  succeeded. A second start was rejected. Close released the connection's
  retained handle, not the recorded PID or the test's existing duplicate.
- **[Round trip](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1507):**
  the client checked `WT_SESSION` and a 120 × 40 console despite 80 × 24
  connection defaults. It read
  `ESC[3;9R` from console input, signaled a named event and stayed silent while
  the owner checked `ABxyE` and cursor `(9,3)` (one-based column, row). It then
  read `ESC[4;10R`. The test compared all 64 tagged 4 KiB blocks in order,
  a split UTF-8 character and the final marker `中END-42` exactly once.
  [OpenConsole shutdown](../../../src/host/VtIo.cpp#L242) writes two mode resets
  after the marker. Both must be present in the stream, not in the grid.
- **Root exit first:** the fixture started a second console client. The test
  waited for its duplicate of the root handle to signal, verified exit code
  zero and checked that the original connection was still `Connected`. Only
  then did it release the last client to perform the second query and burst.
  The root handle came from the [private evidence interface](../../../src/cascadia/TerminalConnection/ConptyLaunch.h).
- **[Pipe regression](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1106):**
  split writes by a console client do not guarantee separate reads. A separate
  test forces the UTF-8 split across two overlapped pipe reads. With the old
  order a synchronously broken next read delivered `A` instead of `A中!`.
  Publishing the staged prefix before checking the next read's result now
  gives `A中!` for both immediate and pending disconnects.

#### Backpressure, cancellation and output evidence

- **[Optional VT observer](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1427):**
  the original callback blocked the next read. With a dedicated logical queue,
  the second query, tagged burst and drain completed while the callback was
  still blocked. [Control tests](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L805)
  also checked dispatcher progress, count and byte limits, reentrant ordering,
  the gap flag and suppression of stale deliveries after replacement. This is
  one internal stream per connection, not individual external subscriptions.
- **[Blocked writer](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1193):**
  a 64 KiB write into a 4 KiB duplex pipe remained outstanding after the peer
  read one byte. The reverse-direction query still reached the reader, which
  submitted another reply without waiting for capacity. Retirement cancelled
  the pending I/O, rejected further submissions and joined the writer. Separate
  cases checked UTF-8 ordering, a full 256 KiB budget and a zero-budget write
  timeout. The small pipe is real, not a claim about when OpenConsole stalls.
- **[Output end](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1157):**
  truncated UTF-8, read failure, cancellation and a rejected delivery cannot
  become clean EOF. The [parser test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1263)
  rejects unfinished CSI, OSC and DCS sequences, unissued replies and an
  unverified close. A completed split CSI can drain even if the application
  failed. Only `TransportEof` plus clean parser and reply state yields `Complete`.
- **[Native cancellation](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1487):**
  interrupt a read while the live client is parked. Verify `Cancelled` in the
  transport and the control, then separately wait for the root process.
- **[Native deadline](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1497):**
  hold a real output callback at the marker. A forced stop with zero wait
  budget returned `ERROR_TIMEOUT`, not a disconnect. The transport reported
  `DeadlineExpired`; the core still reported `Pending`. A late write failed.
  Release the callback and join within five seconds: both layers now report
  `DeadlineExpired`, never `Complete`. The owner kept the core, connection and
  callback storage alive throughout. This is a barrier test, not a latency SLA.

Still open: failure injection between root creation and reader readiness,
registration and operation receipts, immutable final records, owner-side
deadline scheduling and quarantine, measured resource limits and no-tray
recovery. `Complete` describes the observed output prefix; it is not a
process result or a sealed production grid.

### M1.2b handoff

**Proposed next test, not implemented.** Exercise the [projected content](../../../src/cascadia/TerminalControl/ControlInteractivity.idl#L14)
owned by [ContentManager](../../../src/cascadia/TerminalApp/ContentManager.cpp#L35), not a
second execution manager. Query a private control interface on `content.Core()`
for cell initialization and drain evidence. Verify this across the actual DLL
boundary before adding any production admission path. A missing interface must
reject before start, not fall back to a measured or hidden view.

1. Reserve lifetime and capacity, then index the new content ID and fresh
   connection GUID under one owner lock. Never call the control or start a
   process while holding that lock. Keep provisional records out of ordinary
   lookup and kept-group restore.
2. On the owner dispatcher, create the grid, start once and reconcile the
   creation evidence with the exact reservation. Test failure before creation,
   after creation and after immediate exit. Preserve the PID if creation won;
   no failure path may launch again.
3. Race explicit close with the final output callback. Remove access first;
   do not refund at `Closed`. Keep resources charged through writer/reader
   join, outstanding observer work and actual release. A deadline must leave
   a quarantined record with no mutable screen exposed as final.
