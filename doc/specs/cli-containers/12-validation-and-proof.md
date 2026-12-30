# M0: verification plan and release gates

[Design decisions](06-review.md) · [Roadmap](07-technical-roadmap.md) · [Ordering model](13-interleavings.md)

**What is established?** The [source review](10-headless-rendering.md) identifies
reusable components. The arguments below are conditional on the stated ordering
and ownership rules. The [bounded model](13-interleavings.md) exercises thirteen
M0 ordering cases, three fixed regression sets and two later shutdown models.
The [reverse review](14-design-resolutions.md)
records the failed assumptions and negative tests for each invariant. The
[ten walkthroughs](15-scenario-walkthroughs.md) combine these rules across
components. None of that is a passing native test, a measured resource limit
or a provider qualification. See the [M1.1 grid tests](#m11-recording-connection),
[M1.2a transport tests](#m12a-native-conpty), [M1.2b owner tests](#m12b-handoff),
[M1.2c portable preview](#m12c-portable-preview), [M1.2d deferred reflow](#m12d-deferred-reflow),
[M1.2e recovery loss](#m12e-local-recovery-loss), [M1.2f managed output](#m12f-managed-output-limits),
[M1.2g DEC pages](#m12g-dec-page-capacity), [M1.2h images](#m12h-decoded-images),
[M1.2i rows](#m12i-variable-row-storage), [B1 binding](#b1-owner-only-binding),
[B2 first frame](#b2-silent-first-frame), [B3 cross-window reattachment](#b3-cross-window-reattachment),
[B4 measured reflow](#b4-measured-reflow), [B5 resize lifecycle](#b5-resize-lifecycle),
[B6 fixed interaction](#b6-fixed-interaction-round-trip), [B7 focus](#b7-focus-and-selection),
[B8 input pad](#b8-hands-on-input-pad) and [B9 background list](#b9-background-list)
for the actual native runs.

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
ARM64 Debug, MSBuild 18.13, TAEF 10.100k. The [cell path](../../../src/cascadia/TerminalControl/ControlCore.cpp#L831)
ran with a [recording connection](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L709),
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
- A [blocked VT observer](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1072)
  saw no early writes, then both ordered replies before it returned. Readiness
  was published on another thread. This does not prove the output reader can
  make progress past a stalled observer or a blocked pipe write.
- **INV-07, protocol:** the initial test exposed a hold surviving disconnect.
  The [clock test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1285)
  now observes `ESC[?2026;1$y` at 99 ms despite repeated set and `ESC[?2026;2$y`
  at 100 ms. Registering a non-painting engine halfway through another interval
  did not extend it. Reset, retirement, late output and replacement released it.
- **INV-07, glyphs:** a late engine initially received no definition despite a
  `U+EF23` cell. The [engine probe](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1363)
  now receives the completed bitmap, dimensions and centering hint, not a
  partial replacement. A failed registration leaves no duplicate subscriber.
  RIS clears the font even for an engine removed and later registered again.
- The [visible control path](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L671)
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
2. **Content boundary.** [TerminalApp](../../../src/cascadia/TerminalApp/TerminalAppLib.vcxproj#L527)
   consumes the [projected control](../../../src/cascadia/TerminalControl/ControlCore.idl#L87),
   not the C++ implementation used by G1. Review a private initialization
   boundary inside TerminalControl before registry integration. Do not cast
   across DLLs, synthesize pixel dimensions or expose a public launch API.
3. **Zero-window recovery.** A same-instance [handoff](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1560)
   can [create a window](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L979)
   even with no surviving page. Independent lifetime must affect **both**
   [quit](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1195) and
   [last-window persistence](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1382):
   otherwise the window count can reach zero with a closing host still in the
   routing list. Order reservation, last release and quit on the owner queue.
   Test opening the registry-backed list with no tray, verify the original
   owner and connection, then close and confirm ordinary shutdown. Neither
   handoff success nor a kept group proves this round trip.

### M1.2a native ConPTY

**S1/S2 transport evidence, not a G2 pass.** Windows 11 build 26300, ARM64
Debug, MSBuild 18.13, TAEF 10.100k. Source: `531f694c6`.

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
- **[Native arguments](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2101):**
  the client verified its CRT argv including an empty value, spaces, a tab,
  Unicode, quotes, backslashes, a semicolon and literal `%SystemRoot%`. Both
  the executable path and cwd contained spaces. Clearing the request after
  initialization did not alter the launch. Literal, empty and removed environment
  entries were distinct. Relative paths, scripts, WSL, mixed command strings,
  invalid types, NULs, oversized commands and conflicting or reserved environment
  names failed before root creation. Legacy command expansion still worked.
- **[Fast exit](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2157):**
  a root exited with code 37 before the test requested its process handle.
  The original handle had already been cleared. The creation-time PID matched
  the wait/query-only duplicate; the application failed but transport startup
  succeeded. A second start was rejected. Close released the connection's
  retained handle, not the recorded PID or the test's existing duplicate.
- **[Round trip](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2290):**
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
- **[Pipe regression](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1417):**
  split writes by a console client do not guarantee separate reads. A separate
  test forces the UTF-8 split across two overlapped pipe reads. With the old
  order a synchronously broken next read delivered `A` instead of `A中!`.
  Publishing the staged prefix before checking the next read's result now
  gives `A中!` for both immediate and pending disconnects.

#### Backpressure, cancellation and output evidence

- **[Optional VT observer](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2209):**
  the original callback blocked the next read. With a dedicated logical queue,
  the second query, tagged burst and drain completed while the callback was
  still blocked. [Control tests](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1116)
  also checked dispatcher progress, count and byte limits, reentrant ordering,
  the gap flag and suppression of stale deliveries after replacement. This is
  one internal stream per connection, not individual external subscriptions.
- **[Blocked writer](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1504):**
  a 64 KiB write into a 4 KiB duplex pipe remained outstanding after the peer
  read one byte. The reverse-direction query still reached the reader, which
  submitted another reply without waiting for capacity. Retirement cancelled
  the pending I/O, rejected further submissions and joined the writer. Separate
  cases checked UTF-8 ordering, a full 256 KiB budget and a zero-budget write
  timeout. The small pipe is real, not a claim about when OpenConsole stalls.
- **[Output end](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1468):**
  truncated UTF-8, read failure, cancellation and a rejected delivery cannot
  become clean EOF. The [parser test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1574)
  rejects unfinished CSI, OSC and DCS sequences, unissued replies and an
  unverified close. A completed split CSI can drain even if the application
  failed. Only `TransportEof` plus clean parser and reply state yields `Complete`.
- **[Native cancellation](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2270):**
  interrupt a read while the live client is parked. Verify `Cancelled` in the
  transport and the control, then separately wait for the root process.
- **[Native deadline](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2280):**
  hold a real output callback at the marker. A forced stop with zero wait
  budget returned `ERROR_TIMEOUT`, not a disconnect. The transport reported
  `DeadlineExpired`; the core still reported `Pending`. A late write failed.
  Release the callback and join within five seconds: both layers now report
  `DeadlineExpired`, never `Complete`. The owner kept the core, connection and
  callback storage alive throughout. This is a barrier test, not a latency SLA.

`Complete` describes the observed output prefix; it is not a process result
or a sealed production grid. Owner behavior is tested separately below.

### M1.2b handoff

**Internal owner experiment, not a G2 pass.** The [projected grid test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2061)
uses the staged control factory, not a cast to a locally linked implementation.
It failed with the old DLL at `QueryInterface`. The new DLL rejects insufficient
history reservations and invalid sizes before resize. Successful initialization
sends one resize, does not start the connection and exposes the same grid and
drain status through the [private interface](../../../src/cascadia/TerminalControl/HeadlessControl.h).

The [isolated suite](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp)
links the production `TerminalAppLib` and activates the control and connection
DLLs. It constructs the [real owner](../../../src/cascadia/TerminalApp/ContentManager.cpp#L290)
on a dedicated dispatcher. No XAML page or package registration is involved.
Run from a restored native Visual Studio developer PowerShell:

```powershell
.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1 -Owner -Repeat 3
.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1 -Owner -ReaderFailure -Repeat 5
.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1 -Owner -Soak
```

**Windows 11 build 26300, ARM64 Debug, MSBuild 18.13, TAEF 10.100k.** All
nine regular owner cases passed in each of three runs. The opt-in reader fault
passed five times and the paired-idle soak passed once. The control-side
fixture passed 9/9 in each of five runs, including the projected grid test.
The Control suite passed 71/71 in three runs. Focused TerminalApp regressions
passed 31/31 (agent completion, transfer, bounded dispatch and resume reports).
Rerunning the existing Core, VT adapter and VT parser binaries yielded 200/200,
422/422 and 764/765 respectively, with the existing GH-4405 skip.
Source: `e669ce81e`.

- **Ordinary content:** the legacy projected core remained findable by ID and
  disappeared on close. It did not create a kept group.
- **Fast exit:** after root exit, lookup by the original session returned
  the same content ID with a complete output prefix. Ordinary lookup, kept
  groups and agent hooks did not claim it. Wrong-thread close and connection
  replacement failed. Holding a borrowed control beyond `Closed` kept the
  reservation alive. Releasing it allowed the count and cell charge to reach zero.
- **Rejection:** invalid dimensions, history overflow, over-budget grids and a
  caller-specified session were rejected. An injected pre-creation failure
  preserved `E_ACCESSDENIED`, published no terminal and refunded after cleanup.
- **Live close:** after the launcher released its references the native client
  acknowledged its CPR, and session lookup found `ABxyE` without a swap chain.
  The first collision check ran too late: constructing and then destroying an
  ordinary control closed the shared connection despite rejecting registration.
  Checking before construction and again at insertion now keeps it connected.
  A raw output callback then blocked through the five-second deadline. Lookup
  stopped immediately. All `120 × (20 + 2 × 40) = 12,000` cells remained charged
  after `DeadlineExpired` and `Closed`, until the callback returned and the
  remaining resources were released.
- **Record limit:** 16 retained sessions remained individually addressable
  after root exit; the 17th was rejected without eviction. All 192,000 charged
  cells and all records were refunded on release. These are logical charges,
  not measured resident memory or recommended product defaults. An earlier
  run raced deletion of the staged client executable. The test now waits for
  the root handles separately; zero charges do not imply that a process exited.

#### Reader setup failure after creation

The [fault fixture](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L643)
loads a [separately built connection DLL](../../../src/cascadia/ut_app/HeadlessContent/ReaderFailure.props).
Only that build waits for the silent probe to exit, then injects
`ERROR_NO_SYSTEM_RESOURCES` immediately before output-thread creation. No
launch setting enables the fault. This exercises the failure boundary, not
actual OS resource exhaustion. Without a reader, OpenConsole can spend up to
[three seconds waiting for DA1](../../../src/host/VtIo.cpp#L213).

The child wrote its own `WT_SESSION` and PID once outside the VT stream.
Both matched the failure receipt. Initially the `StartingReader` assertion
failed, and a normal fast exit did not record `Ready` either. The connection
now records [the stage reached](01-launch.md#internal-creation-evidence) under
the evidence lock. The owner published neither a content ID nor a screen and
refunded all charges after cleanup. A direct connection probe retained
`ProcessStarted`, the original HRESULT, PID and stage across close. It returned
`LaunchFailed`, produced no terminal text and refused a second `Start`. The
separate wait handle showed exit code 37. This does not establish termination
of a live process tree or replay protection for a logical request.

#### Retention and resource samples

- **[Final screen](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1614):**
  the initial read returned `E_PENDING` even after EOF. The sealed copy now
  preserves alternate-buffer identity, cursor, blank rows, forced wraps, a
  combining sequence and a wide continuation. A scrolled main buffer uses its
  active origin. A coherent truncated prefix carries the reason. A cancelled,
  expired or unverified stream cannot supply a screen. Exceeding 8 MiB rejects
  the copy without reclassifying the transport. Late output cannot reseal it.
- **[Expiry](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L439):**
  use a one-second qualification interval instead of the ten-minute default.
  With no manual sweep or explicit close, lookup expired and the owner retired
  the control. A previously obtained snapshot still returned `ABxyE` and held
  all 12,000 charged cells until its final reference was released. Enter, Ctrl+D,
  raw input, clear and reset did not restart or mutate the final managed grid.
- **[Pressure](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L493):**
  a sweep requesting one retirement chose the older of two finalized records.
  A live client was not eligible. A separate [observer test](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L272)
  held a VT observer across finalization and retirement. Drain completed without
  timing out, but refund still waited for the observer to return.

The [stress case](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L522)
ran eight cycles in each of three fresh TAEF hosts. Every cycle admitted eight
512 × 256 grids with 3,584 history rows: `8 × 512 × (3584 + 2 × 256)` equals
the full 16,777,216-cell budget. A ninth request failed without eviction.
Cycles 1–2 wrote a short marker. Cycles 3–8 each wrote 3,840 lines of 511
characters plus CRLF per client and verified `END-42` on the final active row.
All 24 cycles ended with zero charged records and cells.

| Sampling point | Samples | Private MiB | Working set MiB | Handles | Threads |
| --- | ---: | ---: | ---: | ---: | ---: |
| Before stress, after earlier suite tests | 3 | 8.73–8.82 | 34.04–34.09 | 271–273 | 10–11 |
| Sparse, retained | 6 | 24.65–25.89 | 49.94–50.64 | 364–368 | 10–18 |
| Filled, retained | 18 | 82.17–83.48 | 107.11–108.10 | 368–374 | 12–20 |
| After release, cycle 8 only | 3 | 16.89–17.54 | 41.59–42.23 | 283–285 | 20–21 |

#### Matched idle windows

A cold process lacks the activated DLLs and thread pools of a used one. The
[soak](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L530)
therefore kept one manager, dispatcher and TAEF host through 128 cycles
(1,024 launches, 126 cycles with filled history). It sampled idle recovery
**twice**, after cycles 8 and 128, without forcing a trim. All cycles refunded
the full logical charge. For each release after cycle 32, the test compared
private bytes, handles and threads with their respective release maxima from
cycles 17–32. No sample exceeded the regression allowances of 16 MiB, 32
handles or 8 threads above those maxima.

| Sampling point | Private MiB | Working set MiB | Handles | Threads |
| --- | ---: | ---: | ---: | ---: |
| Cold, before first activation | 6.54 | 20.29 | 231 | 9 |
| Filled, retained (range) | 82.79–84.20 | 105.18–106.78 | 361–383 | 19–21 |
| Release 8 | 17.49 | 40.04 | 278 | 22 |
| Release 8 + 120 s | 9.55 | 32.24 | 278 | 20 |
| Release 128 | 17.89 | 40.60 | 294 | 20 |
| Release 128 + 15 s | 9.97 | 32.75 | 294 | 19 |
| Release 128 + 60 s | 9.89 | 32.73 | 294 | 18 |
| Release 128 + 120 s | 8.62 | 32.29 | 260 | 7 |

Immediate post-release counts grew, but after matched waits private memory,
handles and threads were lower in the second sample. The working set was
0.05 MiB higher. Some resources remained above cold baseline. These point
samples cover the **test host**, excluding OpenConsole and the clients. They
are not system peaks, proof of leak freedom or production budgets. Measure
variable payloads, concurrent reflow and the complete process set separately.

### M1.2c entry review

The M1.2b fixture keeps its own dispatcher and process alive. It cannot
establish reachability after the last real window closes. Of the [three
shutdown paths](08-system-architecture.md#three-shutdown-paths-to-qualify-in-m12c),
explicit Quit bypassed the automatic last-window check. The [additional bounded
checks](13-interleavings.md#m12c-handoff-split-the-shutdown-steps) cover 270
automatic and 120 explicit shutdown histories, with ten negative controls.
These are not native executions.

### M1.2c portable preview

**Real host, fixed workload, not general launch approval.** Build from a
restored native Visual Studio developer PowerShell. Use a fresh directory for
UI Automation, not the instance someone is using. No AppX deployment, registry
changes or public IDL are required.

```powershell
$tools = '.\src\cascadia\ut_app\HeadlessContent'
$exe = & "$tools\New-HeadlessPreview.ps1"
& "$tools\Test-HeadlessPreview.ps1" -Executable $exe -WaitForExpiry
Start-Process $exe
```

Omit `-WaitForExpiry` for the shorter recovery and explicit Quit tests.
The [layout builder](../../../src/cascadia/ut_app/HeadlessContent/New-HeadlessPreview.ps1)
stages the Debug host, dependencies, XAML runtime and private settings beside a
[fixed counter](../../../src/cascadia/ut_app/HeadlessContent/HeadlessCounter.cpp).
The two buttons select 900 or 10 one-second iterations, never an arbitrary
command. The [management strip](../../../src/cascadia/TerminalApp/IndependentPreview.h)
reads the parsed first line while running and the immutable screen after clean
drain. Each page enumerates the original owner's available records. Row actions
capture the exact GUID, not a focused pane or list index. The preview skips WT
Protocol registration and page-level WTA discovery. The ordinary shell is not
one of the counters. Do not use this test build as an installed Terminal.

#### Native observations

Windows 11 build 26300, ARM64 Debug. The [owner barrier test](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L710)
first failed to query the private host interface. It now checks wrong-thread
rejection, an obsolete release check after a fresh reservation, admission
freeze, duplicate Quit, cancel, confirmed retirement with an outstanding loan,
and rejection after an idle quit commit. A 250 ms dispatcher tick is armed
only when shutdown is waiting for independent lifetimes. It rechecks the
current window count and ledger, not a cached release result.

The [UIA test](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1)
checks the process path, start time and HWND owner before invoking controls.
An early process lookup could return an empty image path. The test now waits
for the original process to initialize its input loop before checking identity.
Three complete two-counter recovery and Quit runs passed with persisted layout,
`useAnyExisting`, no tray preference and `compatibility.allowHeadless=false`:

- On one run, owner PID 5344 started counters 4976 and 38392. Closing the
  only window left **zero** `CASCADIA_HOSTING_WINDOW_CLASS` windows, including
  hidden ones. The normal process-level handoff window is not a terminal view.
- The brief counter exited while windowless. Starting the same executable again
  handed off and exited. The original owner showed the first session advancing
  from 1 to 14, with the original process still alive. The second row retained
  the original session, PID and `Counter 10` on the final screen. The other
  two runs advanced from 1 to 13 and also retained 10.
- Closing the finished row left the other running. Cancelling Quit preserved
  that counter. Closing its exact row ended the process, then the last window
  closed normally. In a separate owner, confirming Quit ended both a live
  counter and its owner without a manual cleanup step.
- In the separate real-time expiry test, the last window closed before the
  brief counter finished. With no reopening, explicit close or manual sweep,
  owner PID 23440 exited normally 600.8 seconds after the test observed root
  exit. The configured ten-minute interval starts at sealing; the observation
  also includes timer granularity and cleanup. No shortened test clock was used.
- An external sample during one windowless interval covered just the staged
  Terminal, two OpenConsole processes and two native counters. Across 11 samples
  the sum was 30.77–31.67 MiB private, 192.01–192.24 MiB working set, 1,052
  handles and 45 threads. Shared pages may be counted more than once. This is
  not a peak, a per-terminal cost or a whole-system memory budget.

On the final build the owner suite passed 10/10 three times, including the
new barrier. The native connection suite passed 9/9 three times, the isolated
reader failure passed, and the paired-idle 128-cycle soak passed. Control
passed 71/71 and the four focused TerminalApp suites passed 31/31. These are
not full application or release-build regressions.

Source: `7daa7bd52`.

### M1.2d deferred reflow

**S2, DC-03 / INV-10.** The [owner test](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L780)
uses the real projected core and a [native console client](../../../src/cascadia/UnitTests_Control/HeadlessConptyClient.cpp#L72).
The old DLL failed the private resize interface query. The owner now checks
that capability before creation. Run in a native developer PowerShell:

```powershell
.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1 -Owner -Repeat 3
.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1 -Owner -ReflowSoak -SkipBuild
```

The client fills 10,040 primary lines at 1,000 columns with 32 combining
marks per row and a wide glyph, writes a distinct marker and hyperlink label,
then enters the alternate screen. It waits for named events and checks the
actual console window size and a cursor reply at every accepted size. A
successful pipe write alone is not the oracle. The original session returns
to main with the complete marker, combining sequence, wide glyph and label,
then grows again and seals `RESIZED-42` on the original connection.

| Transition | Charged cells after transition | Check |
| --- | ---: | --- |
| 1,000 × 40 plus 10,000 history | 10,080,000 | First alternate is prepaid. |
| Alternate shrinks to 100 columns | 11,048,000 | Peak 11,088,000. Reject another 1,000-column terminal. |
| Replace the promise at 500, then 600 | 16,088,000 | Peak 16,108,000. Reject 700 without changing the 600-column plan. |
| Back to 100, then return to primary | 1,008,000 | Reflow uses prepaid capacity. Only now admit the same second terminal. |
| Second terminal retained | 11,088,000 | Reject growth of the first terminal without eviction. |
| Release second, grow first to 1,000 | 10,080,000 | Verify dimensions on the same native client. |
| Normal retirement or cancellation during the first shrink | 0 | A borrowed grid held the full outstanding charge across close until released. |

The [signal test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1669)
initially admitted input while issuing the signal. Reentrant input and nested
resize now fail busy; a queued CPR follows the signal. Injected signal failure
retains the actual local allocation but prevents a complete final screen.
The [EOF test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1722)
initially returned `S_OK` after transport EOF but before the state event. The
new precheck preserves the original grid. EOF during submission yields no
screen. The [alternate test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1773)
checks cancellation of a pending resize, repeated alternate replacement and
exit/re-entry within one parse batch.

#### Row lifetime and resource measurements

A separate [regression](../../../src/buffer/out/ut_textbuffer/ReflowTests.cpp#L702)
showed that `TextBuffer::ResizeTraditional` released raw storage without
running the old row destructors. Four isolated resizes, each copying one row
and dropping another with a 256 KiB image per row, left 2,097,792 extra
normal-block bytes in the Debug CRT. After [destroying constructed rows](../../../src/buffer/out/textBuffer.cpp#L1061)
before replacing the arena (`667f23a95`), the same test went from 8,185 bytes
to 533,081 with two populated rows and back to 8,185. The retained copy's
pixels were intact. This checks outstanding allocations, not process RSS.

`-ReflowSoak` ran 12 normal and 12 cancelled lifecycles in a single TAEF
host. All 24 released their cell and record charges. The reflow interval runs
from releasing the client to switch buffers until it acknowledges its next
CPR. Its figures below are ranges of per-run sample maxima (48 total samples),
not exact instantaneous peaks or an isolated measurement of the copy itself.

| Test-host sample | Private MiB | Working set MiB | Handles | Threads |
| --- | ---: | ---: | ---: | ---: |
| First shrink pending | 78.62–79.05 | 101.79–103.50 | 280–285 | 10 |
| Return-to-main interval | 84.93–85.36 | 108.12–109.79 | 282–285 | 10 |
| After normal release | 12.75–21.20 | 36.70–45.70 | 272–275 | 9 |
| After cancellation | 38.32–38.99 | 62.81–63.52 | 271–274 | 9 |

Cancellation retained more private memory immediately after release. The
samples do not identify why. Do not attribute that difference to the separate
image regression or equate logical refunds with all process memory returning.

The rebuilt owner suite passed 11/11 in three runs, Control 74/74 in three,
and native ConPTY 9/9 in three. The post-creation reader fault and the
128-cycle paired-idle soak passed. TextBuffer passed 14/14, Terminal Core
200/200, VT adapter 422/422 and parser 764/765 (existing GH-4405 skip).
The four focused TerminalApp suites passed 31/31. In a freshly staged portable
preview, UI Automation recovered the long counter at 13 and the final short
counter at 10, then passed selective close, cancel and confirmed Quit. This
run did not repeat the ten-minute expiry test or attach a view.

Windows 11 build 26300, ARM64 Debug. Source: `214fa6c9c`. The resize
experiment is serialized with close; it is not an asynchronous view resize
protocol, an Attach transaction or evidence of a first frame.

### M1.2e local recovery loss

**S8, DC-09 / INV-11.** The [portable route](08-system-architecture.md#portable-preview-loss-and-repair)
can fail even with a live owner and a working dispatcher. In an interactive
native developer PowerShell, run these tests serially against a fresh layout:

```powershell
$tools = '.\src\cascadia\ut_app\HeadlessContent'
$exe = & "$tools\New-HeadlessPreview.ps1"
& "$tools\Test-HeadlessPreview.ps1" -Executable $exe -Recovery
& "$tools\Test-HeadlessPreview.ps1" -Executable $exe -WaitForExpiry
.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1 -Owner -Repeat 3
```

The [fault](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L160)
takes an exclusive read handle on **only the disposable preview executable**.
Both a fresh file open and a direct attempt to start the launcher must fail
with `ERROR_SHARING_VIOLATION`. Dispose the handle to repair the route.
Before the change, the UI test timed out waiting for the launch buttons to
be disabled. The [admission test](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L994)
also injects route loss between reservation and process handoff: the result is
`ERROR_NOT_READY`, no PID or published content, and a full refund on cleanup.
No new launch is attempted on repair.

The [UIA scenarios](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L188)
passed in three consecutive runs across two layouts. UI Automation checks the
original executable, process start time and HWND owner. The ordinary window
shows the warning and disables both starts while preserving existing Close
actions. The emergency island has neither launch buttons nor a `TermControl`.
It was not the foreground process when sampled after presentation.

| Fault order | Required and observed result |
| --- | --- |
| Last window gone, then deny reopening | A non-activating list exposed the original advancing counter. X minimized it without ending the worker. Restore and close the row while the launcher is still blocked: both counter and owner exited. |
| Deny reopening with two workers, then close the last window | The original long counter kept advancing. The short worker exited and displayed its own `Finished · Counter 10`. Removing the finished row did not close the live one. Repair removed the emergency island. A normal handoff found the same session and PID. |

The [icon tests](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L952)
inject add and version failures into the registration logic. The UIA runs
send the registered `TaskbarCreated` message synchronously to the **owned**
handoff HWND, never a desktop broadcast. These are distinct tests: they do
not restart Explorer, simulate a complete shell outage or prove that the
shell made a registered icon visible.

A separate repeated-loss probe held one live counter across ten consecutive
loss/repair cycles; the same PID and session advanced from 1 to 11. A second
probe took 40-second idle samples after cycles 1, 6 and 12, checking only host
HWND counts rather than querying the XAML tree in the last six. The same
worker survived and a final handoff found it. Private bytes were 29,544,448,
29,593,600 and 29,454,336; threads 29, 26 and 26; handles 669, 678 and 684.
The handle increase is unexplained. Zero remaining host HWNDs do not establish
that every per-island allocation has been released. Keep that question open.

Normal recovery still passed with the targeted shell notification: the live
counter advanced from 1 to 12, the sealed row retained 10, and both cancel
and confirmed Quit worked. The no-window expiry run exited normally 601.3 s
after observed child exit. The owner suite passed 13/13 in three runs; native
ConPTY passed 9/9 in three. The reader fault, 12 reflow loops and 128-cycle
paired-idle soak passed. Focused TerminalApp tests passed 31/31, Control 74/74,
Terminal Core 200/200, TextBuffer 14/14 and VT adapter 422/422. VT parser
passed 764/765 with the existing GH-4405 skip.

Windows 11 build 26300, ARM64 Debug. Source: `56c8bed06`. The probe checks
the image path and handoff target, not all loader dependencies, permissions,
shell availability or dispatcher health. A healthy check is not a guarantee.

### M1.2f recovery resources

Follow up the 40-second samples with two independent probes of the M1.2e
binary. Use a fresh disposable layout for each test series. The [repeatable
soak](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L286)
uses the original process handle and window enumeration during the cycles,
not retained UI Automation elements. The counter must survive 24 outages,
recover under its original session and PID, and exit on explicit close.

```powershell
$tools = '.\src\cascadia\ut_app\HeadlessContent'
$exe = & "$tools\New-HeadlessPreview.ps1"
& "$tools\Test-HeadlessPreview.ps1" -Executable $exe -RecoverySoak
```

| After repair | Handles | Threads | USER | GDI | Private bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| Cycle 4 + 120 s idle | 674 | 29 | 42 | 30 | 28,012,544 |
| Cycle 8 | 689 | 30 | 45 | 30 | 28,504,064 |
| Cycle 16 | 691 | 30 | 45 | 30 | 28,495,872 |
| Cycle 24 | 681 | 21 | 42 | 30 | 28,123,136 |
| Cycle 24 + 120 s idle | 671 | 19 | 40 | 30 | 27,492,352 |

A separate diagnostic run collected aggregate Windows process snapshot
handle types on its own preview only. From baseline to cycle 24 the handle
count rose from 669 to 694, primarily events (172 → 186) and thread handles
(28 → 39). It was flat from cycles 15 through 24; actual thread count was 34
throughout that interval. At 30 seconds idle the count was still 686. At
120 seconds it was 652, including 169 events and 27 thread handles. GDI stayed
at 30. This is consistent with delayed cleanup rather than a permanently lost
handle per island. It does not identify a particular allocation stack or rule
out slower leaks. The script checks aggregate regression allowances, not the
snapshot type distribution. No target pool trim or Explorer restart is needed.

The first run on the rebuilt M1.2f image **failed** the handle tripwire:
657 → 674 after equal 120-second idle windows, one handle over the +16
allowance. USER was 40 → 41, GDI 31 → 31 and private bytes decreased. The
driver now checks handoff and closes the worker normally before reporting a
resource failure. The allowance did not change. A separate 44-cycle diagnostic
on the same rebuilt image recorded these matched samples:

| Cycle + 120 s idle | Handles | Event handles | Thread handles | Threads | USER | GDI |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | 682 | 181 | 36 | 30 | 44 | 30 |
| 24 | 673 | 177 | 36 | 19 | 40 | 30 |
| 44 | 677 | 178 | 38 | 20 | 40 | 30 |

The original session and client survived. The second block of 20 cycles added
one event, two thread handles and one section, not 20 new handles. A fresh
24-cycle run with the same +16 tripwire passed: handles 673 → 671, USER
43 → 39, GDI 31 → 31 and private bytes 28,127,232 → 27,607,040, with normal
handoff and shutdown. The initial failure remains unexplained. These samples
do not establish a per-window leak or justify removing the tripwire.

### M1.2f managed output limits

The [bounded parser](../../../src/terminal/parser/stateMachine.cpp#L1870)
counts a single sequence from the ground state until returning to ground.
It does not count bulk printable runs against an aggregate stream allowance.
The [parser test](../../../src/terminal/parser/ut_parser/OutputEngineTest.cpp#L685)
checks C1 expansion, cancellation, a terminator exactly on the boundary,
fragmented cache release, refusal to flush, and refusal to restart a failed
stream after parser reset. The [control test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1813)
originally remained `Pending` after an oversized OSC. It now exercises OSC,
CSI and DCS as whole strings and 257-unit fragments. Two consecutive valid
sequences and their following query still work. Ordinary, unreserved controls
are not opted in. An [overrun during resize](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1886)
initially lost the quota reason; the handoff now preserves it across EOF.

The [link table](../../../src/buffer/out/textBuffer.cpp#L2975) enforces both
[limits](08-system-architecture.md#managed-output-limits) before publishing an
attribute. The initial control continued replying beyond the link budget;
the legacy split insertion also bypassed charging. [Storage tests](../../../src/buffer/out/ut_textbuffer/ReflowTests.cpp#L743)
cover exact capacity, repeated custom keys, one-time removal refunds, failed
insertion and 65,536 remove/reinsert operations without reassigning a live
numeric ID. [Control tests](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1906)
exercise reflow and [secondary buffers](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L1956).

The [native owner fixture](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1057)
uses real ConPTY writes fragmented at 1,021 bytes. An OSC totaling 65,536
ASCII units, including delimiters, accepts a following 256 KiB printable burst
and seals `AFTER`. With one more unit or 4,097 anonymous links, only `BEFORE`
remains in the live grid, parsing fails with the specific limit, and no final
screen is available. In all three cases the client finishes its writes, exits
zero and the transport reports EOF. A quota failure is not a process exit
or a successful drain. Explicit close returns the charge.

Windows 11 build 26300, ARM64 Debug. Owner passed 14/14, Control 78/78
and native ConPTY 9/9, each in three runs. The reader setup fault, 12 reflow
loops and 128 paired-idle cycles passed. The latter returned all logical
charges after every cycle. TextBuffer passed 16/16, Terminal Core 200/200,
VT adapter 422/422 and parser 765/766 (existing GH-4405 skip). The four
focused TerminalApp suites passed 31/31. Normal UIA recovery found the original
long counter at 13 and the short one at 10. Explicit Quit, recovery close
and recovery repair passed. These results are separate from the handle check.

Source: `c6cc48f69`. The private grid interface changed so that an older
control cannot silently omit mandatory managed limits.

### M1.2g DEC page capacity

[Page storage](08-system-architecture.md#buffer-reservations) belongs to the
terminal, not a view. An uncoupled `CSI 2 SP P` can allocate a 120 × 40 page
while the original page remains visible. The [first control run](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2487)
expected 16,800 cells but observed only the 12,000 initial cells. A separate
[refusal test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2534)
still received a cursor report with a budget one cell short of the operation.

| Action | Observed managed cell charge |
| --- | ---: |
| 120 × 40, history 20, no extra page | 12,000 |
| Visit hidden page 2 twice | 16,800 |
| Alternate resize to 80 × 25 | 22,399 rejected; 22,400 peak; 17,600 settled |
| Return to main, page 2 still 120 × 40 | 10,400 |
| Address page 2 again, preserve `SECOND` | 12,400 peak; 7,600 settled |
| Couple page 2 to the display, save page 1 | 9,600 |
| Visit all six pages, including out-of-range clamping | 17,600 |
| Hard reset (`RIS`) | 5,600 |

At 21,599 cells, a coupled page switch, a rectangular copy between two
background pages and a DCS cursor-state restore each require one more cell.
The first allocation stays charged; the second is refused before allocation.
A 12,399-cell limit also rejects a lazy resize triggered by ordinary text.
The parser cannot process a later `RIS` or query to recover. Raising capacity
does not revive a failed stream. Clean transport EOF cannot mask the failure.

The [native owner fixture](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1114)
retains a finished 512 × 256 terminal with 32,223 history rows, leaving
16,896 cells available. A new 120 × 40 client switches to page 2 and back.
Only its first backing buffer fits. The owner peaks at 16,777,120 cells,
96 below the ceiling. The grid retains `BEFORE`, reports `PageStorageFailed`
and provides no final screen. After explicitly releasing the large terminal,
a **new** client doing the same work reaches `AFTER`, seals a screen and costs
21,600 cells. Both clients finish the trailing 256 KiB, exit zero and reach
transport EOF. Closing the record while holding a grid reference does not
release its charge; dropping the reference permits the ledger to reach zero.

Windows 11 build 26300, ARM64 Debug. Control 80/80, owner 15/15 and native
ConPTY 9/9 each passed three times. The reader setup fault and 12 reflow
loops passed. Terminal Core passed 195/195, TextBuffer 16/16, adapter 422/422
(including ordinary page movement) and parser 765/766 (existing GH-4405 skip).
Focused TerminalApp and settings suites passed 133/133 and 83/83 respectively.
The portable UI recovered the original session and PID at counter 11 and the
finished counter at 10. Explicit Quit and both recovery-loss cases passed.
These tests exercise quota refusal, not injected allocator failures or a
rendered view of an uncoupled page.

Source: `dafd5ecc5`. The private grid IID requires the new page accounting;
no public IDL or profile setting changes.

### M1.2h decoded images

The [Sixel test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2584)
sends six units (`ESC P q ~ ESC \`, spaces for readability) on a 256 × 128
grid. Before the change, the managed and unreserved grids each retained
26,214,400 pixel bytes. The [decoder](../../../src/terminal/adapter/SixelParser.cpp#L696)
also requires 13,107,200 bytes: an indexed pixel occupies **two** bytes. The
first test prediction counted one, expecting 49 rows instead of the observed
17. With the corrected oracle, [16 MiB](08-system-architecture.md#image-storage)
allows 17 complete 204,800-byte rows at a 16,588,800-byte peak. Decoder release
leaves 3,481,600 bytes. The unreserved control still retains all 128 rows.

[Fragmented decoding](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2641)
uses a 10 × 4 grid and separates the DCS introducer, first pixel and terminator:

| Limit in bytes | Result |
| ---: | --- |
| 2,399 | First 2,400-byte allocation refused |
| 18,399 | Full 16,000-byte raster cannot overlap the original allocation |
| 47,999 | Only three 8,000-byte rows can coexist with the raster |
| 48,000 | All rows fit; 32,000 bytes after completion; zero after full erase or reset |

A failed [cell copy](../../../src/buffer/out/ut_textbuffer/ReflowTests.cpp#L799)
originally published an empty image before allocating pixels. A new slice is
now published only after allocation succeeds. Growth at 3,199 bytes keeps the
old offset, width and pixel; 3,200 permits the copy. Partial erase retains the
allocation. [Resize and page tests](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2683)
check both main reflow and traditional alternate resize. At 63,999 bytes an
explicit resize rejects without signaling the client or changing the original
32,000-byte image. A retry at 64,000 succeeds. A failure during a page switch
or deferred reflow instead fences parsing. Transport EOF cannot turn an image
failure into a final screen.

The [native test](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1180)
uses the real owner, projected DLLs and ConPTY. With a 128 × 128 grid the
client writes an oversized image, then another 256 KiB and exits zero. The
transport reaches EOF but the grid reports `ImageStorageFailed` and retains
`BEFORE`, not `AFTER!`. A second experiment keeps six completed 128 × 96
terminals alive. They hold 58,982,400 bytes in total. A seventh identical
image fits the per-terminal limit but only 31 rows fit alongside the existing
images and decoder. Peak: 67,072,000 bytes, 36,864 below 64 MiB. A borrowed
grid keeps its pixels charged after removal. Once it is released, a new client
can complete. Final record, cell and pixel charges all return to zero.

Three independent TAEF hosts measured 13.00–13.18 MiB private before the
image fixture and 27.62–28.00 MiB immediately after cleanup. A zero charge
therefore does **not** imply an immediate return to the original footprint.
The additional experiment repeated the fixture 12 times in one test host
(108 native launches, a new dispatcher and manager per iteration):

```powershell
.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1 -Owner -ImageSoak
```

| TAEF host sample | Private MiB, range | Handles, range |
| --- | ---: | ---: |
| Six retained images | 72.41–72.59 | 333–336 |
| Seventh refused, decoder released | 75.60–75.91 | 344–347 |
| All records, cells and pixel charges released | 10.61–26.84 | 276–277 |

All 12 iterations passed. The first and last post-release samples were 26.56
and 26.82 MiB; iteration nine fell to 10.61 MiB. These are point samples,
not a high-water mark, proof of leak freedom or a measurement of the whole
process tree. The cause of the residual private bytes was not isolated.

Windows 11 build 26300, ARM64 Debug. Control 83/83, owner 16/16 and native
ConPTY 9/9 passed three times each. The reader fault and 12 reflow iterations
passed. Terminal Core passed 195/195, TextBuffer 17/17, VT adapter 422/422 and
parser 765/766 (existing GH-4405 skip). Focused TerminalApp and settings tests
passed 133/133 and 83/83. The portable UI recovered the original counter at
12 and the finished one at 10. Explicit Quit and both recovery-loss cases
passed. The fixed counter does not display images; pixel checks use buffer
inspection, not a rendered frame.

Source: `2f9a48ba6`. The private grid and budget IIDs changed together.
No public protocol or setting opts ordinary terminals in.

### M1.2i variable row storage

Two failing tests showed that the cell ledger alone could not see [row heap
storage](08-system-architecture.md#variable-row-storage). On a 16-column row,
`A` followed by 32 combining marks made one 33-unit glyph and a 48-unit row,
including the remaining blanks. The [text test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2751)
expected 96 bytes but saw zero. Two differently colored cells followed by
default blanks made three runs. The [attribute test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2786)
expected 60 bytes but saw zero. Both tests now reject growth one byte below
the overlap requirement. The failed character write resets its affected row;
failed attribute growth leaves the three original run lengths intact.

- The [offset test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2819)
  accepts 32,767 UTF-16 units in a row. A 32,768-unit row is refused in a single
  write and across fragments. The oversized suffix cannot issue a cursor query.
- The [run test](../../../src/til/ut_til/RunLengthEncodingTests.cpp#L198) covers
  3,648 replacements: every binary five-cell row, every nonempty interval and
  every same-length binary replacement. It compares the guarded and ordinary
  algorithms, verifies requested capacity and injects rejection before growth.
  This is a finite comparison, not a proof for arbitrary run vectors.
- [Buffer tests](../../../src/buffer/out/ut_textbuffer/ReflowTests.cpp#L847)
  cover the exact 240-byte text overlap, run splitting, scratch copies,
  persistent capacity after clearing a cell, reset and destruction. The
  [grid tests](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2849)
  reject main and alternate resize at 227 bytes without signaling the client,
  succeed at 228, retain the combined glyph and account for a hidden DEC page.

The [native owner test](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1261)
uses lower internal limits for exact boundary checks. Each 64-column row holds
192 bytes of character capacity and 60 bytes of attribute capacity. A 504-byte
terminal fills two rows; a third row fails. The client can still write a
further 256 KiB and exit zero. The transport reaches EOF; the grid reports
`RowStorageFailed` and has no final screen. With a 1,007-byte shared limit a
second two-row terminal cannot finish its last attribute array: 948 bytes are
charged, leaving 59 bytes for a 60-byte request. The original record is not
evicted. Releasing both permits a new client to complete. All charges return
to zero. These tests do not fill the default 128 MiB owner limit.

With the default limits the [native reflow fixture](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L780)
held 30,120,060 dynamic row bytes before reflow, peaked at 30,421,320 and
settled at 301,260 after shrinking to 100 columns. All three owner runs and
12 same-host reflow iterations gave these values. Both normal completion and
cancellation released all row charges. These are allocation counts, not
process memory samples. The initial budget pointer grew the aligned ARM64
Debug row header from 160 to 176 bytes. Deriving the offset span length from
the stored column count restored 160 bytes without removing bounds checks.
No throughput or startup timing claim follows from matching the row size.

### M1.2i fixed workload at the record limit

Run the [capacity probe](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L331)
serially in a new disposable layout. At each level close the last ordinary
window, require zero Terminal host windows and wait for the foreground shell's
OpenConsole to leave. Take five samples one second apart. Reopen via normal
handoff and require **every** original GUID and PID and a higher counter value.
At 16, first require the seventeenth attempt to return `ERROR_NOT_ENOUGH_QUOTA`.
Confirm Quit and wait for all original clients and their owner to exit.

```powershell
$tools = '.\src\cascadia\ut_app\HeadlessContent'
$exe = & "$tools\New-HeadlessPreview.ps1"
& "$tools\Test-HeadlessPreview.ps1" -Executable $exe -Capacity
```

All three runs passed on Windows 11 build 26300, ARM64 Debug. Each range covers
15 point samples across three layouts. Sum only the matching layout's Terminal,
OpenConsole processes and fixed counter clients. Working sets can count shared
pages multiple times; use private bytes for the private memory column.

| Counters | Processes | Private MiB | Summed working sets MiB | Handles | Threads |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 3 | 26.16–30.67 | 171.08–177.59 | 926–971 | 39–41 |
| 8 | 17 | 59.12–69.30 | 333.05–345.43 | 2,462–2,553 | 89–91 |
| 16 | 33 | 96.98–113.79 | 518.43–536.54 | 4,210–4,336 | 145–148 |

This measures the record limit at 120 × 40 with 20 history rows, not the
cell, image or row limits simultaneously. It does not measure launch peaks,
active graphics, shell pipelines, agents or long-term idle costs. The
separate recovery test restored the original long counter at 12 and the short
counter at 10. Quit, recovery close and recovery repair passed.

Control 87/87, owner 17/17 and native ConPTY 9/9 passed three times each.
The reader fault, 12 reflow and 12 image iterations passed. TIL passed
279/279, TextBuffer 18/18, Terminal Core 195/195, adapter 422/422 and parser
765/766 (existing GH-4405 skip). Focused TerminalApp and settings suites
passed 133/133 and 83/83.

Source: `ab2f9a636`. The private grid and budget IIDs require row accounting.
Ordinary terminals do not enter the ledger.

### B1 owner-only binding

**Internal feasibility check, not a G2 or G3 pass.** Real owner dispatcher,
projected control, ConPTY and process. Synthetic ordinary-window witnesses,
layout revisions, tab IDs and leaf IDs. No window, `TermControl`, UI insertion,
input grant or painting in these tests. A binding here is an owner record.

The [retention regression](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1485)
first failed after `SweepIndependent(1)` retired the **claimed** record. The
other final record was eligible. With [pin-aware retirement](08-system-architecture.md#owner-only-binding-experiment),
pressure skips the first and retires the second. The owner test clock is
anchored to the real seal time. At 29,999 ms a contender is busy; at 30,000 ms
it acquires a new ticket without a timer tick. Abort and commit of the old
ticket cannot touch it. A fresh claim at 59,999 ms protects the record across
the shortened 60,000 ms retention boundary. The bound record stays visible
past the claim deadline. Detach makes it immediately unavailable; a sweep
releases it without granting another minute.

The [native barrier](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1363)
parks a 120 × 40 client after it reads `ESC[3;9R`. Two destinations contend
on different dispatcher turns. Exercise abort, stale completion, commit,
detach, rebind and stale detach. Check the original content, core, connection,
root handle, `ABxyE`, 12,000-cell peak and zero swap-chain handle. Resume the
same client. Its second query must get `ESC[4;10R`, not a replay. If it exits
during preparation, reject the old commit and require a new claim. If it exits
while bound, resolve that generation read-only. Both paths require exit zero,
`END-42`, rejected late input and cleanup. A [failed parser with no screen](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1261)
cannot acquire a view.

[Invalidation](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1549)
and [layout contention](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1604)
cover changed tab or leaf, a lost witness, an obsolete revision, reused window
number, a foreign owner, duplicate destination IDs, explicit Close, cancelled
and confirmed Quit. Closing a destination with a bound leaf and a pending
candidate retires only the bound leaf. The [840 pin histories](13-interleavings.md#owner-only-bind-experiment-retention-and-stale-tickets)
are separate abstract checks, not additional native races.

Windows 11 build 26300, ARM64 Debug. The owner suite passed 22/22 in three
hosts, native ConPTY 9/9 in two, and the reader setup fault passed. The five
B1 cases separately passed 24 times each in a single TAEF host (120/120).
For the focused run, verify the five test names with `/list` first. In a
staged test directory the native command line must quote the query **after**
`/select:`; quoting the whole argument was interpreted as a file pattern and
ran the entire owner suite instead (22 × 24, 528/528, selection warning).
That broader run is not included in the focused count.

```cmd
te.exe HeadlessContent.Tests.dll /select:"@Name='*::OwnerClaim*' or @Name='*::OwnerBoundExit'" /testMode:Loop /loopTest:24
```

Control passed 87/87, Terminal Core 195/195 and the eight focused TerminalApp
selections 133/133. The portable preview separately recovered the same long
counter at 11 and the finished counter at 10. Quit, both recovery-loss tests
and the 1/8/16-client capacity run passed. These UI tests still exercise the
management list only.

Source: `35cc7b55a`.

### B2 silent first frame

**Isolated feasibility experiment, not G2 or G3.** The only route to this
[cold branch](10-headless-rendering.md#b2-a-same-size-first-presentation) is
compiled into separate test DLLs with [ColdBind.props](../../../src/cascadia/ut_app/HeadlessContent/ColdBind.props).
It is absent from the counter preview and ordinary application. On a restored
native VS developer PowerShell, run the [driver](../../../src/cascadia/ut_app/HeadlessContent/Test-ColdBind.ps1)
from the repository root. Each trial creates a fresh portable path and uses
one ordinary window, an initial shell tab and a second, test-only leaf. No
package registration, global keys or desktop screenshots.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -Repeat 3
& $probe -SkipBuild -Mismatch -Repeat 3
```

The [recording test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L773)
first failed at `IsTrue(core->Initialize(1080, 760, 1.0f))` on a retained
120 × 40 grid. That ordinary call must *still* fail. The separate initializer
rejects a 1-pixel short panel with no engine, then accepts 1080 × 760 using
the mock 9 × 19 font. Check the same `TextBuffer` address, marker, cursor,
one initial resize, one start and no close on detach. No legacy resize on a
later layout notification. Reject duplicate initialization, a first-bind
attempt after detach and a transport already at EOF.

**Native negative controls.** The first instrumented launch failed fast
(`0xc0000409`): the test observation block in the static library was missing
from the DLL export table. Export it at the test DLL link and check with
`dumpbin` before launch. With instrumentation working but ordinary layout
initialization, the original client remained live while the second tab had a
control but no swap chain or submission. The 7.5 s test deadline fired with
`0x800705B4`, before the client's 10 s barrier. Do not count that as a frame.

**First-frame evidence.** The client signals an event only after reading
`ESC[3;9R` from its console. It cannot send the next marker until a different
event. Abort a first candidate before insertion; insert a second inert leaf,
commit, resolve and only then construct the control. Require one managed
`Start`, one grid creation, one initial `Resize` in total, zero control input
and focus acquisitions, and no further connection writes during the barrier.
The [render-thread probe](../../../src/cascadia/ut_app/HeadlessContent/ColdBindFrame.h)
selects only this Atlas instance. Immediately before its first `Present1`:

- Match the five DirectWrite glyph indices at zero-based row 2, columns 4–8
  to `ABxyE` in the run's own face (`0x1F`).
- Read back seven cells of the BGRA swap-chain buffer. Only the middle five
  have non-background pixels (`0x3E`). This checks coverage, not a golden
  bitmap or the compositor's actual scanout.
- Check the Atlas cursor rectangle origin independently of the logical
  cursor. The first text-positive run had an empty rectangle `(0,0)` despite
  logical `(8,2)`. A stricter assertion failed. The host inhibits an unfocused
  cursor by default. Use the existing `CursorVisibility(Shown)` in this test
  **after** commit and restore `Default` before detach, not fake keyboard
  focus or a change to application VT modes. Require `(8,2)` on the first
  submission, not a later blink.

Require `S_OK` from that submission and the XAML panel handle assignment.
The visible `TermControl` automation peer must independently return `ABxyE`
through `TextPattern` before release. Invalidate the binding, detach, remove
only the test tab, and reject the old lookup and detach. Verify the original
PID, process handle, session, content, connection, marker, cursor and 120 × 40
size again, with zero owner HWND and swap-chain handle. Only then release the
client to require `ESC[4;10R`, `END-42`, exit zero and `Complete`. Explicit
Close must separately release the reservation and return records and cells to
zero. A 119-column target instead must report `0x80070018` after commit,
without registering Atlas, submitting a frame or resizing the grid. Require
the same detach, resumed client and cleanup checks.

**Results.** Three fresh same-size runs passed. All three first submissions
were 1080 × 800 (9 × 20 pixels per cell), with `glyphs=1F`, `ink=3E`,
`cursor=8,2`, panel and presentation `S_OK`, and the marker read through
UI Automation. Three more fresh runs passed the explicit 119-column refusal
with no panel or presentation. All six reported `start=1 grid=1 resize=1
input=0 focus=0`, completed `END-42` after detach and closed normally. These
are six separate processes, not six reattachments to one session. The final
instrumented solution build used the x64-hosted ARM64 compiler; the driver
now selects the native host explicitly to avoid switching compiler caches.

**Regression context.** On Windows 11 build 26300, ARM64 Debug, Control
passed 88/88 and owner 22/22 in three runs each. Native ConPTY passed 9/9
twice and the isolated reader failure passed. Terminal Core passed 195/195,
TIL 279/279, TextBuffer 18/18, adapter 422/422 and parser 765/766 (the existing
GH-4405 skip). Focused TerminalApp and settings passed 133/133 and 83/83.
A first settings invocation from the parent Debug directory lost the TAEF
host (`0xc0000409`, 22 cases before timeout). From `UnitTests_SettingsModel`
with its local resources, the same selection passed including those 22 cases.
The ordinary counter preview reopened the same live client at 12 and the
finished counter at 10. Quit and both recovery-loss scenarios passed.

This fixture uses a dedicated `IPaneContent`, not the interactive pane's
command, persistence, transfer or close paths. It does not qualify keyboard,
IME, device loss, cross-window reattach, other DPI or font configurations,
final read-only presentation or rendering cost. The GPU readback itself
changes timing. No throughput or startup comparison is implied.

Source: `35cc7b55a` plus these Git blobs:

| Component | Sources |
| --- | --- |
| Presentation | `ControlCore.cpp` `91fa60572`, `ControlCore.h` `d36ec0095`, `TermControl.cpp` `4ac902bdd`, `TermControl.h` `35dec0280` |
| Host | `TabManagement.cpp` `544ef6e5e`, `TerminalPage.cpp` `2a749e2a7`, `TerminalPage.h` `c67fbd600`, `ColdBindHost.h` `857503667` |
| Test instrumentation | `ConptyConnection.cpp` `7592e93da`, `AtlasEngine.r.cpp` `b7e6ccf3d`, `ColdBindFrame.h` `656b6fad5`, `ColdBindTrace.h` `6dba97023` |
| Fixtures | `ControlCoreTests.cpp` `b3ec32b8b`, `ColdBind.props` `2d85d65e9`, `Test-ColdBind.ps1` `6bc38c01d`, `Test-HeadlessPreview.ps1` `3a55f72a7` |

**G2 remains open.** Arena commits, temporary extraction and reflow storage,
allocator overhead and whole-process pressure need separate qualification.
The [first bind test plan](07-technical-roadmap.md#scope-of-the-first-experiment)
does not enable Attach, general launch or a new public protocol.

### B3 cross-window reattachment

**Isolated Debug experiment, not G2 or G3.** Use the same native developer
shell and [driver](../../../src/cascadia/ut_app/HeadlessContent/Test-ColdBind.ps1)
as B2. `-Repeat` creates independent trials. Within a `-Rebind` trial one
managed client visits two ordinary windows in one process on one dispatcher.
`-Mismatch` applies only to the last destination.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -Rebind -Repeat 3
& $probe -SkipBuild -Rebind -Mismatch -Repeat 3
```

1. Verify B2's first frame in A. Hold a paste request from A without reading
   the OS clipboard. Detach, remove the test tab and verify that neither an
   owner HWND nor a swap-chain handle remains. Only then let the [client](../../../src/cascadia/UnitTests_Control/HeadlessConptyClient.cpp#L280)
   write `NEW42` at row 4, column 6. It must read `ESC[4;10R` and park again
   **before** the host requests window B.
2. Check a different HWND and window number, the same owner, PID, session,
   content and connection, and generations 2 → 4 (detach, then commit).
   [Call the retired control](../../../src/cascadia/ut_app/HeadlessContent/ColdBindHost.h#L342)
   after B's layout. Reject stale HWND, preview, string, raw key, character
   and paste operations. Old detach, close and cursor updates must not affect B.
3. For 120 columns, check both rows on B's **first** Atlas submission. Require
   the cursor at zero-based `(9,3)` and both markers through UI Automation.
   [Close only A](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L588)
   and repeat the UIA read in B before detaching it. At 119 columns require
   `ERROR_BAD_LENGTH` after commit, no panel or submission and explicit detach.
4. In either case, require a distinct final `ESC[5;11R` reply, `END-42`,
   exit zero and complete drain. Explicit Close returns owner charges to zero.

**Negative controls.** Before callback invalidation, the [recording test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L773)
observed one stale idle notification instead of zero. It now also checks a
fresh notification and that A's late swap-chain delivery cannot replace B's
handle. Before the input fixes, the retired string calls reached the writer
(`input=2`). Extending the challenge to raw keys, characters and a delayed
paste reproduced `input=2` even with the string guards. The [paste test](../../../src/cascadia/UnitTests_Control/ControlInteractivityTests.cpp#L132)
independently reproduced acceptance after detach. It requires `RO_E_CLOSED`
after reattachment, connection replacement or close, and successful delivery
for a fresh request.

**Results, Windows 11 build 26300, ARM64 Debug.** Three same-size trials
passed with 1080 × 800 frames, `glyphs=1F ink=3E` and the cursor moving from
`8,2` to `9,3`. Three 119-column refusals passed with `layout=80070018`.
All six reported `start=1 grid=1 resize=1 input=0 focus=0` and completed
cleanup. Control passed 89/89 twice, owner 22/22, native ConPTY 9/9 twice
and the isolated reader failure 1/1. This proves neither interactive input
ownership nor cancellation of writes already submitted. Different-size
reflow, DPI changes, cross-dispatcher moves and general launch remain outside
this experiment.

Source: `606c3af66` plus these Git blobs:

| Component | Sources |
| --- | --- |
| Control | `ControlCore.cpp` `62b722c49`, `ControlCore.h` `e1021017f`, `ControlInteractivity.cpp` `82c0977ad`, `TermControl.cpp` `24b2aa90a`, `TermControl.h` `a4a99885f` |
| Tests | `ControlCoreTests.cpp` `53fc4e247`, `ControlInteractivityTests.cpp` `3c340caa6`, `HeadlessConptyClient.cpp` `2b4c7bce6` |
| Host | `ColdBindHost.h` `f0e7d4c06`, `ColdBindFrame.h` `2ce49a8d8`, `ColdBindTrace.h` `f92bb36c5` |
| Driver | `Test-ColdBind.ps1` `22b4b3d78`, `Test-HeadlessPreview.ps1` `dca639bb4` |

### B4 measured reflow

**Isolated Debug experiment.** `-Reflow` implies `-Rebind`. The [host](../../../src/cascadia/ut_app/HeadlessContent/ColdBindHost.h#L594)
uses the existing private `ResizeGrid` operation on a worker. No ordinary
window or public API opts into this path. Run from the same shell as B2:

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -Reflow
& $probe -SkipBuild -Reflow -Mismatch
```

- While detached, the client writes `NEW42`, then a line of 80 `x` characters,
  five spaces and `WRAP5` on row 6. It parks after reading `ESC[6;90R`.
  The [recording test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L886)
  checks refusal before reflow, budget exhaustion, no presentation during
  signal submission, a deferred reply and the forced wrap on row 6.
- Commit B and [measure its empty leaf](../../../src/cascadia/ut_app/HeadlessContent/ColdBindHost.h#L234).
  The 120 × 40 grid with 20 history lines initially costs 12,000 cells. The
  80 × 25 replacement costs 5,600, overlapping the old 7,200-cell primary
  for a peak of 12,800. Require one start, one grid initialization and two
  resize calls **including** the initial size. No compensating resize.
- Check the [client's console dimensions](../../../src/cascadia/UnitTests_Control/HeadlessConptyClient.cpp#L311)
  and then request a fresh cursor report **without** moving or repainting.
  The client must read `ESC[7;10R`. Require B's first Atlas submission to show
  `ABxyE`, `NEW42` and the wrapped `WRAP5` at zero-based `(5,6)` with the cursor
  on the last glyph `(9,6)`. Read all three through UIA before and after closing A.
- With `-Mismatch`, deliberately supply a 79-column panel **after** the
  80-column handoff. Require `ERROR_BAD_LENGTH`, no panel or frame, and explicit
  detach at 80 × 25. Both paths must finish the original client and release
  the reservation as in B3.

**Why two acknowledgements?** The first native test counted only one response
across the entire size check and cursor query. It failed before B's control
was constructed. [Resizing marks the cursor dirty](../../../src/host/screenInfo.cpp#L1392);
[reading console information](../../../src/server/ApiDispatchers.cpp#L603) can
issue its own [cursor query](../../../src/host/screenInfo.cpp#L1456). Park the
client after the size read and count that optional synchronization separately.
Only then release the explicit query and require exactly one additional reply.

**Results, Windows 11 build 26300, ARM64 Debug.** Three fresh 80 × 25
trials passed. All showed 720 × 500 pixels, `glyphs=1F ink=3E cursor=9,6`
on B's first submission and unchanged text after closing A. Three fresh
79-column refusals passed with `layout=80070018` and no submission. All six
reported `start=1 grid=1 resize=2 input=0 focus=0` and `sync=1`. The trace's
`writes` field compares total writes with the count at the silent barrier:
`5/5` at B's frame and `6/5` after the final, distinct `ESC[5;11R` reply.
Each trial completed `END-42` and released the client. B2 and B3 each passed
one positive and one refusal regression. Control passed 90/90, owner 22/22,
native ConPTY 9/9 and isolated reader failure 1/1.

These tests serialize detach and close after resize. They do not cover losing
B mid-resize, arbitrary window sizes, a different DPI or live user input.
G2 remains open. Source: B3 above with these replacement Git blobs:

| Component | Sources |
| --- | --- |
| Tests | `ControlCoreTests.cpp` `be1e8fa20`, `HeadlessConptyClient.cpp` `1ac69dc1b` |
| Host | `ColdBindHost.h` `28163132f`, `ColdBindFrame.h` `c7c18fe39`, `ColdBindTrace.h` `144063bc3` |
| Driver | `Test-ColdBind.ps1` `ceaa8cdd0`, `Test-HeadlessPreview.ps1` `221ef8571` |

### B5 resize lifecycle

**Isolated Debug experiment.** Use the B2 developer shell. Each `-Lifecycle`
case implies the B4 two-window reflow. `-Repeat` creates fresh sessions; the
six presentations in `Retry` happen **inside** each one.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -Lifecycle Exit -Repeat 3
& $probe -SkipBuild -Lifecycle CloseWindow -Repeat 3
& $probe -SkipBuild -Lifecycle Retry -Repeat 3
```

`CloseWindow` and `Exit` put a bounded stop in the [resize handoff](../../../src/cascadia/TerminalControl/ControlCore.cpp#L918)
after the real signal write, outside the grid lock and before `ResizeGrid`
returns. The [dispatcher](../../../src/cascadia/ut_app/HeadlessContent/ColdBindHost.h#L412)
must stay responsive. Require no view resolution, a busy response to both a
second resize and detach, and no B control, panel or Atlas submission. A
worker timeout is not a passing interruption.

- **CloseWindow.** [Close only B's HWND](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L467).
  After it disappears the test adapter reports explicit window close to the
  owner. Require the committed binding and session lookup to be gone, but the
  process still running and all 5,600 cells still charged. Release the worker;
  its completion must report `RO_E_CLOSED`. Observe process exit and release
  through A. This is not the policy for a failed presentation or lost witness.
- **Exit.** Let the [original client](../../../src/cascadia/UnitTests_Control/HeadlessConptyClient.cpp#L301)
  write `EXIT-42` and exit zero before releasing the worker. Require transport
  EOF and the marker on the live grid, but `DeliveryFailed` and no final screen:
  the resize was unresolved at EOF. [Check the late result](../../../src/cascadia/ut_app/HeadlessContent/ColdBindHost.h#L482),
  detach the committed leaf and close the record once.
- **Retry.** After B's 79-column refusal, explicitly detach generation 4. Claim
  the same client at its actual 80 × 25 size six times. Require generations
  6, 8, 10, 12, 14 and 16, a fresh first frame and all three UIA markers on
  every pass. Each detach must clear the owner HWND, swap chain and renderer.
  One engine in A and six in B must be retired; the refused control gets none.
  No extra launch, resize, client redraw or silent rollback is allowed.

The [owner test](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1689)
retains completed async results through detach and close. It checks invalid
sizes, stale generations, dispatcher affinity, a successful resize and refusal
after finalization. Every lifecycle case waits for actual process and reservation
release and checks zero records, cells, row bytes and image bytes. Those counters
are not a process-wide memory or handle leak test.

**Results, Windows 11 build 26300, ARM64 Debug.** All three cases passed in
three fresh processes each (9/9). The six interrupted runs stopped at one
control, one retired engine and no B presentation. Each retry run kept one
PID and session through six successful 720 × 500 B frames with `glyphs=1F`,
`ink=3E` and `cursor=9,6`. All three finished at binding 16 with one start,
one grid initialization, two resize calls and `engines=7 retired=7`.
B2–B4 passed their six positive and refusal regressions. Control passed 90/90,
owner 23/23 twice, native ConPTY 9/9 and isolated reader failure 1/1.

The window-close adapter and bounded worker stop exist only in the instrumented
host. These tests do not certify arbitrary shutdown timings, a hung transport,
interactive input or general Attach. G2 remains open.

Source: B4 above with these additional or replacement Git blobs:

| Component | Sources |
| --- | --- |
| Owner | `ContentManager.cpp` `5111fcb4d`, `ContentManager.h` `ed86c95fc`, `HeadlessContentTests.cpp` `7dd41ac7d` |
| Instrumentation | `ControlCore.cpp` `1883dc62c`, `ColdBindHost.h` `c58571374`, `ColdBindTrace.h` `2653dd360` |
| Client and drivers | `HeadlessConptyClient.cpp` `3ba6b8da7`, `Run-HeadlessConpty.ps1` `b41431ba6`, `Test-ColdBind.ps1` `100e1086d`, `Test-HeadlessPreview.ps1` `50e7a5bd2` |

### B6 fixed interaction round trip

**Isolated Debug experiment.** `-Interaction` implies two successful views.
Use the B2 shell and driver. The disposable profile sets
`compatibility.input.forceVT` for deterministic key encoding. The [probe](../../../src/cascadia/ut_app/HeadlessContent/ColdBindInteraction.h)
uses fixed control events, not physical keys, global mouse events, arbitrary
text or a shell command. The borrowed control stays out of the tab order and
hit testing. Neither the ordinary preview nor the public protocol gains input.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -Interaction -Repeat 3
& $probe -SkipBuild -Interaction -Reflow -Repeat 3
```

The [client](../../../src/cascadia/UnitTests_Control/HeadlessConptyClient.cpp#L150)
seeds scrollback and enables SGR mouse reporting once, before A. Check each
silent first frame before releasing its input batch. Move the XAML scrollbar
up and back; Shift+wheel must stay local and scroll when enabled by the system.
Return to the bottom before sending the following events. Coordinates below
are one-based; derive physical pixel positions from the destination's font.

| View | Character and arrow | Left press, release and wheel | Client receipt |
| --- | --- | --- | --- |
| A | `a`, Up | Cell (5,3), wheel up | `ACK-A` |
| B | `b`, Down | Cell (6,4), wheel down | `ACK-B` |

The client compares exact bytes across `ReadFile` boundaries before printing
its receipt. It restores the marker cursor and requires a separate cursor
reply. [Read the receipt through UIA](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L454)
before detach. Require A's receipt but not B's on B's first frame. After A
closes, check B's frame again before exercising it. Only five view writes per
batch are allowed. The local scroll, stale control calls and reflow must add
none. Protocol replies are counted separately.

**Negative controls.** The [gesture test](../../../src/cascadia/UnitTests_Control/ControlInteractivityTests.cpp#L1019)
initially found the old pointer press, touchdown and touch anchor still present
after reattachment. It checks a fresh click sequence and that a fractional
wheel movement does not carry over while the actual viewport does. The first
reflow trial failed at the size barrier: B4 expected zero cumulative view
writes, but A had already acknowledged five. Require the count to stay at
five until B's interaction, not reset to zero.

**Results, Windows 11 build 26300, ARM64 Debug.** Three same-size trials and
three 80 × 25 reflow trials passed. Each preserved one PID, one session and
one start. For bindings 2 and 4 the observed view-write counts were 0 at A's
first frame, 5 at A's receipt, 5 before and after closing A, and 10 at B's
receipt and final close. Each run showed both receipts, zero focus acquisitions,
two retired engines and complete drain through `END-42`. Control passed 91/91
twice, owner 23/23, native ConPTY 9/9 twice and isolated reader failure 1/1.
All nine B2–B5 regression cases passed.

These results establish control-to-client delivery for the tested VT mode,
not desktop keyboard routing, pointer hit testing, focus transitions, IME or
arbitrary applications. G2 and G3 remain open.

Source: B5 above with these additional or replacement Git blobs:

| Component | Sources |
| --- | --- |
| Control | `ControlInteractivity.cpp` `6bf2ae1d9`, `TermControl.cpp` `327163549`, `TermControl.h` `cdd5d5543` |
| Tests | `ControlInteractivityTests.cpp` `c846fdf50`, `HeadlessConptyClient.cpp` `5db51e5e2` |
| Host | `ColdBindInteraction.h` `6254c2de4`, `ColdBindHost.h` `a4de945e0` |
| Driver | `Test-ColdBind.ps1` `46fd35402`, `Test-HeadlessPreview.ps1` `3bd7c7f0e` |

### B7 focus and selection

**Isolated Debug experiment.** Run serially on an interactive desktop in the
same developer shell as B2. `-Focus` includes the fixed B6 client, with
focus reporting enabled. No desktop keys, pointer injection, clipboard access
or system input language changes are needed.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -Focus -Repeat 3
& $probe -SkipBuild -Focus -Reflow -Repeat 3
```

For each window, check the silent first frame before explicitly requesting
programmatic focus on the selected test control. The [probe](../../../src/cascadia/ut_app/HeadlessContent/ColdBindFocus.h)
compares the XAML root's focused element, control focus state and current
[TSF provider](../../../src/tsf/Handle.cpp). It requires no active composition.

1. Shift-drag over `ABxyE` on A and `NEW42` or the wrapped `WRAP5` on B
   using the interactivity handlers and measured font. Require exactly that
   text in both the control and UIA's single selected range. Copy-on-select is off.
2. Switch to the original shell tab and verify focus and provider identity.
   Switch back, explicitly focus the borrowed control if needed, verify the
   selection survived and clear it. No input from selection may reach the client.
3. Send the B6 events and pass the fixed text `中文` to the current TSF
   provider's committed-text callback. The native client must read `ESC[I`,
   `ESC[O`, `ESC[I` in order, then the exact B6 bytes and UTF-8 text, before
   printing its receipt. This tests the callback, **not** real IME composition.
4. Detach while focused. Check provider release **before** `Close`, observe
   XAML focus and text services back on the exact original shell control, and
   require a final `ESC[O` before allowing further client output. The next
   window must repeat the full sequence with the same live client.

**Negative controls.** The [recording test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L945)
initially saw only `ESC[I` when detach preceded `LostFocus`. It now requires
one matching loss whether the event was absent, pending or already delivered.
The first UIA trial read the right selection but failed the focus check when
using a button to acknowledge it. While the control is focused the [driver](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L445)
now acknowledges only the observed session, binding and phase via a one-shot
event. This avoids focusing the test button or having to restore focus to
make an assertion pass.

**Results, Windows 11 build 26300, ARM64 Debug.** Three same-size and three
reflow trials passed. Each kept the same PID and session across A and B, read
the expected selection through UIA twice, received eight focus reports and
restored both original shell controls. All finished with `input=20 focus=4`
(two six-write batches plus eight focus reports), `engines=2 retired=2` and
`END-42`. Two additional trials passed after the driver added a bounded wait
for a late-exiting OpenConsole before removing the disposable layout. Control
passed 92/92 twice, owner 23/23, native ConPTY 9/9 twice and isolated reader
failure 1/1. All eleven B2–B6 regressions passed.

This does not validate physical hit testing, live candidate selection or the
OS foreground policy. A separate manual test must compose Chinese text, try
detaching with candidates still open, then commit or cancel and verify no
partial or duplicated text in the next view. G2 and G3 remain open.

Source: B6 above with these additional or replacement Git blobs:

| Component | Sources |
| --- | --- |
| Control and TSF | `ControlCore.cpp` `6a247c672`, `TermControl.cpp` `3ca52a290`, `Handle.h` `909a1920c`, `Handle.cpp` `226fed634`, `Implementation.h` `61b48c7f2` |
| Tests | `ControlCoreTests.cpp` `0e4977e31`, `HeadlessConptyClient.cpp` `9b134b487` |
| Host | `ColdBindFocus.h` `ec7727faf`, `ColdBindHost.h` `15dd7d139`, `ColdBindTrace.h` `f546dc2df`, `ColdBindInteraction.h` `d49f087d5` |
| Driver | `Test-ColdBind.ps1` `9343beb87`, `Test-HeadlessPreview.ps1` `0bf74ff92` |

### B8 hands-on input pad

**Isolated manual test, not a release gate.** Use the [driver](../../../src/cascadia/ut_app/HeadlessContent/Test-ColdBind.ps1)
from a restored native VS developer PowerShell 7. The two modes create
different portable layouts. Never point the automated driver at an existing
manual instance.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -ManualSmoke             # automatic, disposable
$exe = & $probe -SkipBuild -Manual # launch a fresh layout for the operator
```

The [B8 host](../../../src/cascadia/ut_app/HeadlessContent/ColdBindManual.h) is
compiled only into the instrumented modules. The [fixed client](../../../src/cascadia/ut_app/HeadlessContent/ColdBindPad.cpp)
uses `ReadConsoleW` with console line editing and echo. It discards submitted
lines and never interprets commands. The default tab in each window is a
separate static guide, not a shell. The PID in the header is the managed pad,
not a guide process. The client updates the title once per second from a
separate thread, even while blocked on an unfinished line. No GPU readback
is performed for this pad.

The host admits one 88 × 24 pad for 15 minutes and at most two destinations.
Require the same process, session and content, one grid initialization and
only the initial resize. Enable hit testing only after committed layout,
panel assignment and presentation. A failed presentation detaches and allows
a fresh claim. Explicit close of the attached tab, its window or the last
remaining lab window ends this experiment. This last-window rule is specific
to the lab; the counter preview retains its existing recovery policy.

**Manual acceptance, not covered by smoke tests:**

1. Type a distinctive prefix without Enter. Use the system's Chinese IME and
   open candidates. Verify the candidate window follows the pad cursor. Try
   **解绑** while composition is active: no move should be queued.
2. Commit the candidate. Check that it appears once and that the pad remains
   attached until a new click. Detach, watch `T+…s` advance, then choose
   **新窗口继续**. Check the original prefix, text, PID and cursor in B.
3. Start another composition in B, cancel it and check that no provisional
   text is committed. Detach and choose **在此继续** in A. Use Backspace,
   continue the line and press Enter. Verify exactly one new numbered prompt.
4. Drag-select text and scroll through multiple lines. End with **结束实验**.
   Close all lab windows before relaunching the printed executable or removing
   the portable directory. Do not use real credentials or private text.

**Automation.** Only `-ManualSmoke` adds a test action for two fixed `中文`
commits and Enter. [UIA](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L533)
checks the numbered input line in A, B and A again, the advancing detached
clock, unchanged PID and the second prompt. It closes the unused window,
ends the pad and waits for process exit and owner release. Two more fresh
processes test closing the only window while attached and while detached.

**Results, Windows 11 build 26300, ARM64 Debug.** One early run timed out
waiting for fixed input. The driver now waits for the relevant action to be
enabled before invoking it and checks the numbered prompt, not just a substring
that might also appear in the instructions. Three fresh layouts each passed
all three scenarios (9/9). The unfinished line changed from `1  > 中文` to
`1  > 中文中文`, survived the return to A and advanced to `2  >` on Enter.
All 13 B2–B7 regression scenarios passed. Actual keyboard, pointer and IME
candidate behaviour still require the manual check. G2 and G3 remain open.

Source: B7 above with these additional or replacement Git blobs:

| Component | Sources |
| --- | --- |
| Pad and host | `ColdBindPad.cpp` `5d968c53a`, `ColdBindManual.h` `8977edc25`, `ColdBindHost.h` `db14f37da` |
| Instrumentation | `TermControl.cpp` `af21b814f`, `ColdBindTrace.h` `3dbcf7dcf`, `ColdBindFrame.h` `67834bfb5` |
| Driver | `Test-ColdBind.ps1` `80354a380`, `Test-HeadlessPreview.ps1` `242f1dc8c` |

### B9 background list

**Isolated Debug experiment.** The [list](../../../src/cascadia/ut_app/HeadlessContent/ColdBindBackground.h)
uses `ContentManager::IndependentSessions()` in the original process. New
rows start the fixed B8 editor headless. A row captures the session and view
generation at creation. Selecting a row resolves that exact content, not the
last grid created. Two different pads can both have generation 2: callbacks
also capture a unique presentation cookie. No launch command is saved or
replayed. This lab limits itself to three 88 × 24 pads, a 15-minute lifetime
per pad and one active borrowed control across the owner.

Window X in this lab requests [pre-close detach](../../../src/cascadia/TerminalApp/TerminalPage.cpp#L16444)
only for the pad displayed by that window. Check for unresolved composition;
leave the window open on refusal. Otherwise detach the exact binding and
leave only the inert leaf for tab shutdown. Closing the practice tab itself
or confirming **终止** retires that pad. With zero windows the registry retains
the live grids and the controller drops page references. The existing
single-instance route and emergency management surface remain in use.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -BackgroundSmoke -LifetimeOnly -Repeat 3
& $probe -SkipBuild -BackgroundSmoke  # requires a visible desktop
$exe = & $probe -SkipBuild -Background # separate hands-on layout
# After closing all windows, reopen the same owner:
& $exe
```

- **Lifetime only.** Start three pads and check that no view is opened and
  a fourth start is disabled. Bind the oldest pad and read its own PID and
  numbered prompt through UIA. [Close all windows](../../../src/cascadia/ut_app/HeadlessContent/Test-HeadlessPreview.ps1#L750),
  require zero hosting HWNDs and no guide process, then relaunch the same
  executable. Check handoff exit, original owner, all GUIDs, process handles,
  advancing client clocks and no automatic attach. Stop the middle and last
  rows separately; the first must survive. Repeat the windowless interval
  both with no view and after binding the first pad again. Close the final
  record, require normal owner exit, then verify a fresh process starts empty.
  This test does not send input or assert visible presentation.
- **Full round trip.** Require an actual successful post-panel frame before
  sending a fixed `中文` sample. The other pad must still have an empty first
  line. Verify the original unfinished line on return, append a second sample,
  detach explicitly, close, reopen and require `1  > 中文中文` on the same client.
  The manual launcher has no sample action.

**Display constraint.** A remote desktop run returned `DXGI_STATUS_OCCLUDED`
(`0x087A0001`) with successful layout and panel assignment. The manual paths
now [retry a redraw](10-headless-rendering.md#manual-presentation-after-reopening)
on the same engine and report the original and post-panel results separately.
An occluded surface is not proof of visible output. Return to the list if
presentation cannot complete within the lab deadline.

**Results, Windows 11 build 26300, ARM64 Debug.** Three lifetime-only layouts
passed `BackgroundLifetime` and `BackgroundEmpty` (6/6). Each run made three
same-owner handoffs, kept the original PID for every surviving GUID, observed
advancing clocks, and checked the oldest client's identity in the terminal
text provider both before and after removing the other two rows. Control
passed 92/92, owner 23/23, native ConPTY 9/9 and isolated reader failure 1/1.

**Initial run:** the full B9 input run reported `0x087A0001` both on first
submission and after panel assignment. B8 and the B2 first-frame probe also
reported occlusion on that remote desktop. The later [TS3 integration run](#ts3-process-status)
reran the visible cases separately; it did not count lifetime-only results as
rendering evidence. G2 and G3 remain open.

Source: B8 above with these additional or replacement Git blobs:

| Component | Sources |
| --- | --- |
| List and close | `ColdBindBackground.h` `4e1251e2f`, `TerminalPage.cpp` `5e3e02069`, `IndependentPreview.h` `4c2daaaf3` |
| Lab | `ColdBindHost.h` `a22f5887e`, `ColdBindManual.h` `38e1380e8`, `ColdBindPad.cpp` `77da31ed7` |
| Presentation | `ColdBindTrace.h` `3c8fb57b6`, `TermControl.cpp` `852fe3989`, `ControlCore.cpp` `47e01e031`, `AtlasEngine.r.cpp` `42ca86d6a` |
| Driver | `Test-ColdBind.ps1` `7754f1768`, `Test-HeadlessPreview.ps1` `d40f33290` |

### TS3 process status

**Integration, not product admission.** Combined the CLI Containers baseline
`606c3af66` plus the B3–B9 changes with fork main `0239e6344` (pane visibility).
Built ARM64 Debug on Windows 11 build 26300 with the native ARM64 compiler.
Used fresh portable directories only, not an installed Terminal or an active
COM endpoint. See [why the two lookups differ](17-terminal-server.md#ts3-first-change-pane-status).

From native VS developer PowerShell 7, run serially:

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -SessionSmoke -Repeat 3
& $probe -SkipBuild -BackgroundSmoke -LifetimeOnly
& $probe -SkipBuild -BackgroundSmoke -Repeat 3  # requires visible presentation
& $probe -SkipBuild -ManualSmoke -Repeat 2
```

[SessionSmoke](../../../src/cascadia/ut_app/HeadlessContent/ColdBindSessions.h)
uses the real split, visibility, keep and restore paths with fixed counters.
Compare the owner snapshot with the page result before hiding, while hidden,
while retained and after restoring both the group and the hidden leaf. Require
the same session, content, connection and PID, and an advancing counter while
hidden. A separate unbound counter must write its own PID, resolve at the
owner and not resolve as a pane. Close it and check **both** reservation
release and the original root handle before its natural expiry. Mark the
restored tab for Keep Running and close the last window. Only after the
driver verifies **zero hosting HWNDs** may the kept page and registry answer
the last query. Discard the group, require a lookup miss, normal host exit and
no surviving fixture processes. Three fresh layouts passed; the hidden
counters advanced from 1 to 2 on PIDs 59080, 54268 and 10972.

**Initial failure: cancellation during startup.** An earlier version of this test
closed a 15-minute counter immediately after reader setup without waiting for
any application output. All three runs reported a successful lookup but left
an active-layout warning. On inspection, two still had the counter and its
OpenConsole process after reservation release and owner exit. Those runs do
not count. The driver now includes `HeadlessCounter` in its per-layout check
and fails if an automated run leaves processes behind. The successful reruns
prove close **after** the client is running, not arbitrary early cancellation.
[U1](#u1-one-terminal-in-a-split-or-a-tab) tests the startup race separately.
Do not infer process exit from `Ready`, lookup withdrawal, or a zero resource charge.

| ARM64 Debug suite | Merged baseline | With the read-only slice |
| --- | ---: | ---: |
| Control | 92/92 | 92/92 |
| Headless content owner | 23/23 | 24/24 |
| Native ConPTY | 9/9 | 9/9 |
| Isolated reader failure | 1/1 | 1/1 |
| Program status and pane layout policy | 17/17 | 17/17 |
| Pane status source and projection | — | 3/3 |
| Protocol parsing | — | 20/20 |

The [owner tests](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L205)
cover ambiguous ordinary GUIDs, replacement even with a reused GUID, hiding
helpers from the registry, claims, binding generations, retention expiry and
immediate withdrawal. A fast exit returned 37 with a complete drain. Keeping
the snapshot did not pin the record. In `NativeConptyRootExit` the root had
already exited with code 0 while a second client kept the connection live
and the grid unsealed. The [native CLI mocks](../../../src/tools/wtcli/tests/ListenerConnection.Tests.cpp)
verified `pane-status`, one-connection `wait-for` polling and failure on a
missing pane. The classic IDL and process-status JSON encoder are unchanged.

**Portable reruns after extraction:** counter Reopen/Quit 2/2, session probe
3/3, B2–B7 13/13 (including expected mismatch rejection and interrupted resize),
B8 6/6, B9 lifetime-only 2/2, and B9 full round trip plus empty startup 6/6.
The three full B9 runs required a successful frame and verified `中文中文`
after detach and reopening. This is fixed text, not physical keyboard or IME
candidate-window validation. No packaged COM end-to-end test or separate
server process was involved.

| Component | Integration source blobs |
| --- | --- |
| Owner | `ContentManager.cpp` `84b6e7bd1`, `ContentManager.h` `a9ec109a4`, `SessionProcess.h` `d4ee69730`, `ConptyConnection.cpp` `d12c45ba5`, `ConptyConnection.h` `f08b750ae` |
| Adapter | `PaneStatus.h` `103ad7386`, `TerminalPage.Protocol.cpp` `c6df4a8b6`, `WindowEmperor.cpp` `a1352e923`, `TerminalProtocolComServer.cpp` `bdf5d4df3`, `TerminalProtocolComServer.h` `b801742eb` |
| Lab | `TerminalPage.cpp` `8920406bb`, `ColdBindHost.h` `d0f943020`, `ColdBindSessions.h` `41843490e`, `ColdBindBackground.h` `72789b357` |
| Tests | `HeadlessContentTests.cpp` `d78dadbe4`, `ControlCoreTests.cpp` `9262a40cd`, `PaneStatusTests.cpp` `9bf1c84c2`, `TerminalApp.UnitTests.vcxproj` `0deefac9e`, `ListenerConnection.Tests.cpp` `c8221c2c1` |
| Drivers | `Test-ColdBind.ps1` `f8ce5a52a`, `Test-HeadlessPreview.ps1` `e1cf2527c`, `New-HeadlessPreview.ps1` `9b6db29d5`, `Run-HeadlessConpty.ps1` `ed555050a` |

### U1 one terminal in a split or a tab

**Scope:** isolated ARM64 Debug, Windows 11 build 26300. No new `wtcli`
command, package registration, legacy pane endpoint for a borrowed terminal,
or independent server process. The [split adapter](08-system-architecture.md#the-first-shared-split-adapter)
uses the existing B9 launcher and a fixed 88 × 24 pad. Run serially from a
native VS developer PowerShell 7. The split cases need a visible desktop.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -SessionSmoke -CloseAtLaunch -Repeat 3
& $probe -SkipBuild -SessionSmoke
& $probe -SkipBuild -SplitSmoke -Repeat 3
& $probe -SkipBuild -SplitSmoke -Mismatch -Repeat 3
# Optional hands-on layout, not a test target:
$exe = & $probe -SkipBuild -Background -StageOnly
```

**Startup close.** Before the [first-client acknowledgement](01-launch.md#close-during-first-client-connection),
the new no-output-wait variant reproduced a released reservation with the
original root still unsignaled after six seconds (`wait=258`, `0x800705B4`).
The disposable counter was in loader error handling, not its application
loop. The matching OpenConsole remained alive. That run was rejected. The
same check now requires the original root to signal with `0xC000013A`,
not initialization failure, expiry or a missing registry row. The
[separate native test](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp#L2211)
cancels four silent clients immediately after launch without a GUI or first
output delay. There is no new termination fallback or change to the normal
interactive startup protocol.

**Split round trip.** Invoke the real exercise pane's Hide button via UIA.
Require a hidden row, advancing client clock, no sample button and the same
content, leaf, anchor, binding, view and engine counts. Restore requires a
new successful submission from that same engine. Detach while hidden and
require the original guide to reclaim the space. Reattach in a tab, detach,
return to a split beside the original guide, close the window and reopen the
same executable. Require the same pad beside a **different** guide. Close the
managed pane via its real header and verify only that client exits.

One run held PID 81156 and content ID 2 throughout: binding generations
`2 → 2 → 4 → 6 → 8`, one launch and one grid. The second `2` is restoration,
not another attach. The final view showed `中文中文` without Enter. This is a
fixed text-provider check, not acceptance of physical IME composition.

**Promotion and rollback.** Close the last visible guide while the pad is
hidden. The surviving leaf must become visible without a new binding. In a
separate 22-row layout, the inert split was inserted but measured 200 DIPs
high for a 345.6-DIP pad. Require rejection before commit, no leftover header
or control, an intact guide and a still-stoppable background client. The
[owner tests](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp#L1690)
also reject a different anchor, same-GUID replacement, helper or gone anchor,
and close callbacks from a superseded presentation.

**ARM64 Debug qualification.** The 199 distinct TAEF cases passed: Control
92, owner 25, native ConPTY 10, reader failure 1, program status and layout
17, pane status 3, protocol parsing 20, console arguments 11, VT I/O 16 and
legacy pseudoconsole creation 4. The ten native cases ran three times,
including twelve immediate cancellations of silent clients. Repeated runs
are not extra cases. The `wtcli` mock suite passed separately.

The 42 portable scenarios passed: Reopen/Quit 2, startup close 3, post-output
close 1, split round trip 3, promotion 3, rejected placement 3, B2–B7 13,
B8 6, B9 lifetime-only 2 and B9 full round trip with empty restart 6. No
automated fixture directories or clients remained. A separate, unlaunched
hands-on layout does not count as a test. These cases cover fixed clients
on a matching host, not a stalled or mismatched host, process-tree
termination, arbitrary shell adoption or the G2/G3 gates.

| U1 component | Source blobs over TS3 |
| --- | --- |
| First attach | `ConptySession.h` `df8290f02`, `winconpty.cpp` `8d8ee502b`, `ConsoleArguments.cpp` `08b66fe93`, `ConsoleArguments.hpp` `d32374357`, `IoDispatchers.cpp` `aa0199e04`, `ConptyConnection.cpp` `4ec7076e0`, `ConptyConnection.h` `ebc4fa7b6` |
| Owner and adapter | `ContentManager.cpp` `ec6b09346`, `ContentManager.h` `34b99d7d2`, `IndependentPaneContent.h` `6e9f90f3a`, `IndependentSplit.h` `164abb8ff` |
| Tree | `Pane.cpp` `778f2e85b`, `Pane.h` `9c4ff8dc7`, `Tab.cpp` `dbbfe83ca`, `Tab.h` `b59d0715c`, `TabManagement.cpp` `3153faf8e`, `TerminalPage.PaneDrag.cpp` `15775e62a`, `TerminalPage.cpp` `35355090c`, `TerminalPage.h` `c38b4aabf` |
| Lab | `ColdBindBackground.h` `febf5b87e`, `ColdBindHost.h` `f196550f7`, `ColdBindManual.h` `6c2376af3`, `ColdBindPad.cpp` `e06e2965c`, `ColdBindSessions.h` `c244e54dc` |
| Tests | `ConsoleArgumentsTests.cpp` `07809245e`, `ControlCoreTests.cpp` `d5c46a472`, `HeadlessConptyClient.cpp` `b005e7b98`, `Run-HeadlessConpty.ps1` `5fa7ee739`, `HeadlessContentTests.cpp` `0820c8e60`, `Test-ColdBind.ps1` `6e93552e1`, `Test-HeadlessPreview.ps1` `1e4d4b698` |

### U2 real PowerShell session

**Scope:** Windows 11 build 26300, ARM64 Debug, local PowerShell 7.6.11 with
its bundled PSReadLine. Each layout starts with a static guide, not a shell.
The [workload](01-launch.md#separate-fixed-powershell-workload-u2) starts only
on **新建 PowerShell**. It uses the U1 owner, grid, binding and split adapter,
not a second execution manager. The [hands-on directory](README.md#try-the-u5-powershell-sessions)
is never the test target.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -PowerShellSmoke -Repeat 3 # visible desktop, native VS developer PowerShell
```

The [driver](../../../src/cascadia/ut_app/HeadlessContent/ColdBindShellSmoke.ps1)
checks the executable path, parent, creation time and original process handle.
Require the shell's own startup signal **before** any view. In the first
bound control verify `$PID`, `WT_SESSION`, `Workspace` and UTF-8. Neither a
live PID nor the shelf's elapsed timer proves the runspace did work.

1. **PowerShellRoundTrip.** In a split, create a random runspace variable,
   set a counter to 40, change to `nested` and wait. Hide via the real pane
   header. Require no input button and no view on the canvas. Signal the
   client, require its acknowledgement while still hidden and observe 41
   after restore. The first control, grid, binding and renderer must survive.
2. Leave `$u2Text='中文'` in PSReadLine without Enter. Detach, reopen in a
   new tab, verify the unfinished line and complete it there. Close the last
   window while the command waits. After observing zero hosting HWNDs and
   no guide, release the command, require its acknowledgement, verify zero
   HWNDs again, then reopen the same executable. In a split beside a **new**
   guide, ask PowerShell to print the actual variables and directory. Require
   the two Chinese characters, 42, `nested` and the original random value.
   Binding generations are 2 (split and restore), 4 (tab), 6 (new split).
3. Complete the final command and `exit 37`. Check the held process handle
   and UI exit code independently. There must be no Attach or input action.
   Explicitly show the sealed grid, require both the live variable check and
   the last marker at 43, remove the record and check that the text disappears.
4. **PowerShellWindowlessExit.** Repeat, but release that final command only
   after closing all windows again. The shell must exit before reopening.
   The same owner must still provide its original final grid and exit code.
5. **PowerShellStop.** Start two shells without views. Confirm termination
   of the second, then verify the first shell's own identity at its prompt.
   Close that pane through its native header. No affected sibling or live
   test root is acceptable.

The [fixed test steps](../../../src/cascadia/ut_app/HeadlessContent/ColdBindShellView.h)
are compiled into the instrumented host only. They target a focused control
and exact binding generation; the driver passes no command text. Test-only
synchronization events carry no terminal data. The normal DLL rejects the
lab selector. Both builds reject a generic native launch of `pwsh.exe`, and
the instrumented test rejects mixed recipes with caller-provided fields.

**Negative evidence:** the first run preserved Chinese input but .NET wrote
`??` when printing it. The test failed despite the same PID and successful
windowless acknowledgement. After setting UTF-8 on this new console, three
fresh layouts passed all nine shell cases. In one windowless-exit run, owner
11508 retained PowerShell PID 67008 across the first handoff and recovered
its exit result after the second. The full rerun passed the same 199 TAEF
cases, the `wtcli` mock suite and 51 portable scenarios (42 U1 regressions
plus the 9 new shell cases). All automated layouts were reclaimed and no
PowerShell test children remained. The manual U1 and U2 directories were
not used as smoke targets. This does not qualify physical IME input, other
shells, host crash recovery, external input or general launch.

| U2 component | Source blobs over U1 |
| --- | --- |
| Launch | `NativeLaunch.h` `e4ccf8152`, `ConptyConnection.cpp` `dd724f9d9`, `ColdBindPowerShell.h` `2557c2b30` |
| UI and workload | `ColdBindBackground.h` `9ca2bf7a4`, `ColdBindPad.cpp` `d7d20a355`, `ColdBindShellView.h` `d20eef038` |
| Tests | `ControlCoreTests.cpp` `70de644ea`, `ColdBindShellSmoke.ps1` `a5dc51f85`, `Test-ColdBind.ps1` `b56a1047b`, `Test-HeadlessPreview.ps1` `eb13a70e1` |

### U2 multiple guide tabs

The original UI mistook a one-guide fixture assumption for a window-wide
restriction. With two ordinary guide tabs and two unbound sessions the
`PowerShellMultiTab` case reproduced `open=False split=False`. The list and
activation path now share a window readiness check. A new tab is appended,
verified by identity and selected by its current index. Only the selected
tab must be a valid anchor for a split. The strict B2–B7 topology assertions
remain confined to the scripted frame probes.

Reran `Test-ColdBind.ps1 -SkipBuild -PowerShellSmoke` after rebuilding the
instrumented host. Both rows reported `open=True split=True`. Open the second
shell in a third tab, verify its own prompt, reject a second simultaneous
view, detach, then split and close the first shell. Both guide processes must
survive. All four PowerShell cases passed on ARM64 Debug. This follow-up is
separate from the original U2 counts above.

Changed source blobs: `ColdBindBackground.h` `6d05d6eba`, `ColdBindHost.h`
`026b7db9e`, `ColdBindManual.h` `863c8fb49`, `ColdBindShellSmoke.ps1`
`93bc934f6`, `Test-HeadlessPreview.ps1` `91186f1f5`.

### U3 measured PowerShell viewport

**Scope:** native ARM64 Debug, Windows 11 build 26300. Run the U2 command
above in a fresh visible desktop layout. The same fixed launch starts at
88 × 24 with 1,024 lines of scrollback. Only the shell uses the [measured
panel](10-headless-rendering.md#u3-live-viewport-sizing); the B2–B9 destinations
keep their fixed dimensions. The driver resizes only a verified test owner
HWND with `SetWindowPos`, without moving or activating it. No desktop input,
clipboard or changes to monitor settings are involved.

- `HeadlessMeasuredViewport` checks sub-cell panels, superseded and altered
  tickets, wrong-thread submission, quota refusal, one-shot consumption,
  fractional pixels, same-grid redraw, a wrapped cursor reply and ordered
  input including Chinese while the signal is outstanding.
- `HeadlessScaleAndRetirement` supplies scales of 125%, 150%, 200% and 100%
  to the dispatcher and verifies resolved font metrics, cells and one engine.
  Revoke a pending proposal and detach during the unlocked write. Rebinding
  at the new size must not accept an old measurement. These are synthetic
  scale transitions, not a physical multi-monitor test.
- `HeadlessMeasuredResizeFailure` checks EOF and deferred-input overflow.
  Neither can report a complete screen or deliver partial queued input.
  `OwnerBoundResize` also sends an unrelated ticket through the real owner.
- `PowerShellReflow` checks the UIA control rectangle, panel pixels, font
  cells, runtime dimensions and an actual matching Atlas `Present1`. Separate
  probe events make the shell print its own dimensions. In one run PID 36948
  reported 66 × 26, 53 × 21 and 66 × 26. While one signal was parked, three
  subsequent window changes produced just one additional signal. A hidden
  resize kept the original grid; restore fitted 58 × 23. Resizing back with
  `$u2Text='中文'` unfinished preserved cursor column 18. The tab measured
  132 × 28, retained while windowless. On reopen a split measured 66 × 26.
  Require the original random marker before 60 rows of scrollback, a long
  wrapped row ending in Chinese and that marker, the runspace, directory,
  PID and final `exit 37` result. No resize created a replacement terminal.
- `PowerShellResizeClose` holds the live signal, closes the only window and
  reopens it while the worker is still parked. Both actions stay disabled
  until release. Then the same session mounts in a split with a new binding.
  `PowerShellResizeStop` instead closes the pane: the row vanishes before
  release, then cleanup terminates the original process.

The qualification build passed 202 TAEF cases (95 control, 25 owner, 10
native client, one reader failure, 40 application/protocol and 31 host/PTY),
plus all seven PowerShell cases, including the four U2 cases. This does not
qualify other applications or a production resource limit.

| U3 component | Source blobs over the multiple-guide fix |
| --- | --- |
| Owner and layout | `ContentManager.cpp` `38912d877`, `ContentManager.h` `aa34fd6f6`, `IndependentSplit.h` `1d2295768` |
| Core | `ControlCore.cpp` `010ca4097`, `ControlCore.h` `b4b779e3d`, `HeadlessResize.h` `9d77de5c0`, `TermControl.cpp` `2f1f68808`, `TermControl.h` `5beb8702b` |
| Frame | `ColdBindTrace.h` `beaddc2bb`, `AtlasEngine.r.cpp` `080d24260` |
| Shell | `ColdBindBackground.h` `0ce606531`, `ColdBindManual.h` `898abd5de`, `ColdBindPad.cpp` `ee086bfc8`, `ColdBindPowerShell.h` `a7bd49b42`, `ColdBindShellView.h` `e228262bc` |
| Tests | `ControlCoreTests.cpp` `c29a4e7ef`, `ColdBindShellSmoke.ps1` `a0ca53f59`, `HeadlessContentTests.cpp` `c7099defb`, `Test-ColdBind.ps1` `3f7129d8b`, `Test-HeadlessPreview.ps1` `c0147cb9f` |

### U4 native entry and detach

The [foreground case](../../../src/cascadia/ut_app/HeadlessContent/ColdBindForegroundSmoke.ps1)
runs first in `Test-ColdBind.ps1 -PowerShellSmoke`. It uses a new disposable
layout and only the owning process's controls. No global keyboard or pointer
injection, user clipboard, existing shell or installed package is involved.

1. Invoke the visible native **+**, not a synthetic CLI command or the list's
   Start/Show actions. Require exactly one foreground PowerShell with its own
   startup signal, PID, session, directory and prompt. A second foreground
   request must neither take the binding nor start a guide. Open the actual
   tab menu via a smoke-only button and invoke **回到后台**. In particular this
   item must work on the collapsed vertical rail, where other menu items can
   be restricted. The production tab menu has no new action.
2. Hand off `-w 0 split-pane -H` with no command line to the same executable.
   Both ordinary leaves run the fixed guide. Hold a split request after it
   captures the upper leaf; select the lower one via its native header and
   release. The stale request must leave the two original guides, no binding
   and no new process. Neither a different anchor nor a new tab is a fallback.
3. Attach beside the lower guide, hide and restore via the real pane tree,
   then detach via the shell's native header. Attach beside the upper guide.
   Check the recorded anchor, three leaves, same content, fresh binding and
   matching grid at both placements. Close only the shell via its header.
   Both ordinary guides must survive, with two headers and no shell row.

On ARM64 Debug the native compact button opened PID 28408 in owner 63824.
The tab and two successive [selected-leaf placements](03-layout.md#selected-leaf-in-the-powershell-lab)
used binding generations 2, 4 and 6 with content 2. The viewport changed
from 132 × 28 to 66 × 11. Moving to the other 66 × 11 split did not submit
a redundant resize. All eight shell cases passed in each of three fresh
layouts. The U4 matrix passed 202 TAEF cases and 60 portable cases: 24 shell
cases, nine fixed split cases, eight background cases, six manual-pad smoke
cases and 13 frame/interaction/lifecycle probes. No PowerShell child from
those 24 test owners remained. Physical Alt-click and IME composition remain
manual checks. The fixed workload is managed from launch; there is no
retrofit of a live unmanaged console.

An earlier burst run reported five signals instead of four. `SetWindowPos`
had returned before XAML presented its last layout to the control. The driver
now observes the actual final control rectangle **while the first handoff is
still parked**, requires exactly one new signal at that barrier and exactly
one more after release. It does not relax the expected count or sleep to
infer layout completion.

| U4 component | Source blobs over U3 |
| --- | --- |
| Layout | `IndependentPaneContent.h` `41c1d46e5`, `IndependentSplit.h` `89bdfdfa3`, `Pane.h` `68b6a9dba` |
| Native actions | `Tab.PaneChrome.cpp` `91777be78`, `Tab.cpp` `879501b3d`, `Tab.h` `2cdf0c69b`, `TerminalPage.cpp` `7dbfec6f4`, `TerminalPage.h` `7735ef793` |
| Shell | `ColdBindBackground.h` `dc2b2045d`, `ColdBindManual.h` `9b2675a38`, `ColdBindPad.cpp` `d8b9fc609` |
| Tests | `ColdBindShellSmoke.ps1` `060a2fab3`, `ColdBindForegroundSmoke.ps1` `47aa9bdd5`, `Test-ColdBind.ps1` `db38052d3`, `Test-HeadlessPreview.ps1` `f35588e80` |

### TS4a legacy pane directory

The [query service](17-terminal-server.md#ts4a-legacy-pane-directory) is an
in-process seam. The [TAEF tests](../../../src/cascadia/ut_app/PaneStatusTests.cpp)
use value-only readers and no XAML. Exercise missing service versus no pages,
matching identity versus a wrong nonempty identity, multiple pages in order,
a high 64-bit window ID, tab zero versus all tabs, empty output, absent versus
empty variables, per-call membership changes and page exceptions. Verify no
query to filtered pages, no fallback after a failed read, no partial result
and no window metadata access just to poll process status.

The [session fixture](../../../src/cascadia/ut_app/HeadlessContent/ColdBindSessions.h)
uses the same projected-page adapter on an MTA worker as the COM dispatch
path. It supplies only the test page, not a registered COM service. For a
visible split, hidden leaf, kept tab, restored leaf and windowless kept page:

1. Check both tab and pane enumeration, including filtering by the observed
   tab index, the actual owner ID, two terminals and nonzero grid dimensions.
2. Compare the PID and connection state with the original counter. Read its
   last lines and query the empty `last_prompt` result without substituting a
   different pane. Verify a present and a missing pane variable. The restored
   leaf gets its own test value; this is not a claim of variable migration.
3. In the normal run, query a live unbound counter's ID. The directory must
   not return a process, output or variable despite a valid runtime snapshot.
   Keep the early-close variant independent of these extra round trips.
4. After the driver observes zero hosting HWNDs, complete the same reads on
   the kept page before releasing its group and signaling completion.

The ARM64 Debug integration run passed 206 TAEF cases, including seven status
and directory tests. `-SessionSmoke` passed with the counter's original PID
5932, including a hidden increment from 1 to 2, while the independent PID
87124 remained absent from the pane directory. The three `-CloseAtLaunch`
runs passed with `0xC000013A` each time. All 20 portable checks passed:
those four session runs, two counter preview cases, the eight shell cases,
three split cases, two background cases and the silent first-frame probe.
No test layout or PowerShell test child remained.

The native `wtcli` compatibility mocks passed. Compared to U4, only the five
specified COM method bodies changed; the IDLs, method order, JSON projections
and CLI implementation were unchanged. These tests do not activate the
installed package, replace a COM registration, exercise WTA agents or
qualify a separate server process.

| TS4a component | Source blobs over U4 |
| --- | --- |
| Directory and adapter | `PaneDirectory.h` `936d8ecbb`, `PaneStatus.h` `99c39d0ba`, `ProtocolPageSource.h` `f6ba1d1ca`, `TerminalPage.Protocol.cpp` `285b4a1fc` |
| Integration | `TerminalProtocolComServer.cpp` `87a93d887`, `TerminalProtocolComServer.h` `625b25100`, `WindowEmperor.cpp` `508548779` |
| Tests | `ColdBindSessions.h` `c8934ea21`, `PaneStatusTests.cpp` `5267833f9` |

### U5 concurrent shell views

**Scope:** native ARM64 Debug, Windows 11, one isolated PowerShell lab per
run. Use the [manual entry](README.md#try-the-u5-powershell-sessions) or run
`Test-ColdBind.ps1 -PowerShellSmoke` from a native developer shell. The
[concurrency driver](../../../src/cascadia/ut_app/HeadlessContent/ColdBindConcurrentSmoke.ps1)
addresses each test control by owner, HWND and session. It never chooses
the first visible shell when two match. Only fixed smoke input and the
fixture's own processes and windows participate.

- **OwnerBoundPeerSplit.** Start two real, silent clients. Reject the wrong
  tab, a different incarnation of the same window number, a different leaf,
  an anchor detached before commit and a stale generation after reattachment.
  Permit the refreshed split. Reject another binding of the same terminal.
  Close the anchor and require the peer to resolve until explicitly closed.
  Both reservations must be refunded. The initial test caught a valid claim
  returning `ERROR_RETRY`: ordinary registration sequences are zero for
  managed content. Use the verified peer binding generation instead.
- **PowerShellPeerSplit.** Open A in a tab and B in a split beside it. Both
  are at generation 2 but have different callback cookies, controls, content
  IDs, PIDs and shell-generated runspace markers. Park A after resize signal
  submission. Require B's matching Atlas geometry **and** its own console
  acknowledgement before releasing A. Hide and restore A, close the only
  window with two unfinished Chinese inputs, then reopen with B as the root.
  Finish each line in the correct runspace, and check that neither transcript
  contains the other's marker. Detach B via its header without closing A.
  Detach promoted A from the native tab menu. Reopen both, let A exit with
  code 37 and inspect and remove its final grid while B stays connected.
- **PowerShellParallelTabs.** Use the native + three times. Reject a fourth
  record without starting a guide. Switch via **定位**, checking the original
  shell prompt and distinct tab IDs. Terminate an inactive tab and confirm
  the other two keep their bindings. Close and reopen with both unbound.
- **PowerShellParallelWindows.** Open a second window in the same owner.
  A stop confirmation must not appear there or survive a new binding. Check
  the remote rows have no second attachment or detach action. Close the
  first window, verify the other binding did not change, then move A beside
  B. Closing root B must leave the promoted A alive and interactive.

U5 supersedes the U2/U4 **global** single-view assertions, not the limit of
one binding per terminal. The fixed B9 pad still offers one view at a time.
The lab continues to admit at most three records for 15 minutes each. No
existing unmanaged console is converted. Real IME composition, arbitrary
workloads and long-duration multi-renderer capacity remain separate checks.

An early restore run returned to a prompt but never saw the unsubmitted
line. The list was recalculating a split hint even without a background row,
changing the measured panel height. The input fixture could also discard a
click admitted on a matching frame when the next tick observed a redraw.
Avoid that layout change and keep the original identity and focus checks at
delivery. The test still requires the actual Chinese line and cursor column
18; it does not retry input.

The ARM64 Debug build passed 207 TAEF cases (including 26 owner cases) and
the native `wtcli` mocks. All 75 portable cases passed: 11 shell cases in
each of three fresh layouts, four session runs, two counter previews, nine
fixed split cases, eight background cases, six manual-pad smoke cases and
13 frame, interaction and lifecycle probes. No PowerShell child of those
33 test owners remained. In one peer run the two independent clients started
at the same generation and showed a 66 × 23 split each. B acknowledged 56 × 19 while A was still parked. A
separate run moved PID 59792 between two HWNDs of owner 19396 without
changing B's binding or restarting either shell.

| U5 component | Source blobs over TS4a |
| --- | --- |
| Ownership | `ContentManager.cpp` `5442e02af`, `ContentManager.h` `ee768c2e5`, `HeadlessContentTests.cpp` `a6a8867e9` |
| Layout | `IndependentPaneContent.h` `a9af5ef1e`, `IndependentSplit.h` `b640720ad`, `Tab.cpp` `f04f3bcd2`, `TerminalPage.cpp` `9b6a950cd` |
| Transport and control | `ConptyConnection.cpp` `6ecb23b49`, `ConptyConnection.h` `5901565c9`, `ControlCore.cpp` `82aa5cef3`, `ControlCore.h` `7fd209f86`, `TermControl.cpp` `ac52c2a32`, `TermControl.h` `118941f9e` |
| Frame | `AtlasEngine.h` `f2dd91cb5`, `AtlasEngine.r.cpp` `7124096da`, `ColdBindTrace.h` `a8c26ad19` |
| Shell | `ColdBindBackground.h` `68e5175ad`, `ColdBindHost.h` `a470bed5b`, `ColdBindManual.h` `8a70afa04`, `ColdBindPad.cpp` `b048b4c8f`, `ColdBindShellView.h` `058a13b29` |
| Tests | `ColdBindConcurrentSmoke.ps1` `0791ffb55`, `ColdBindForegroundSmoke.ps1` `5f725d833`, `ColdBindShellSmoke.ps1` `2792f843e`, `Test-ColdBind.ps1` `7bb0f9a6c`, `Test-HeadlessPreview.ps1` `1515d91e6` |

### U6 managed workspace

[Current hands-on steps](README.md#try-the-u8-workspace) ·
[Destination rules](03-layout.md#u6-workspace-destinations)

The [driver](../../../src/cascadia/ut_app/HeadlessContent/Test-ColdBind.ps1)
creates a separate portable Debug layout with the fixed U5 PowerShell recipe.
`-Workspace` is manual. Only `-WorkspaceSmoke` has the fixed input buttons
and action barriers. The ordinary U5 and B9 layouts do not opt into U6.
From a restored native ARM64 or x64 VS developer PowerShell 7:

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -WorkspaceSmoke -Repeat 3
& $probe -PowerShellSmoke -SkipBuild # earlier U5 cases, including the guide
```

**Ownership from the first real tab.** [Workspace](../../../src/cascadia/ut_app/HeadlessContent/ColdBindWorkspace.h)
provides a process-free destination and per-view key bindings, not an input
relay. The first application must be a PowerShell 7 child of that isolated
owner with content ID 1, one grid and one launch. Check the active PID and
remaining time in the compact bar, window-specific UIA view, real post-panel
submission, settled grid and `WT_SESSION` reported by the application. There
must be no `ColdBindPad.exe` in the layout. The first new-tab test rejects
non-terminal content, a profile index, session ID, content ID and command text
without dispatching any of them.

The [workspace cases](../../../src/cascadia/ut_app/HeadlessContent/ColdBindWorkspaceSmoke.ps1)
use separate owners and only their exact HWNDs and session IDs:

- `WorkspaceAdmission` holds a new down split between capture and delivery
  and shrinks the unchanged target to about ten rows. Initially this created
  a second background shell before refusing the 60-DIP child (86.4 required).
  The corrected path must stay at `1/3` with one live PowerShell, explain the
  constraint, and next create **number 2**, not 3. A second held request
  changes focus through the real pane header and must not split the new
  selection. Hiding the session drawer clears pending stop confirmation.
- `WorkspaceResume` keeps an unfinished Chinese PSReadLine assignment on
  the first windowless round trip. On the second, the application increments
  to 42 with no HWND. No row action may select the sole session. Check the
  same PID, content, directory and random runspace value with generations
  2 → 4 → 6. Exit 37 must produce a reviewable result. Opening another window
  with only the sealed record must not start a replacement.
- `WorkspaceLayout` exercises a new right neighbor and a lower neighbor of
  that neighbor. Check the actual control rectangles and exact anchors.
  Collapse the list without hiding any view. Reopening with three detached
  records requires a choice. Reattach one below a peer, detach the original
  root, then detach the promoted sibling into the same window's chooser.
- `WorkspaceWindows` distinguishes a managed new tab, a second window and
  another foreground **+**. Check that closing the first does not end the
  other binding. A singleton deliberately left in the background while a
  window remains must not be claimed by a second launcher.

**Observation lifetime.** One early repeat reported a name mismatch without
identifying the view. The added diagnostics did not reproduce a stable name
mismatch in three rounds. A label and its control are separate UIA reads;
a detach can retire the control between them. The final driver validates
names only on the expected settled set, brackets each read with the same
presentation cookie and compares the live UIA element. A wrong name on a
stable view still fails. `WorkspaceAdmission` also retains an observation,
detaches and rebinds the **same** GUID, then explicitly rejects the old
cookie. This does not establish a cause for the earlier unidentified sample.

The keyboard tests call the same `IKeyBindings` object installed on the
focused `TermControl` with fixed chords. They are not physical key presses.
Manual keyboard layouts, IME, monitor switching, general profiles and full
layout recovery remain outside this result. No public startup command,
production session policy or protocol surface is changed.

**ARM64 Debug results.** Normal and instrumented builds succeeded. The
workspace marker, toolbar and observation export were absent from the normal
`TerminalApp.dll`. Seventeen incompatible staging combinations were refused.
The final three fresh layout runs passed all 12 U6 cases. In the singleton
cases PIDs 33256, 31340 and 28692 each survived both rebindings. All three
admission probes rejected an old UIA observation after the presentation
cookie changed from 2 to 3. All 11 earlier U5 PowerShell scenarios passed;
no `pwsh.exe` child remained for those 23 owners. The two-window session
case, three fixed split checks (including rollback) and four B9 cases also
passed, for 31 portable cases total. Another 91 TAEF checks passed (26 owners,
10 native ConPTY, 25 pane services, 20 parsing and ten queue tests). The five
primary modules in the separately staged manual layout matched the tested
binaries.

| U6 component | Source blobs over the TS5c.1 snapshot |
| --- | --- |
| Layout and startup | `IndependentSplit.h` `e9e2f8b52`, `TerminalPage.cpp` `b1be38ac6` |
| Workspace | `ColdBindWorkspace.h` `ad435124f`, `ColdBindBackground.h` `fe1ae5210`, `ColdBindHost.h` `f2b05349e`, `ColdBindManual.h` `ece6e2f07`, `ColdBindShellView.h` `cd2b07ece` |
| Driver and observations | `ColdBindWorkspaceSmoke.ps1` `f15ff09c8`, `ColdBindConcurrentSmoke.ps1` `9bbe09aee`, `Test-ColdBind.ps1` `1288b048f`, `Test-HeadlessPreview.ps1` `4f0ba53f2` |

### U7 whole-window recovery

[Hands-on exercise](README.md#try-the-u8-workspace) ·
[Capture, admission and fallback](03-layout.md#u7-whole-window-recovery)

`-Workspace` includes U7. The same owner must stay alive. This is
reconstruction of GUI objects around live terminals, not a persisted layout,
a console log replay, or recovery from owner failure. The normal build has
no automatic group-restore entry point. The private registry operation and
value model are also tested without any GUI or test-specific connection DLL.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -WorkspaceSmoke -Repeat 3
& $probe -PowerShellSmoke -SkipBuild
& '.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1' -Owner
```

**Below the GUI.** [WorkspaceLayoutValues and OwnerWorkspaceCommit](../../../src/cascadia/ut_app/HeadlessContent/HeadlessContentTests.cpp)
cover malformed postorder trees, duplicate identities, hidden or foreign
focus, invalid and non-finite fractions, bounds, a missing member during
resize, expired claims, duplicate destinations, a different incarnation of
the same window number, revision changes, a stale final member and an
occupied tab. A rejected group cannot advance the first member or window
revision. Replaying an old group cannot withdraw replacement claims. A real
pair commits in one revision, detaches and rebinds; an old close callback
cannot stop the new binding.

**Real UI and ConPTY.** The [workspace smoke driver](../../../src/cascadia/ut_app/HeadlessContent/ColdBindWorkspaceSmoke.ps1)
uses fresh portable layouts and its own HWNDs. Its barriers carry no input
payloads. `WorkspaceAdmission`, `WorkspaceResume` and `WorkspaceWindows`
retain the earlier identity, capacity, focus and window-isolation checks.
The remaining cases exercise the following interleavings:

- `WorkspaceLayout`: resize the vertical divider through the installed
  layout shortcut, choose the upper right pane, enter an unfinished Chinese
  command and collapse the drawer. Close the window with all three live
  shells. Before using any row action in the new window, require the same
  line, actual right/below rectangles and a non-default width share within
  0.012 of the original. Check all three process handles, fresh tab and
  bindings, selected leaf and runspace counter 42. Detach one leaf before
  the next close: this time the chooser must not reconstruct the tree.
- `WorkspaceRestoreTabs`: start a second tab and return to the first with
  one sibling hidden. Reopen twice without revealing the hidden or inactive
  terminals in between. Require the correct tab indices, same PIDs and
  generation 6, but only two engines across three controls for each leaf
  whose middle view never painted. Reveal and activate separately; require
  real measured first frames and focus. The deferred status itself is not a
  presentation receipt.
- `WorkspacePeerExit`: release a held PowerShell only after zero windows.
  Its exit 37 invalidates the group. Require the exact completed result and
  a still-unbound peer that can be opened at generation 4. No replacement
  process may satisfy the test.
- `WorkspaceRetry`: hold delivery, physically shrink the destination to
  220 pixels in the driver's window coordinates, then release. Observe the
  actual geometry refusal, enlarge and explicitly retry. The claim-only
  failure must not consume a binding. Close another destination after both
  visible frames are ready but before either control accepts input. Reopen
  into the chooser with both processes intact and no pending transaction.
- `WorkspaceRollback`: inject a failure in the isolated host after the
  registry committed both bindings and the first control mounted. Require
  a clean chooser, both original processes, and successful manual recovery
  of both at generation 6, without replaying a launch or an input.

**What the checks distinguish.** Publication is not presentation. In the
cancel test, the smoke-only barrier stops after both real frame receipts;
the controls are still excluded from hit testing and keyboard traversal.
The actual drawer height is reserved before measurement. A visible receipt
for one pane cannot stand in for a second pane or a deferred tab. In an early
retry run the driver inspected the old size warning before its UIA request
was consumed. It now waits for that button to disappear, without reinvoking
it. A separate early invocation error did not identify the action. The
driver now invokes the same enabled element it found and includes action,
window and owner in failures, never retrying uncertain input.

**ARM64 Debug result.** Three fresh layouts passed all 24 workspace cases.
The nested tests measured 0.5502 before and after each reopen. For example,
owner 85572 kept PowerShell PIDs 57124, 29344 and 47540, with focus on the
second one. Every round exercised geometry refusal (689 → 220), explicit
retry, cancellation before input, member exit, and a post-publication fault.
The 11 separate U5 shell cases passed. No `pwsh.exe` child remained for
those 35 owners. Another nine portable checks covered the two-window
session surface, fixed splits and rollback, B9 lifetime and B7 focus/reflow,
for 44 portable passes in total. All 224 TAEF executions passed (114 Control, 17 tab status,
28 owner and value tests, 25 pane services, 20 parsing, 10 queue and 10
native ConPTY), as did 33 separate COM callback checks. The normal
`TerminalApp.dll` contained neither the workspace marker nor the test
observation export. All five primary staged manual binaries matched the
qualified build. These checks do not replace long-duration resource tests,
physical keyboard/IME and monitor testing, or the existing release gates.

| U7 component | Source blobs over the U6 snapshot |
| --- | --- |
| Registry | `ContentManager.h` `a191c9353`, `ContentManager.cpp` `466984790` |
| Layout | `WorkspaceLayout.h` `904bedfc1`, `IndependentSplit.h` `fedef5578` |
| Window and presentation | `ColdBindHost.h` `9d537b85f`, `ColdBindBackground.h` `53b39f7b7`, `ColdBindManual.h` `3b60b7f62`, `ColdBindRecovery.h` `ae35ff208` |
| Registry and model tests | `HeadlessContentTests.cpp` `9c10738a0`, `Run-HeadlessConpty.ps1` `c741e6905` |
| Portable evidence | `Test-ColdBind.ps1` `4d4378324`, `Test-HeadlessPreview.ps1` `e3601ac03`, `ColdBindConcurrentSmoke.ps1` `6f4fc6815`, `ColdBindWorkspaceSmoke.ps1` `ccd1132ab` |

### U8 native actions

[Hands-on exercise](README.md#try-the-u8-workspace) ·
[Action routing and placement](03-layout.md#u8-native-actions)

The [native menu cases](../../../src/cascadia/ut_app/HeadlessContent/ColdBindActionsSmoke.ps1)
use a disposable PowerShell layout. They invoke actual menu items through
UI Automation and call `TryKeyChord` on the selected control's installed
bindings. They do not synthesize global input. The smoke-only 35% action is
an ordinary `splitPane` action in that layout's `newTabMenu`. It is absent
from the hands-on layout. The renderer, control and connection continue to
use the existing frame and generation checks.

```powershell
$probe = '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1'
& $probe -WorkspaceSmoke -Repeat 3
& $probe -WorkspaceSmoke -SkipBuild -WorkspaceCycles 6 -PassiveViews
& $probe -WorkspaceSmoke -SkipBuild -WorkspaceCycles 6
& $probe -WorkspaceSmoke -SkipBuild -WorkspaceCycles 12
& $probe -PowerShellSmoke -SkipBuild
$native = '.\src\cascadia\UnitTests_Control\Run-HeadlessConpty.ps1'
& $native -Owner
& $native -SkipBuild -Owner -Soak
```

**Reproduced during development.** The real U7 tab context menu returned
`Split tab` disabled for a selected live PowerShell. Enabling only split
must not turn a borrowed control into ordinary terminal content. During a
leading-child detach, the newly enabled menu check also ran synchronously
while promoting a sibling. A fault in the test control's text-provider
callback mapped to `TermControl.cpp` at the focus read. The retired display
was still in the list but its control was already null. Only query split
readiness at menu opening, skip unbound views in the composition check and
reject missing controls at both observation callbacks. A smoke detach probes
the retired interval before removing the display from the list.

A separate reentry failure left a compact destination reporting zero tabs.
Changing a running `DispatcherQueueTimer` interval does not cancel the old
deadline. A local Windows probe shortened 2,200 ms to 32 ms after 75 ms:
without restarting the timer the next callback took 2,125 ms; with an
explicit stop/start it took 47 ms. Rearm on cadence changes and wake again
after the landing tab is present. Do not extend the presentation deadline.

**Native paths.** `WorkspaceNative` uses the actual context-menu command,
then the configured profile in the new-tab dropdown. Close the selected
split and then a singleton tab through the installed Ctrl+Shift+W binding;
the original peer keeps its process, tab and presentation cookie. The
profile selector is a separate, staged GUID. Scope checks use real action
arguments including the palette's profile name, an out-of-range index,
overrides and foreign content. `WorkspaceReplay` explicitly sends an ordinary
`-w 0 new-tab` with no terminal arguments and requires the fixed guide (not
another managed process). This does not test physically typing in the palette.

`WorkspaceDirections` places a 35% left child, then a pane above it. Check
the actual rectangles, the original anchor, recovered ratios, PID, session,
content ID and fresh binding. `WorkspaceBurst` submits two new-tab chords
in one dispatcher turn. `WorkspaceIsolation` holds an accepted split at one
window while another launches a tab. Close the first and reattach that
original process in the second, without executing the cancelled split.

`WorkspaceChrome` changes the disposable layout from horizontal to expanded
vertical to compact and back. The application can assign a different rail
layout at first launch. Do not assume the staged preference won. The test
uses the page's normal layout-change request and native rail button. It
requires exactly one visible session button, distinct from and not covering
the matching new-tab button. A single reparented button initially made the
client automation subtree inaccessible after a layout switch. Each of the
three surfaces now has its own permanent peer. Opening and closing the list
must not create another terminal or binding. In the compact state the
keyboard dropdown is anchored to the visible rail button, not the hidden
expanded one. Only the smoke driver positions the test tab menu near the top
of its owned control to avoid clipping lower items on small desktops.

**Focus during menu opening.** Waiting for the new menu revision after a
layout change and for delivery of the focus request was insufficient. The
shortcut was handled, the window was foreground, and the menu and delivery
revisions were unchanged, yet XAML reported zero `Opened` and one `Closed`.
Leaving the menu alone for 650 ms reproduced this reliably. The native
opening handler calls `_FocusCurrentTab(true)`. That raises `Tab::Focused`,
which schedules a later focus pass on a retained view. That pass must not
steal focus back from the popup. Guard the opening interval before `IsOpen`
is reliable and defer focus for open tab menus, the palette or suggestions.
A settings reload invalidates the previous flyout's callbacks. On dismissal
recheck the active leaf and binding; do not force focus back to a stale view.
The smoke driver now holds each menu open across several presentation ticks,
requires actual deferred focus attempts in every chrome mode, and then checks
focus after dismissal. It never retries an action on timeout.

**Window retention.** [Cycles](../../../src/cascadia/ut_app/HeadlessContent/ColdBindCycles.ps1)
uses the same three PowerShell processes across repeated complete window
teardown. Require unchanged content, a new tab and cookie, exactly two
binding generations per round trip, and balanced prior Atlas retirement.
At final removal require zero charged records, cells, row bytes and image
bytes. Weak witnesses on old pages, tabs, panes, content, controls and
presentation controllers must expire. A witness is per binding, so three
page witnesses can refer to one physical page. The passive comparison skips
intermediate UIA enumeration: a wait is not a frame receipt. It still checks
all earlier generations, engine counts, live header placements and retired
witnesses on final reentry. Driver collection affects the PowerShell test
process only, never the terminal process.

A six-cycle horizontal run released the page witnesses, but the same check
on a compact vertical rail retained **all 18** page, tab and pane witnesses
across six windows, even though the control and presentation controller
counts were zero. Clearing tab items, disconnecting the tree's data source
or removing only its visual child did not release the pages. A diagnostic
that released the vertical strip itself narrowed the issue. The sidebar
row's `ToolTipService.PlacementTarget` held the entire island root, which
contained the page and therefore the row. [TabStrip](../../../src/cascadia/TerminalApp/TabStrip.cpp)
now clears this attached property when a tab or history row unloads; late
size events cannot reinstall it on an unloaded row. No diagnostic clearing
of tab collections or trees is needed. The test checks a live tab header's
actual placement target and nonempty rectangle before each close, not just
absence of a retained page. History uses the same unloaded handler; the
PowerShell fixture does not enable history discovery.

**ARM64 Debug GUI checks.** All 14 workspace cases passed in each of three
fresh layouts. The original right/down tree kept its 0.5503 measured width
share; the leading-edge case kept 0.3492, with no session replacement. Its
three observed times from invoking the launcher to the compact UIA ready
check were 532, 553 and 527 ms. These include launcher and test polling
latency, not display scan-out or general startup benchmarks. All 12 chrome
checks held their menu open and recorded 40 deferred focus attempts. For
example, horizontal → expanded rail → compact rail → horizontal retained PID
57772 and cookie 1. The 11 U5 shell scenarios also passed, with no `pwsh.exe`
child remaining for any of those 53 owners.

**Matched windowless samples (ARM64 Debug).** In the final 12-cycle run,
owner 32216 kept PowerShell PIDs 9556, 38996 and 49192. Binding generations
went from 2 to 26. All 12 live sidebar placement checks succeeded. At the
last reopen all 36 old binding witnesses had expired in every category.
The group still had three records and 208,428 charged cells. The presentation
controller reported zero ticks during each short zero-window interval and
four in each of the two longer intervals. This is not zero CPU usage: the
owner retention sweep, console I/O and other scheduling are independent.

| After window close and 120 s idle | Private bytes | Working set | Handles | Threads | USER | GDI |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Cycle 4 | 30,588,928 | 164,339,712 | 711 | 17 | 38 | 36 |
| Cycle 12 | 44,797,952 | 178,556,928 | 717 | 19 | 39 | 36 |

**Still open:** the process retained **13.55 MiB** more private memory across
these eight additional round trips. Two separate six-cycle runs also saw
private bytes rise between the first and last short windowless samples:
8.83 MiB with UIA on each window and 8.08 MiB without enumerating the five
intermediate windows. Enumeration by the driver is therefore not required
to reproduce growth. Passing the coarse regression thresholds and releasing
the old GUI objects do **not** prove a stable memory plateau. Separate
window, presentation and graphics allocations before setting a product
budget. No target process trimming was used.

**Separate owner stress.** `OwnerResourceSoak` ran 128 rounds of eight
native clients (1,024 starts, not concurrent PowerShell). Each round charged
16,777,216 cells, refused the ninth allocation, verified completion, then
released all eight records and the cell charges. Peak sampled filled private
bytes were 88,289,280. After the final release and 120 seconds idle the
owner-test process had 9,076,736 private bytes and 263 handles. This test
does not create XAML windows or measure GPU resources.

**Qualification boundary.** Both standard and instrumented ARM64 Debug
builds succeeded. Their compiled `TabStrip.xbf` matched. Only the
instrumented app exposed the observation export and workspace identifiers.
The separate manual layout matched the five qualified binaries and staged
XAML and contained no smoke markers. The final runs covered 226 TAEF
executions (225 including split admission, plus the owner soak), 33 native
COM callback checks, and 65 portable cases (42 workspace, 11 U5, three
cycle runs and nine earlier session/split/lifetime/focus checks). No
PowerShell child remained across the 56 GUI shell owners. The `wtcli`
native mocks passed with unchanged negative output. All 29 invalid staging
combinations were rejected. This is not a packaged E2E, a physical keyboard
or IME test, a user-profile rollout, or a production resource pass.

| U8 component | Source blobs over the U7 snapshot |
| --- | --- |
| Native commands | `WorkspaceActions.h` `b43abdf55`, `AppActionHandlers.cpp` `e632a6232`, `TerminalPage.h` `dfdfc60db`, `TerminalPage.cpp` `e19e1805c` |
| Placement and tab menus | `IndependentPaneContent.h` `e6a8fcec4`, `IndependentSplit.h` `286235b81`, `Tab.cpp` `5b79a2448`, `TabRowControl.h` `0a62613d4` |
| Sidebar lifecycle | `TabStrip.cpp` `7e2a35519`, `TabStrip.h` `748a90957`, `TabStrip.xaml` `cd42f71de` |
| Presentation | `TermControl.cpp` `f2ad29798`, `ColdBindHost.h` `c6b6b0a2f`, `ColdBindManual.h` `2c1d08a83`, `ColdBindWorkspace.h` `022145e22` |
| Action and recovery adapters | `ColdBindActions.h` `74fabe078`, `ColdBindBackground.h` `4e8232207`, `ColdBindRecovery.h` `d1d1d8e91` |
| Owner tests | `HeadlessContentTests.cpp` `f55bf4ddb`, `Run-HeadlessConpty.ps1` `740d58903` |
| Portable driver | `Test-ColdBind.ps1` `7f0eab71b`, `Test-HeadlessPreview.ps1` `10fd1490f`, `ColdBindConcurrentSmoke.ps1` `ef2a4f692` |
| GUI checks | `ColdBindActionsSmoke.ps1` `1adfb74c0`, `ColdBindWorkspaceSmoke.ps1` `92b082755`, `ColdBindCycles.ps1` `542073239` |

### TS4b window and context reads

The [presentation directory](17-terminal-server.md#ts4b-live-hosts-and-context)
distinguishes a live host snapshot from the set of pages that can answer
an explicit pane request. The pure [query tests](../../../src/cascadia/ut_app/PaneStatusTests.cpp)
check activation order and ties, a missing recent page, the absence of a
live window, effective profile metadata, explicit and implicit source
selection, context limits, missing and mismatched identities, membership
and exception diagnostics. No implicit fallback is allowed after an
explicit miss.

`Test-ColdBind.ps1 -SessionSmoke` supplies a one-host or zero-host adapter
for the disposable layout. It executes the real projected page methods on
the same MTA-to-dispatcher path as the five TS4a reads. In the visible,
hidden, kept and restored states, check the live tab count, default profile,
active pane and metadata-only implicit context. Explicit bounded context
must contain the counter's own PID and report kept membership separately
from pane visibility. Reject the independent counter as an explicit pane
source. With zero HWNDs the kept pane must still answer, while the window
list is empty and active pane, profiles and implicit context are unavailable.
The `directory=9` marker rejects a stale instrumented build, and the last
barrier still requires the windowless checks. This is not a test of packaged
COM activation or a WTA end-to-end run.

The ARM64 Debug build passed 211 TAEF cases, including 11 status and
directory tests. All 23 portable reruns passed: the four session cases,
two counter previews, all 11 shell scenarios, three fixed split cases,
two background cases and the silent first-frame probe. All test layouts
were reclaimed and no PowerShell test children remained.

PID 54004 was the original counter in the first of four
successful session runs; the independent client PID 31496 was not a pane.
The three startup-close repeats ended with `0xC000013A`. The native `wtcli`
compatibility mocks passed. Compared to U5, the four adapted COM method
bodies changed without a change to the method order, IDLs, JSON projection
helpers or CLI implementation.

| TS4b component | Source blobs over U5 |
| --- | --- |
| Directory and adapters | `PaneDirectory.h` `c2c80907e`, `ProtocolPageSource.h` `9266fccbc`, `ProtocolWindowSource.h` `65078e232` |
| Integration | `TerminalProtocolComServer.cpp` `226c21e20`, `WindowEmperor.cpp` `1f276875a` |
| Tests | `ColdBindSessions.h` `dc230a340`, `PaneStatusTests.cpp` `20c43b097`, `Test-HeadlessPreview.ps1` `291cc92f3` |

### TS4c pane commands

The [command service](17-terminal-server.md#ts4c-pane-commands) uses typed
requests with separate live-host and protocol-page selection. Six additional
[TAEF cases](../../../src/cascadia/ut_app/PaneStatusTests.cpp) exercise
validation and empty input, exact and recent window selection, 64-bit IDs,
changed destinations, native resume receipts, split and focus ordering,
kept-only writes, deletion, and failures without retry. The native variants
use recording targets, not real agent providers.

In `Test-ColdBind.ps1 -SessionSmoke`, the [worker](../../../src/cascadia/ut_app/HeadlessContent/ColdBindSessions.h)
uses the real projected methods through the same adapter as COM. It creates
a split and another tab in the disposable window, rejects an invalid window
and a hidden split, restores the hidden leaf by focus and closes just the
other tab. The original connection and pane content survive. A separate
unbound counter must not accept any nonempty pane mutation.

Only the `session` mode of [HeadlessCounter](../../../src/cascadia/ut_app/HeadlessContent/HeadlessCounter.cpp)
consumes fixed input. Echo is disabled. Require the application's `ACK-H`
while hidden, `ACK-K` while kept and `ACK-Z` after the driver counts zero
hosting HWNDs. Each receipt requires the corresponding letter followed by
a carriage return, despite supplying a line feed at the directory boundary.
The sibling must not report a receipt. Set, read, remove and recheck a
pane variable in each interval. These are controlled counter processes,
not a shell, global input or a public control test.

The initial ARM64 Debug run passed all 17 directory and command cases and
20 parser cases. PID 48892 supplied the three receipts; PID 70808 remained
independently addressable only by the runtime. No installed package or
external COM registration was used.

**Shutdown finding:** a later startup-close repeat reached `ACK-Z` and then
the owner crashed. The matching Debug PDB placed the fault at the engine
call in `Renderer::_waitUntilCanRender`. A controlled UIA-only test kept
the core alive across close and reproduced a separate frame delivered to
the closed peer. That is direct evidence of late delivery; the fault address
alone does not identify which engine the worker was using. The driver now
reports timeout and process exit status separately, and an acknowledgement
still cannot substitute for a normal owner exit.

After [explicit engine retirement](10-headless-rendering.md#retiring-a-borrowed-engine),
all 97 control tests passed. `AutomationEngineRetiresWithItsView` requires a
real UIA presentation before detach and again after reattachment, verifies
painting stops and the engine and peer are released, and checks for late
callbacks. `LateEngineJoinsAtFrameBoundary` parks one engine in `Present`,
adds another under the console lock and requires the new engine's first
paint to precede both its presentation and its frame wait.

| TS4c component | Source blobs over TS4b |
| --- | --- |
| Commands | `PaneCommands.h` `d51a117a1`, `PaneDirectory.h` `d754e0ea5`, `ProtocolPageSource.h` `80609635f`, `ProtocolWindowSource.h` `490672622`, `TerminalProtocolComServer.cpp` `8f0fd0cb2` |
| Tests | `PaneStatusTests.cpp` `db7076c8f`, `ColdBindSessions.h` `bb745907d`, `HeadlessCounter.cpp` `a36b349bb`, `Test-ColdBind.ps1` `5d3cdc5bf`, `Test-HeadlessPreview.ps1` `97a5b5067` |
| Engine lifetime | `renderer.cpp` `7db2da4a4`, `renderer.hpp` `6ed124465`, `ControlCore.cpp` `9d1cb3ded`, `ControlCore.h` `8be0415c9`, `ControlInteractivity.cpp` `c1e657753`, `ControlInteractivity.h` `50d874e54`, `TermControl.h` `d164685e7` |
| Engine tests | `ControlCoreTests.cpp` `eb2047fb7`, `ControlInteractivityTests.cpp` `fc10279db` |

Two post-fix runs each passed three normal `-SessionSmoke` cases and three
`-SessionSmoke -CloseAtLaunch` cases. All twelve owners exited normally
after `ACK-Z`. The independent client in each startup-close run exited with
`0xC000013A`. These repeats bound the regression check, not the probability
of all possible shutdown races.

### TS4d event routing and subscriptions

[Event routing](17-terminal-server.md#ts4d-event-routing-and-subscriptions)
has three complementary tests. None needs an installed Terminal, a registered
test factory, real agents or a desktop-wide input action.

1. [Recording targets](../../../src/cascadia/ut_app/PaneStatusTests.cpp)
   check the protocol-page, live-only and exact-window destination sets.
   Exercise a missing page, absent or changed window, 64-bit identity,
   confirmed installation, restart ID reuse and the two broadcast orders.
   An adapter exception stops the operation. A delayed
   association checks the original source at delivery, not during enumeration.
   Subscription tests check separate backlogs, repeat subscribe, teardown,
   selective replay and two concurrent producers. For 4,098 publications,
   two idle consumers must each lose exactly the two oldest entries and see
   the same order without duplicates.
2. The [native test executable](../../../src/cascadia/WindowsTerminal/tests/ProtocolEvents.Tests.cpp)
   links the actual COM implementation and constructs it directly with an
   empty GUI directory. It exercises `SendEvent`, `Subscribe`, `Unsubscribe`
   and agile `OnEvent` sinks on real MTA workers. Block one sink while a
   second receives ordered events; replace a sink during a failed call;
   unsubscribe from inside a callback; release the last client reference
   before a blocked callback returns. Use bounded waits, not a performance
   threshold. This is an in-process transport test, not cross-process activation.
3. The portable [session fixture](../../../src/cascadia/ut_app/HeadlessContent/ColdBindSessions.h)
   supplies host membership and activation order to the same adapters while
   using real pages, tabs, dispatcher calls and counters. The second window
   ranks newer. Require an implicit read from it, an explicit tab creation
   on the first, and independent values under the same variable name. Target
   the second tab and then a nonexistent tab. An event for the first window's
   kept tab must change neither the neighboring foreground tab nor the second
   window. Inspect the actual tab override after a dispatcher fence. The
   driver independently matches both HWNDs to the test PID before closing
   the second window and later the first.

The fixture retries observation from a worker and from the UI thread and
subscribes the same queue twice. Raise one synthetic `vt_sequence` envelope
at the page boundary and require exactly one delivery with the original tab
and pane IDs. The hidden, second-window and restored tabs use the live bridge;
the kept and zero-window cases must use `DetachedSessionEvent` instead.
The event is not shell output. The three independent `ACK-H/K/Z` checks
still require real application input. The first two-window run used HWNDs
41158652 and 41420908 (window IDs 1 and 2); the counter in the first window
kept PID 23428 and the separate independent counter had PID 65476.

Run the [native adapter fixture](../../../src/cascadia/WindowsTerminal/tests/ProtocolEvents.Tests.targets)
after a normal Debug build, from the repository root in a native VS developer
PowerShell. The executable, intermediates and generated files are separate
from the normal host. The following uses ARM64; match the built platform.

```powershell
$fixture = Resolve-Path 'src\cascadia\WindowsTerminal\tests\ProtocolEvents.Tests.targets'
msbuild src\cascadia\WindowsTerminal\WindowsTerminal.vcxproj `
    /p:Configuration=Debug /p:Platform=arm64 /p:PreferredToolArchitecture=arm64 `
    /p:BuildProjectReferences=false "/p:SolutionDir=$PWD\" "/p:ForceImportBeforeCppTargets=$fixture"
if ($LASTEXITCODE) { throw 'Protocol event test build failed.' }
& '.\bin\arm64\Debug\ProtocolEvents.Tests\ProtocolEvents.Tests.exe'
if ($LASTEXITCODE) { throw 'Protocol event test failed.' }
& '.\src\cascadia\ut_app\HeadlessContent\Test-ColdBind.ps1' -SessionSmoke
```

The `wtcli` native mocks cover listener filtering, publisher discovery,
profiles and status/wait compatibility. The explicit Windows x64 WTA test
binary passed the nine `wt_protocol_events::tests` and nineteen
`shell::wt_channel::cli_channel::tests` cases. These cover the publisher,
listener, retry behavior, context validation and resume receipts, not a
running WTA master/helper conversation.

ARM64 Debug: 237 TAEF checks passed (17 presentation, 25 directory/command/
event, 20 parsing, 10 queue, 97 control, 26 owner, 10 native ConPTY, one
reader failure, 11 argument, 16 VT I/O and four legacy ConPTY creation).
The three native adapter scenarios passed in eleven separate processes.

**Focus regression.** One early two-window run stopped with `FAIL Focus
hidden leaf hr=80004005`. That label covered both the command and subsequent
reads. After splitting the diagnostics without changing layout between reads,
the next twelve focused runs and the 75-case portable matrix passed. This
was not enough to show that the problem was gone.

Require three successive hide/reveal cycles on the same restored leaf. Check
selection immediately, the connection and selection after the nine reads,
and a variable seeded only on the first reveal. No failed action is retried.
Two fresh owners then failed on pass 2 during implicit context and pass 3
after the reads. Both reported `member=true hidden=false selected=false
loaded=true`. A third run traced XAML and `ActivePaneChanged`: window focus
was already on terminal B when a delayed `GotFocus` for A changed the tab's
active pane back to A. A's `FocusState` was `Unfocused`, B's was
`Programmatic` and the XAML focus manager still reported B.

The [focus check](../../../src/cascadia/TerminalControl/TerminalFocus.h) is
shared by `Pane` and `TermControl`. A queued gain whose original terminal
is now unfocused and no longer owns XAML focus must not update pane
selection, TSF or UI automation. The check leaves bubbled events from a
search box alone. The fixture switches A → B in one UI turn, observes both
real focus notifications, and checks that even a late notification for A
never temporarily selects it over the already focused B.

After the fix, six dedicated two-window runs and four integrated runs each
reported `focus=3 late=1`: all 30 reveals selected the intended leaf and
all ten runs observed the delayed gain itself without a wrong selection.
The extra switch measures XAML events, not a physical IME composition.

The final build passed the 237 TAEF checks and all eleven native adapter
runs again. It passed all 75 portable cases: four two-window session cases,
two ordinary previews, 33 PowerShell cases, nine split cases, eight background
cases, six input-pad cases and thirteen frame, interaction and lifetime cases.
Both B7 focus cases recorded eight focus reports and two view retirements.
The automated layouts were reclaimed and no `pwsh.exe` child remained for
the 33 PowerShell test owners. This is not a packaged COM end-to-end run or
an independent-server recovery test.

| TS4d component | Source blobs over TS4c |
| --- | --- |
| Services | `TerminalServices.h` `a4eaca4f0`, `PaneDirectory.h` `c66b3d53d`, `PaneEvents.h` `3eaeb2f8a`, `EventSubscriptions.h` `019d97799` |
| GUI | `ProtocolPageEvents.h` `e8bfe55e7`, `ProtocolPageSource.h` `cb43cdd74`, `ProtocolWindowSource.h` `c7278ab6a`, `WindowEmperor.cpp` `b62932104`, `AppHost.cpp` `be1d9c47f` |
| Transport | `TerminalProtocolComServer.cpp` `2e8d1a7a7`, `TerminalProtocolComServer.h` `19efa5f2b` |
| Routing and delivery tests | `PaneStatusTests.cpp` `df92175e6`, `ProtocolEvents.Tests.cpp` `608cdf014`, `ProtocolEvents.Tests.targets` `8f6f63907` |
| Focus | `TerminalFocus.h` `8ebef08ac`, `TermControl.cpp` `7f76514b3`, `Pane.cpp` `b74d1a0e2` |
| Session fixture | `Tab.h` `f94a2bb3d`, `ColdBindSessions.h` `134ed2c09`, `Test-ColdBind.ps1` `5d297e6dd`, `Test-HeadlessPreview.ps1` `7e68da493` |

### TS5a cross-process screen replica

[Scope and contract](17-terminal-server.md#ts5a-a-cross-process-screen-replica) ·
[Hands-on demo](README.md#try-the-ts5-screen-replica)

Use native VS developer PowerShell 7 on Windows ARM64 or x64. The
[driver](../../../src/cascadia/UnitTests_Control/Run-ScreenReplica.ps1) builds
the Debug owner and tests, then stages the real ConPTY host, fixed workload,
and a separately compiled `/O2` Windows SDK viewer in a fresh directory.
The viewer does not link Terminal Core, Terminal Control or WTA. Do not use
`-StageOnly` for automated testing. The regular suite does not open windows.

```powershell
$lab = '.\src\cascadia\UnitTests_Control\Run-ScreenReplica.ps1'
& $lab
& $lab -SkipBuild -Repeat 3
& $lab -SkipBuild -DemoSmoke -Repeat 3 # two disposable viewer windows per case
```

**In memory.** Twelve [TAEF cases](../../../src/cascadia/UnitTests_Control/ScreenReplicaTests.cpp)
include an independent cell oracle. It reads `GlyphAt`, `DbcsAttrAt` and
`GetAttrByColumn`, not the producer's offsets or encoded runs. Compare the
replica after each of 150 parser fragments, including overwrites on wide
trailers. Cover combining marks, surrogate pairs, CJK, line rendition, padded
wrap, palette-only changes, selection, cursor-only updates, a scrolled view,
primary/alternate switches, reflow and synchronized output expiry. Reject a
visible SIXEL rather than claiming that the text sample contains the image.

Check all truncation points of a multi-row patch, duplicate row numbers,
invalid style and glyph boundaries, incompatible geometry, stale identity,
old full frames and the aggregate size of an updated image. On failure the
previous screen must still serialize identically, including cursor metadata.
The maximum-size case uses 512 × 256 cells, one style per cell and four UTF-16
units per cell. One additional code unit must fail without spending a revision.

**Across a process boundary.** For correctness checks, compare the viewer's
full readback against the local replica and independently compare that replica
against the owner. The application never supplies an output log to replay.

- A deliberately omitted revision 3 makes revision 4 request a snapshot.
  Late revision 3 cannot repair the gap. Revision 5 repairs it without new
  application output. Recreate the viewer's DIB from its retained rows and
  compare all pixels to a non-uniform pre-loss raster. This is not a GPU
  device-loss test.
- Park the consumer before it reads a frame, generate 128 further samples
  and require 127 replacements of one pending observation. Drain the original
  frame and then a contiguous one-row patch to the latest sample. A replacement
  process must reject the old binding. Exchange the largest legal 3,672,901-byte
  frame in both directions in the bounded slot.
- [ScreenStreamConpty](../../../src/cascadia/UnitTests_Control/ControlCoreTests.cpp)
  uses the existing [B4 client](../../../src/cascadia/UnitTests_Control/HeadlessConptyClient.cpp).
  While the viewer is parked, the client must receive a second cursor reply
  and produce `NEW42`. Release the first frame, then send the two changed rows.
  Stop the viewer, reflow 120 × 40 to 80 × 25 with no viewer and require both
  the client's OS-size check and its cursor reply. A fresh viewer must recover
  `WRAP5` at the new position and cursor `(9,6)` on the same session and PID.
  After the final burst and parser drain require `中END-42` and an empty trailer
  slice for `中`. Release the core and repaint from the viewer's copy.
- The initial resize test hit `ERROR_NOT_ENOUGH_QUOTA` with a 12,000-cell
  test reservation. The corrected fixture reserves and checks exactly 12,800
  at peak (7,200 old primary + 3,600 new primary + 2,000 alternate), then
  5,600 resident. The runtime limit and the resize path are unchanged.
- `-DemoSmoke` uses the viewer's own display actions after real `WM_PAINT`
  blits, without global input. Pause for three publications, resume, drop one
  more, and require two repairs. The first viewer exits before another counter
  tick is observed. Only then may generation 4 open and display a new snapshot.
  The owner checks that the application and connection never changed.

**ARM64 results.** The final run passed 264 TAEF executions: the previous
237 checks, 12 new in-memory tests, four passes each of the three isolated
transport/ConPTY/cost tests and three visual smoke runs. All 33 in-process
COM callback checks also passed. Test layouts were reclaimed. In one visual
run owner PID 69260 and application PID 75516 retained session
`a6484d52-c85e-4afe-9738-223967ed82ed` as viewer PID 30368 (ticks 0–11)
was replaced by PID 58392 (ticks 12–16). The three visual runs together
intentionally discarded 12 publications and verified six repairs.

**Cost sample.** Four fresh Debug test hosts, each with an optimized viewer,
ran 120 updates per mode against a populated 120 × 40 text grid. The sparse
and forced modes perform the same six-digit update to one row. Dense changes
all 40 rows. The table shows the range of the four per-run p95s in microseconds,
not a sum of percentiles. Total is from the beginning of capture to the
acknowledgement after apply. It excludes VT generation/parsing, full-image
readback, drawing and monitor presentation. Bytes are the encoded screen
payload, not the reserved mapping or synchronization traffic.

| Update | Bytes/frame | Capture µs | Encode µs | Apply µs | Total µs |
| --- | ---: | ---: | ---: | ---: | ---: |
| Cursor only | 69 | 385–393 | 79–82 | 1 | 504–527 |
| One changed row | 334 | 379–386 | 81–85 | 5–6 | 505–527 |
| Force full on one changed row | 10,669 | 379–391 | 130–135 | 25–26 | 573–600 |
| All rows changed | 10,669 | 377–385 | 138–140 | 21–22 | 585–594 |

The single-row payload fell **96.9%**, but the total latency did not fall by
that fraction. An earlier three-run sample took 703–730 µs p95 to capture a
sparse frame. Using one offset lookup per cell instead of separate offset
and trailer queries reduced that cost; the per-cell oracle still agreed.
Capture still dominates. In the final sparse runs the owner used 1.70–1.76
million cycles per frame and the viewer 81–97 thousand. End-of-mode private
usage was 6,496–6,504 KiB and 1,268–1,276 KiB respectively. These process
samples include the test harness and exclude shared pages. Process CPU time
was too coarse for some viewer runs; zero clock ticks do not mean zero work.
This is not a Release throughput, GPU or multi-client capacity result.

**Separate Atlas check, not passed:** two additional `-Focus -Reflow` probes
returned `DXGI_STATUS_OCCLUDED` (`0x087A0001`) at the first presentation,
before any input or focus report. Both disposable layouts were reclaimed.
Repeat on a visible desktop; a successful TS5 GDI blit cannot qualify Atlas.

| TS5a component | Source blobs over TS4d |
| --- | --- |
| Capture and replica | `Capture.h` `2b9caac5c`, `Frame.h` `668ac1067`, `Replica.h` `ac82cd7ab` |
| Test channel and client | `Channel.h` `94db093d2`, `Transport.h` `0e7cd5eb8`, `Viewer.cpp` `46cd79abb` |
| Fixtures | `Run-ScreenReplica.ps1` `fe6f97343`, `HeadlessConptyClient.cpp` `05f737a99`, `ControlCoreTests.cpp` `5ef464cc3`, `ScreenReplicaTests.cpp` `1180360a5`, `Control.UnitTests.vcxproj` `836c3e96b` |

### TS5b native Atlas viewer

[Design](17-terminal-server.md#ts5b-native-atlas-viewer) ·
[Demo](README.md#try-the-ts5-screen-replica)

Run the [lab](../../../src/cascadia/UnitTests_Control/Run-ScreenReplica.ps1)
from a native VS developer PowerShell 7. `-Atlas` builds the independent
Debug viewer after the standard libraries. Omit it for the GDI control.

```powershell
$lab = '.\src\cascadia\UnitTests_Control\Run-ScreenReplica.ps1'
& $lab -Atlas
& $lab -Atlas -SkipBuild -Repeat 3
& $lab -Atlas -SkipBuild -DemoSmoke -Repeat 3
```

The test-only channel distinguishes applying a model revision, submitting an
Atlas frame and actually receiving `S_OK` on a viewer HWND. Raw `Present1`
status is observed before any fallback. Offscreen render tests are **not**
counted as visible frames. The [Debug observer](../../../src/renderer/atlas/FrameProbe.h)
is scoped to one engine and thread for one synchronous frame. It reads only
that swap chain, never the desktop. Release has no probe.

**Pixel oracle.** [AtlasPixelParity](../../../src/cascadia/UnitTests_Control/ScreenReplicaTests.cpp)
fully redraws the original `Terminal` through the native `Renderer` and
`AtlasEngine`. The viewer instead projects the decoded rows into its local
display buffer. Both use independent WARP D3D11 devices, Consolas 12 pt,
96 DPI and grayscale antialiasing. Compare the full BGRA back buffers before
submission, accounting for row pitch. Each raster must be nonuniform and
must differ from the previous test step. Clearing selection must return the
exact unselected raster. The full readback is a test oracle, never a display
update or a benchmark payload.

Four runs, 13 frames each: combining and wide clusters, a cursor over a wide
character, hidden cursor, styled text, palette-only change, selection, clear
selection, double-width line and padded wrap, alternate and primary screens,
scroll, history and reflow. All **2,741,472 pixels** agreed (685,368 per
run). This measures the tested profile, not every font or graphics adapter.
The independent cell tests also check equal RGB values requiring different
font weights, the damage mask after an old packet, zero text rows for cursor
motion, and rejection of malformed trailer and weight data. The fixed header
is now 77 bytes; runs are 19 bytes. The 3,803,981-byte maximum image travels
both ways as a wire-only check, not a maximum-size GPU allocation.

**Recovery and visibility.** In the [client](../../../src/cascadia/UnitTests_Control/ScreenReplica/AtlasSurface.h),
inject a `DXGI_ERROR_DEVICE_REMOVED` result just before submission. Require
`E_PENDING` from the real Atlas recovery path, a different D3D device while
the old identity is still pinned, and a redraw at the same model revision.
Offscreen, compare the recovered pixels byte for byte. In the window smoke
case, require `S_OK` on the recovery submission. No physical adapter is reset.

- The live ConPTY check drew 120 × 40 at 1,080 × 760, then 80 × 25 at
  720 × 475 in a new process. The second viewer recovered the final screen
  even after the owner closed its core. The host did not need its own renderer
  engine to answer the application's cursor queries.
- Three visible runs used six independent viewer HWNDs. All 33 Atlas
  submissions returned `S_OK`, with no occlusions. Each first viewer skipped
  four publications, repaired two gaps, recovered its device once, then
  exited. In one run owner PID 17648 and application PID 45204 retained
  session `f2685def-a6d3-4c23-9fa2-19e84b2b7665` as viewer 45952 (ticks 0–14)
  gave way to 18364 (ticks 15–21). These checks use the viewer's own actions,
  not desktop keyboard injection.
- The previously occluded B7 `-Focus -Reflow` probe was also rerun on a
  visible desktop. It reported `present=00000000`, eight focus reports, two
  view retirements and the same application at cursor `(9,6)` in window 2.

**Cost.** The Atlas run includes drawing and DXGI submission on WARP, unlike
TS5a's apply-only timing. No per-frame readback in this benchmark. Four
Debug runs of 120 updates per mode at 120 × 40 gave these ranges of per-run
p95 times, in microseconds. The total starts at capture and ends with the
viewer's acknowledgement, not with physical display scanout.

| Update | Bytes/frame | Project rows | Wait for frame | Draw + submit | Total |
| --- | ---: | ---: | ---: | ---: | ---: |
| Cursor | 77 | 5–7 | 29,590–29,665 | 1,299–1,526 | 31,503–31,539 |
| One row | 343 | 78–79 | 29,465–29,536 | 1,445–1,471 | 31,383–31,530 |
| Force full on one row | 10,717 | 2,336–2,517 | 19,954–20,048 | 8,313–9,492 | 31,483–32,426 |
| All rows | 10,717 | 2,390–2,468 | 19,522–19,677 | 8,330–9,534 | 31,055–31,748 |

The single-row update saved 96.8% of the encoded payload and avoided
rewriting 39 rows. The frame-latency wait dominated the round trip; the
savings do not translate into a proportional frame-rate gain. These numbers
are neither a hardware GPU throughput result nor an IPC selection criterion.

**Integrated result (ARM64 Debug).** All 273 TAEF executions passed: 250
regular and native regression checks, four sets of four isolated Atlas
cases, three Atlas window runs and four GDI control cases. The separate
COM callback suite passed 33 checks. The rebuilt B7 reflow/focus probe,
two-window session smoke and all eleven U5 PowerShell scenarios passed.
No `pwsh.exe` child remained for those eleven owners. Automated viewer
layouts were reclaimed, separately from the manual GDI and Atlas layouts.

| TS5b component | Source blobs over `116a96af0` |
| --- | --- |
| Screen sample and transactions | `Capture.h` `2d71d8005`, `Frame.h` `c48fb15bd`, `Replica.h` `0f4a0971e` |
| Renderer observation | `AtlasEngine.r.cpp` `089b9ea02`, `FrameProbe.h` `aade40c01`, `renderer.hpp` `320c1b680` |
| Native adapter and target | `AtlasDraw.h` `074f7a601`, `AtlasSurface.h` `d9613b1ba`, `AtlasViewer.vcxproj` `aee9003ef` |
| Test channel and viewer | `Channel.h` `756ccb14d`, `Transport.h` `092c6ebc3`, `Viewer.cpp` `779f329d7` |
| Oracles and driver | `ControlCoreTests.cpp` `bde4518cd`, `ScreenReplicaTests.cpp` `2c06eac8d`, `Run-ScreenReplica.ps1` `61fc30b97` |

### TS5c interactive PowerShell

[Ownership and channel](17-terminal-server.md#ts5c-interactive-atlas-viewer) ·
[Manual exercise](README.md#try-the-ts5c-powershell-viewer)

From a restored native ARM64 or x64 VS developer PowerShell 7 at the root:

```powershell
$lab = '.\src\cascadia\UnitTests_Control\Run-ScreenReplica.ps1'
& $lab -Atlas -PowerShell -DemoSmoke -Offscreen # explicit WARP readbacks
& $lab -Atlas -PowerShell -SkipBuild -DemoSmoke -Offscreen -Repeat 3
& $lab -Atlas -PowerShell -SkipBuild -DemoSmoke -Repeat 3 # requires a visible desktop
```

The [driver](../../../src/cascadia/UnitTests_Control/Run-ScreenReplica.ps1)
stages a new directory per invocation. It builds a [distinct test connection](../../../src/cascadia/UnitTests_Control/ScreenReplica/ScreenShell.props)
for the fixed PowerShell 7 recipe. The [viewer script](../../../src/cascadia/UnitTests_Control/ScreenReplica/ShellExercise.h)
reacts to its own decoded rows, not control messages containing command text.
Only smoke presentations run it. No global keystrokes, pointer movement,
input-method changes or clipboard contents are needed. Fifteen conflicting
combinations were rejected before staging. Manual staging is separate and
does not start a shell.

**Admission.** Four additional [in-memory tests](../../../src/cascadia/UnitTests_Control/ScreenReplicaTests.cpp)
check the presentation fence, queue pressure, binding/focus and invalid
batches. They cover 512 records plus overflow, wrong acknowledgement, gaps,
replays, wrong session and generation, skipped and out-of-order display
revisions, invalid coordinates, non-scalar text and a suffix after a stop.
An invalid tail does not admit the leading focus gain. An occluded or
unpresented HWND does not enable real input, even with a valid readback.

**Bytes at the client.** `ScreenInputConpty` uses the existing B7
[console client](../../../src/cascadia/UnitTests_Control/HeadlessConptyClient.cpp)
with `focus reflow`. It reads the precise input stream across arbitrary read
boundaries: gain, loss, gain; `a` and Up or `b` and Down; press, release,
wheel and committed `中文`; a separate cursor reply, then loss after the
viewer exits. An extra key while unfocused must send nothing. The client
reports `ACK-A` and `ACK-B`, confirms the actual 120 × 40 → 80 × 25 resize
and cursor reply with no viewer, and exits 0. The replacement rejects the
first viewer's recorded input before receiving any input of its own.

**Real editor and windowless progress.** `ShowScreenPowerShell` checks the
application's printed PID, `WT_SESSION`, initial directory and UTF-8 code
page. An arrow inserts `4` to the left of `0`, producing `40`. An early
failure exposed `:::` instead of `::` and `1...555` instead of `1..55` in
PSReadLine. Pairing `SendCharEvent` with key-up separates adjacent equal
Win32 key records. The test now requires the unmodified repeated characters.

1. The first viewer observes a new random runspace value, selects part of
   the output, scrolls back three lines and returns. Three successive client
   sizes issue one live resize. PowerShell reports `104x28`. The viewer
   requests replacement with `U2> $word='中文'` still at cursor column 16,
   before Enter. The viewer never sends those characters a second time.
2. The next viewer must first see that partial line. **Only on an idle poll**,
   with no new screen to acknowledge, it appends a suffix and executes it.
   Require `中文`, the original PID, counter `41` and runspace value. It closes
   its own HWND while a barrier holds the next increment.
3. The owner waits for that process to exit, releases the application and
   requires `42` with the same runspace value in the core before signalling
   the driver. Another invocation of the same test layout must wake the
   existing owner without launching. The third viewer continues the session,
   verifies the runspace, text and `nested` working directory, and executes
   `exit 37`. Require the actual process code, parser completion and one more
   rendering of the final grid, not just the last input acknowledgement.

**Sizing and termination.** An early small-desktop run constrained the
120 × 40 native probe to 120 × 30 at startup. Its unrequested resize hit the
existing quota. Only the fixed smoke HWND now allows its prescribed larger
tracking size. The manual window fits its monitor's work area; neither the
budget nor the native 120 × 40 assertion was relaxed. `StopScreenPowerShell`
uses a synthetic DPI notification for its own HWND, holds the outer rectangle
fixed, and checks Atlas DPI, frame dimensions, the measured 88 × 24 → 60 × 16
→ 88 × 24 grids and exactly two live resize calls at 96 → 144 → 96 DPI. It
checks that held-key repeat, an intervening focus loss and a simulated
composition guard cannot accidentally confirm stop. Two deliberate presses
retire the session and the duplicate root handle must signal.

**Separate results (ARM64 Debug).** Before the DPI and stop extension, three
visible native pairs and three visible PowerShell sequences passed with
actual HWND submissions. For example, owner `76812`, PowerShell `63532`,
viewers `29264` → `86844` → `4164`, generations `2` → `4` → `6`. The desktop
then stopped returning successful window presentations; the independent
TS5b counter also reported `DXGI_STATUS_OCCLUDED` (`087A0001`). The final
visible rerun stopped in `ScreenInputConpty` after ten occluded submissions,
before admitting input. It failed the visibility check and is not included
in the passes below.

The explicit offscreen run and three repeats passed all 16 TAEF invocations
(native, confirmed stop, wake-only and interactive per round). There were 24
viewer processes, 127 complete software back-buffer readbacks and **zero**
visible frames. All 127 submissions reported occlusion. A fixed script can
advance after a non-solid WARP image, never after an unverified draw. The
last round kept owner `37288` and PowerShell `48180` while viewers `2520`
→ `71576` → `81648` changed. All eight PowerShell roots exited and no
`pwsh.exe` child remained for those owners. The four TS5b Atlas tests and
three GDI controls also passed, including 13 pixel comparisons (685,368
pixels, zero differences). No occluded timing is a display benchmark.

The normal and instrumented Debug targets built separately. The regular
regression group passed 254 TAEF executions, including the four new admission
cases. Together with the 23 isolated checks above that is 277 passes, not
counting repeated Control runs. The separate COM callback suite passed 33
checks. The three connection binaries (ordinary, U5 and screen lab) were
verified distinct. The viewer imports DirectWrite, D3D11, DXGI and IMM32,
not TerminalConnection, TerminalApp or the WT Protocol proxy.

The physical keyboard, candidate window, real monitor change, sustained
workloads and final visible recheck remain separate tasks. Neither the
legacy protocol nor production ownership changes in this experiment.

| TS5c component | Source blobs over the TS5b snapshot |
| --- | --- |
| Input and transport | `Interaction.h` `ec2b856ce`, `Channel.h` `2ce8eae3c`, `Transport.h` `e1870f7a5` |
| Viewer | `ShellWindow.h` `e4acaf9b8`, `ShellExercise.h` `da9c9671f`, `Viewer.cpp` `4ec54ea96`, `AtlasViewer.vcxproj` `dfba64084` |
| Rendering | `AtlasDraw.h` `820a6a332`, `AtlasSurface.h` `c6c46d4ca` |
| Test owner and workload | `ShellOwner.h` `ad296c63f`, `ScreenShell.props` `a2da6d1dc`, `ColdBindPowerShell.h` `202b3f49f`, `ColdBindTrace.h` `0eb3e9947` |
| Tests and driver | `ControlCoreTests.cpp` `ad223b7a2`, `ScreenReplicaTests.cpp` `328712e64`, `Run-ScreenReplica.ps1` `4a3e5b698` |

### TS5c.1 PowerShell text visibility

A successful `Present1` and a correct decoded command line did not guarantee
that the user could read it. The screen lab's `MockControlSettings` lacked the
normal settings adapter's ANSI palette fallback. On a fixed PSReadLine line
the first `$` (cell 4) was `fg=FF000000 bg=00000000`: the alpha bytes differ,
but both RGB values are black. The initial uncolored banner could still be
white. This reproduced one cause of invisible command text, not every possible
blank-window condition.

The PowerShell fixture now supplies the existing Campbell table before grid
creation, with explicit default text, background and selection colors. The
viewer requests a full local redraw on focus, click, restore and display
changes, or Ctrl+Shift+F5, even without new application output. Input still
requires a successful window presentation. The header distinguishes a paused
presentation from a window that needs keyboard focus.

The fixed test first checks the resolved foreground/background contrast for
each non-space glyph of `U2> $word='中文'`. On generation 4 it then examines
that row in the actual Atlas back buffer before the first submission. Every
one of the 13 glyphs must contain ink, including the colored token and the two
wide characters. A visible cursor elsewhere is insufficient. This extra HWND
readback is confined to the synthetic smoke workload; manual sessions do not
read back user pixels. The old configuration failed at cell 4. Both the WARP
and visible HWND runs passed with 13/13 glyphs after the fix. This tests the
rendered buffer, not physical scan-out or the user's keyboard or IME.
