# M0: the grid before first paint

[Terminal and view](attachable-terminals.md) · [Lifetime](08-system-architecture.md) · [Transactions](09-state-machines.md)

**Question:** can the first frame be derived from terminal state even if the
application never writes another byte? Only if the retained state includes
what gives the cells their appearance and what governs protocol timing. The
grid alone is insufficient. The [B2 first frame](12-validation-and-proof.md#b2-silent-first-frame)
exercises a narrow case of the following contract, not the full interactive path.

## Existing seams and dependencies

| Source and internal experiment | Consequence for the design |
| --- | --- |
| [Terminal::Create](../../../src/cascadia/TerminalCore/Terminal.cpp#L43) takes cells, history and a `Renderer&` and creates the buffer and VT state machine. | Reuse that path. Headless means no presentation requirement, **not** a null renderer. A logical renderer may still receive invalidations. |
| [ControlCore construction](../../../src/cascadia/TerminalControl/ControlCore.cpp#L203) sets up a dispatcher, connection, callbacks and renderer. [Initialize](../../../src/cascadia/TerminalControl/ControlCore.cpp#L1030) creates the Atlas engine and derives cells from pixels. [InitializeHeadless](../../../src/cascadia/TerminalControl/ControlCore.cpp#L831) takes cells directly. | Separate grid readiness from engine readiness. Audit [settings updates](../../../src/cascadia/TerminalControl/ControlCore.cpp#L1699), DPI, appearance, timers and error recovery for a missing engine. A true `_initializedTerminal` alone is not sufficient. |
| [TermControl startup](../../../src/cascadia/TerminalControl/TermControl.cpp#L1561) waits for layout. [Reattach](../../../src/cascadia/TerminalControl/TermControl.cpp#L672) tries to use a previous swap chain. | Neither path is a cold first attach. Prepare presentation without creating a second grid or starting another connection. |
| [Core output handling](../../../src/cascadia/TerminalControl/ControlCore.cpp#L3211) parses and collects replies. [Conhost](../../../src/host/outputStream.cpp#L50) explicitly leaves replies to the terminal in VT I/O mode. | Application queries must work without a page, view event handler, user input grant or paint. |

## What survives without an engine

| State | Owner and restoration rule |
| --- | --- |
| Main and alternate buffers, scrollback, cursor, parser continuation, margins, modes, character sets, palette, links and supported image content | Terminal content. Preserve across view changes. Include retained payloads in the [resource budget](08-system-architecture.md#buffer-reservations). |
| Downloaded glyphs and other data needed to interpret cells | Keep the current definitions and revision, including resets. Initialize every new engine from these definitions before its first frame. |
| Observable protocol deadlines | The live connection, not the render thread. A view change never restarts a timer. |
| Font rasterization, DPI, swap chain, blink animation, input composition and automation peer | Presentation. Rebuild for the destination; do not bind to the live content during preparation. |

**Downloaded glyphs.** [DRCS parsing](../../../src/terminal/adapter/adaptDispatch.cpp#L4051)
updates [currently registered engines](../../../src/renderer/base/renderer.cpp#L963).
The cell-first path retains the last completed definition or reset and sends
it when [registering a later engine](../../../src/renderer/base/renderer.cpp#L1937).
Never present a partially received replacement. Reconcile any changes that
race engine creation before showing a frame. Test a definition, a glyph,
a silent attach, a reset and engine recreation. Do not recover by replaying VT
bytes with side effects. If a feature cannot be retained, exclude it from the
qualified profile and report the limitation rather than promising parity.

**Synchronized output.** Ordinary terminals still expire synchronization in
[the paint path](../../../src/renderer/base/renderer.cpp#L550). The internal
cell-first path uses an [absolute deadline](../../../src/renderer/base/RenderSettings.cpp#L61)
checked on observation under the terminal lock. No timer callback or render
thread is needed to make a post-deadline query return reset.
On entering mode 2026, set a monotonic deadline (qualification target: 100 ms).
Repeated set while active does not extend it. Reset, timeout or stream end
releases the hold. Serialize expiry with parsing; compare the deadline before
answering mode queries or sampling state even if timer delivery is delayed.
Fence callbacks by connection and synchronization interval so an old timer
cannot end a newer hold. A painter may wait for the remaining interval but is
not a second authority. Continue parsing and replying during the hold. Mark a
live grid sample as in progress; defer presentation until release. Compare
mode replies before and after expiry with and without an engine, including an
attach halfway through the interval. Leave unmanaged rendering unchanged.

## Start and drain in this order

1. Reserve the owner record, operation and resource budget. Resolve explicit
   `columns, rows`, or the trusted settings' `InitialCols, InitialRows` if both
   are absent. Reject partial, zero, negative, overflowing or over-budget
   requests. Resolve history before allocation. Never derive cells from a fake
   panel or swap the arguments to `Resize(rows, columns)`.
2. Create the logical renderer, grid and parser exactly once. Apply terminal
   settings, install the output consumer, connection-state observer and reply
   path. Set the final cell dimensions on the connection **after** any constructor
   defaults, before launch. Keep an owner dispatcher for nonessential events;
   it must not be a prerequisite for parsing bytes or returning protocol replies.
3. Start the connection once. Capture root creation evidence at process creation,
   not by looking up a handle after layout. Begin draining even if the initiating
   caller disappears. A launch receipt requires both creation and initialized
   I/O; failure after creation must disclose that the program may have run.
4. Continue parsing, bounded history, mode changes and replies while unbound.
   Coalesce paint invalidations. A slow sink must not block the reader. Serialize
   outgoing writes outside the reader and grid lock. Reserve bounded capacity
   for protocol replies; throttle external input first. If a required reply
   cannot be delivered, fail the I/O path explicitly rather than silently losing
   it or waiting forever for a view.
5. On natural end, consume the last decoded data and record whether the stream
   drained completely. Distinguish EOF, read error, cancellation and incomplete
   decoding. Only then seal the final grid. Keep host exit diagnostics distinct
   from application output. Do not append an interactive restart prompt to a
   read-only final screen.

### The first reply can precede `Connected`

[Start](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L519)
creates an output thread before publishing `Connected`, while
[WriteInput](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L745)
checks for that state. This permits the ordering `parse → reply → connected`;
it is a source-level possibility, not a measured failure rate. Registering a
callback before start is necessary but not sufficient.

Give each connection incarnation one ordered writer. ControlCore extracts the
replies under the grid lock and submits them after unlocking, before dispatching
optional notifications. The [internal reply path](../../../src/cascadia/TerminalControl/ControlCore.cpp#L3150)
orders handoffs and flushes on readiness. The application-only connection's
[writer](../../../src/cascadia/TerminalConnection/ConptyInput.h) charges queued
and in-flight UTF-8 bytes against a 256 KiB experimental limit. A thread-pool
worker submits one batch at a time without holding the queue lock. An overflow,
short write or failed write aborts the stream. A pending write gets a five-second
wait budget, not an end-to-end delivery guarantee. Cancellation must settle
before reusing its buffer. Ordinary interactive input retains the legacy path.

The headless [VT observer queue](../../../src/cascadia/TerminalControl/HeadlessVtQueue.h)
reserves batches in parser order and releases them after the reply handoff.
One thread-pool consumer runs outside the reader, terminal lock and owner
dispatcher. Charge the executing callback too. At 256 notifications or 1 MiB
of UTF-16 payload, reject further growth, flag a gap and disconnect the
optional stream for that connection. Replacement invalidates old batches.
This queue protects `VtSequenceReceived`, not arbitrary raw `TerminalOutput`
subscribers. Keep those on the trusted parser path, not the external observer
path. While unbound, suppress presentation-only effects such as
[blocking MIDI playback](../../../src/cascadia/TerminalControl/ControlCore.cpp#L2544);
do not stall parsing or play them later on attach.

The writer owns readiness, buffered replies and retirement. Opening the pipe is
not readiness. Make the queued prefix available to the writer and admit later
submissions in one ordered transition. Do not hold that ordering lock over a
pipe write. A late ready callback cannot reopen a retired writer. Fail unissued
replies explicitly on retirement; never redirect them to the current connection.
External input still requires a live, writable, authorized target.

**Ordering test:** generate distinguishable cursor replies for `(3,5)` before
opening and `(4,10)` during opening. Withhold readiness until both are queued.
Expect no early write, then exactly `ESC[3;5R` followed by `ESC[4;10R`, even
with a stalled observer. Repeat with retirement before readiness: expect zero
handoffs and explicit disposal of both pending replies. See the [ordering
model](13-interleavings.md). Verify with a recording connection in G1 and real
pipes in G2.

## Finalization barrier

[The output loop](../../../src/cascadia/TerminalConnection/ConptyOutput.h)
issues the next read while a decoded chunk still awaits delivery. It must
publish that chunk before acting on either an immediate or pending read
failure. [Disconnect handling](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L741)
changes connection state before the ordinary interactive status line. The
[internal fixture](12-validation-and-proof.md#m12a-native-conpty) opts out of
that line, not the host's VT shutdown sequences. Neither a state notification
nor a signaled root process is a parser barrier.

The private [transport result](../../../src/cascadia/TerminalConnection/ConptyDrain.h)
separates EOF from cancellation, timeout and errors. The core also checks parser
state and outstanding replies under the terminal lock. The lifecycle owner must
serialize [CancelAndWait](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L970)
with startup and close. During initial attachment, keep DA1 replies live
until the [connection acknowledgement](01-launch.md#close-during-first-client-connection)
or reader exit, within the same deadline. A timeout fences the result, not
the callback's lifetime.
Keep ownership until a subsequent join succeeds, then close. Never perform
blocking cleanup on the owner dispatcher or call it from the output thread.

```text
last read settles → stop new reads and external input → consume staged data
→ finish decoder and parser work → seal grid revision + drain status → notify
```

- Track the contiguous prefix of accepted chunks applied to this connection.
  On every terminal read path, drain that data once in order, including any
  chunk waiting **before** the failing read. Keep the output consumer alive
  through the barrier. If forced shutdown prevents draining, report incomplete;
  an explicit discard cannot claim a clean drain without evidence.
- `complete` requires a confirmed normal stream end, no lost data, no pending
  decode or parse work and no incomplete final character or VT sequence. Report
  `incomplete` with a reason on error, forced cancellation, truncation or drain
  deadline. For qualification use a 5-second drain deadline **after stream end
  or forced shutdown**, never from root exit or a caller's wait timeout. A
  deadline stops admitting work; it does not prove an executing callback has
  returned. If a coherent prefix cannot be sealed, report `incomplete` with
  screen unavailable. Do not publish a mutable buffer as final, free resources
  still in use or wait indefinitely on the owner dispatcher. Quarantine the
  retiring record and retain its charges until cleanup actually completes.
- For a coherent prefix, release any presentation hold, seal once, then publish
  the immutable final revision. Do not put host banners in that grid. [Managed exit policy](02-identity-and-lifecycle.md#final-content-is-not-a-restart-prompt)
  applies whether a view existed at disconnect or was attached later.

In the M1.2b experiment, [sealing](../../../src/cascadia/TerminalControl/ControlCore.cpp#L958)
happens under the same lock as parsing, before the owner receives the final
notification. Clean EOF or a coherent prefix with truncated UTF-8/VT can yield
a [read-only copy](04-observation.md#internal-final-screen-copy). Cancellation,
unverified close and expired deadlines do not. The 8 MiB per-record limit covers
row records, UTF-16 payload and cell offsets, not allocator overhead or the live
buffer. An oversized copy returns `ERROR_NOT_ENOUGH_QUOTA` without changing
the drain result. Do not interpret a complete stream as proof of an available
snapshot.

A [managed output limit](08-system-architecture.md#managed-output-limits)
is different from an observer gap. `SequenceLimitExceeded`,
`HyperlinkLimitExceeded`, `PageStorageFailed`, `ImageStorageFailed` and
`RowStorageFailed` fence input, resize and further parsing. None permits a final screen. A failed DEC page allocation
cannot fall back to writing on the visible page. Even a printable run can
trigger a lazy page resize. Earlier effects, including those of streamed DCS
handlers, are not rolled back. Exhaustion during a resize retains the more
specific parser reason instead of replacing it with `DeliveryFailed`.

[Image](08-system-architecture.md#image-storage) and [row](08-system-architecture.md#variable-row-storage)
charges apply to explicit resize as well as VT output. If a proposed resize
fails while copying data and has not changed the grid, discard the candidate,
keep the original buffers and do not signal ConPTY. A later resize can try again. In contrast, a deferred
reflow on return from the alternate screen is part of a VT command, after a
resize has already been signaled. Failure there stops interpretation.

## Three presentation paths

| Situation | Required work | Forbidden work |
| --- | --- | --- |
| Normal visible launch | Measure font and panel, derive cells, use shared grid setup, start and paint as today | Changing ordinary profile, restore or assistant startup semantics |
| First attach after headless start | Prepare destination-local resources. After commit, bind graphics, interactivity and automation, restore retained definitions and invalidate the entire screen | Assuming a previous swap chain, clearing the grid, replaying text or calling `Start` |
| Attach after detach or device loss | Reuse valid resources or recreate them, rebind the destination dispatcher, key bindings, HWND and view callbacks | Sending queued old-view input or restoring a stale location |

A prepared view cannot resize the grid. On commit use the last valid cell size
until the destination has a valid measurement. At equal size request a complete
redraw without a synthetic resize. With unchanged settings, active screen and
scroll position, a silent fixture must show the same cells and cursor state;
this is not pixel equality across fonts. A hidden but bound tab may paint later.

At a different size, serialize resize with parsing, reserve growth, apply the
new dimensions to the terminal and ConPTY and report the effective size.
[UserResize](../../../src/cascadia/TerminalCore/Terminal.cpp#L326) can reflow
history or resize the alternate screen destructively. Never promise rollback
by resizing twice. If only one side changes, mark size inconsistent, suspend
size-dependent input and observations, reconcile to one known size or report
an explicit I/O failure. Do not publish the requested size as synchronized
until both sides agree. A retained final screen has no application to redraw
it: present its original cells with scrolling or clipping, not a destructive
resize of the saved grid.

In M1.2d the [private grid resize](../../../src/cascadia/TerminalControl/ControlCore.cpp#L876)
is a qualification path, not a view binding. The test owner serializes it
with startup and close; never run the synchronous signal write on a UI thread.
Check `TransportEnd` as well as connection state: a reader can already have
published EOF while its state notification waits for the terminal lock.
Reflow under that lock, then release it before submitting the resize signal.
Reject reentrant input and another resize during submission. Hold protocol
replies under the existing deferred-byte and character limits until handoff.
Failure after local mutation fences input and prevents a complete final
screen. A successful [signal write](../../../src/winconpty/winconpty.cpp#L288)
does not prove the application observed the dimensions. The native fixture
checks its console size and completes a cursor-position round trip separately.

On detach, fence input, resize and automation callbacks, end focus reporting
as appropriate, release page-bound resources and preserve the last valid size.
While unbound, application output cannot cause a clipboard write, focus
request, window creation, permission decision or replay of deferred UI effects
on attach. Keep logical title and mode updates. Cell queries use the live grid;
report protocol-defined virtual metrics where specified, otherwise use real
metrics or a documented unsupported response. Do not invent DPI.

### Cold-bind entry checks for M2

The emergency list is a reader of terminal state, **not** the first interactive
view. Keep these source-level constraints in the first silent-grid experiment:

1. A candidate must not even construct a [TermControl over live content](../../../src/cascadia/TerminalControl/TermControl.cpp#L280)
   before commit. That constructor changes contrast, subscribes to live events
   and wires ordinary layout initialization. Calling `Prepare` and suppressing
   the last paint would still have observable effects. A failed candidate must
   never run the [owned close path](../../../src/cascadia/TerminalControl/TermControl.cpp#L3049).
2. Neither ordinary branch of [layout initialization](../../../src/cascadia/TerminalControl/TermControl.cpp#L1561)
   is a cold bind. Creation initializes the grid and can call `Start`; reattach
   expects existing presentation resources. After commit initialize graphics
   and [interactivity](../../../src/cascadia/TerminalControl/ControlInteractivity.cpp#L130)
   for the retained core without either creating the grid or starting a client.
   [Enabling paint](../../../src/cascadia/TerminalControl/ControlCore.cpp#L1205)
   alone does nothing without a render engine.
3. Instrument the [tab insertion path](../../../src/cascadia/TerminalApp/TabManagement.cpp#L484)
   for work queued before publication. Revalidate the exact destination and
   view generation after every yield. Recovery-only islands are never valid
   attach targets. Prove that abandoning a candidate has no live-core effects
   and that a committed bind shows the existing cells while the client is silent.

### B2: a same-size first presentation

The [instrumented host](../../../src/cascadia/ut_app/HeadlessContent/ColdBindHost.h)
uses a real `TerminalPage`, `Tab` and `Pane`, but its test `IPaneContent`
initially owns just an empty XAML grid. It has no launch recipe, focus action
or terminal to close. Drop the first candidate before insertion. For the
second, stage the inert leaf with `_InitializeTab` in the background rather
than invoking `_CreateNewTabFromPane` and its shell integration work. Check the
hosting HWND and process, window number, original selected tab, tab index and
identity, root pane and leaf before commit. This is a one-window fixture,
not a general layout revision tracker or a promise that tab-strip observers
cannot see a staged tab.

Only after commit and generation resolution may the test construct a borrowed
`TermControl`, assign the owner HWND and select the tab. The [cold branch](../../../src/cascadia/TerminalControl/TermControl.cpp#L1603)
initializes interactivity and XAML appearance without reapplying the profile
to the live terminal. The [presentation initializer](../../../src/cascadia/TerminalControl/ControlCore.cpp#L1118)
requires the original dispatcher, a live managed grid and a measured viewport
with the **same cell count in each dimension**. Resolve the font and validate
size before registering Atlas with the logical renderer. Registration restores
retained glyph definitions. Invalidate the full frame even if the parser is
idle. Do not call `Terminal::Create`, `UserResize` or `Start` here. A size
refusal at this point is a **postcommit** error. Detach explicitly; do not
pretend that the claim was never committed.

On test detach, invalidate the binding, clear HWND ownership, revoke the
control subscriptions, stop UIA delivery and join the renderer before taking
the grid lock. Remove the engine under that lock and release it outside. A
queued swap-chain handoff must not republish the old handle after detach.
Reattachment needs new dispatcher callbacks and is deliberately not admitted
through the first-bind initializer. A different-size or interactive view
needs its own resize, input, focus, automation and teardown qualification.

### B3: same-size reattachment in another window

The [two-window test](12-validation-and-proof.md#b3-cross-window-reattachment)
separates the lifetime of the client from three shorter lifetimes:

- The owner invalidates A's binding before detaching its control. B claims a
  new destination on the same dispatcher. Each control captures its own
  binding, not the latest value in the test host.
- [Detach](../../../src/cascadia/TerminalControl/ControlCore.cpp#L499) invalidates
  dispatcher callbacks before teardown. Release the shared callback lock
  before joining timers: an output callback may already hold the grid lock.
  A queued idle notification or a delayed [paste](../../../src/cascadia/TerminalControl/ControlCore.cpp#L2246)
  must not follow the retained core to B. Paste also captures the original
  connection and its generation. This does not cancel an admitted pipe write.
- After joining A's renderer, retire its swap-chain generation. The separate
  [reattach entry](../../../src/cascadia/TerminalControl/ControlCore.cpp#L1123)
  validates the measured cell count, installs a new engine and fresh callbacks,
  then invalidates the whole frame. Never copy A's panel handle or ask the
  client to redraw.

### B4: resize before reattachment

The [reflow probe](12-validation-and-proof.md#b4-measured-reflow) uses the
same two destinations as B3 but separates three events:

1. **Measurement.** After committing B, select its empty leaf. Measure its
   actual XAML size in physical pixels using the destination DPI and a 1 × 1
   cell measurement. The fixed profile has no padding or scrollbar. Require
   80 × 25 whole cells. No borrowed control or live Atlas engine exists yet.
2. **Resize and confirmation.** Ask the [owner](08-system-architecture.md#resize-lifetime)
   to run `ResizeGrid` on a worker, keeping the binding pinned. Its return
   value describes submission, not delivery. The
   test client checks its own console window and sends a cursor query without
   moving the cursor or printing the marker again. Only a reply describing
   the wrapped position opens the next barrier.
3. **Presentation.** Recheck B's binding and layout. Use the same strict
   reattachment path as B3 on the now-resized grid. A changed panel can still
   fail presentation. Detach explicitly at the **new** size; never try to
   restore a previous layout by issuing a compensating resize.

The client acknowledgement is a test oracle, not a requirement that arbitrary
applications implement a handshake. The probe does not enable live resizing
or input in the normal application.

### Retiring a borrowed engine

The UI automation engine belongs to [ControlInteractivity](../../../src/cascadia/TerminalControl/ControlInteractivity.cpp),
not to the last reference to `ControlCore`. An output callback or a retained
page may keep the core alive after its control is gone. Member destruction
order cannot prove that the renderer has stopped calling UIA.

- The [renderer](../../../src/renderer/base/renderer.cpp) publishes membership
  changes under the console lock. The paint thread uses the same frame list
  for drawing, unlocked presentation and the next frame wait. A late UIA
  registration joins at the next frame boundary. No engine lock spans a
  device wait or automation callback.
- Join the paint worker **outside** the terminal lock before unlinking a
  borrowed engine. Disable and release the engine before releasing its peer.
  Detach, Close, replacement and final interactivity release use the same
  retirement rule. A hot replacement resumes painting only if it was enabled.
- Close ends painting even when another reference pins the core. Device
  recovery on the paint thread resumes the existing worker without acquiring
  the thread-start lock that shutdown may hold while joining it.

[Lifetime tests](12-validation-and-proof.md#ts4c-pane-commands) check a
retained core after close and registration during an in-flight presentation.

### U3: live viewport sizing

The opt-in shell uses the same [owner lease](08-system-architecture.md#resize-lifetime)
and terminal resize as B4. An installed view can also resize without throwing
away its control, focus, Atlas engine or binding. The stages are distinct:

1. **Measure on the dispatcher.** After commit, let the borrowed control fill
   its pane. Read the [SwapChainPanel](../../../src/cascadia/TerminalControl/TermControl.cpp)
   after padding, scrollbar and header layout. Round each DIP extent times
   the composition scale to physical pixels. Resolve the same font as Atlas
   and take only whole cells. A cold measurement does not publish an engine.
   A zero, sub-cell or unloaded panel must not shrink the shell. Hide,
   inactive tabs, minimization and detach retain the last submitted size.
2. **Apply one measurement.** A pixel-only change updates the target, not
   ConPTY. A cell change creates a single-use [ticket](../../../src/cascadia/TerminalControl/HeadlessResize.h).
   Only its dimensions travel with the ticket. A later measurement, size or
   scale notification, unload or detach revokes that proposal. After one
   in-flight resize, read the current panel again instead of draining a queue
   of stale rectangles. No UI object is needed by the worker.
3. **Reflow and submit.** Under the terminal lock, validate the ticket, run
   `UserResize` with the existing peak reservation and update the mounted
   engine's pixel extent. Drop the lock before signaling ConPTY. During the
   unlocked handoff an already interactive view shares the ordered, bounded
   deferred reply batch for typed input and focus reports. The cold path
   still rejects input. A failed handoff is not repaired by a second resize.
4. **Qualify the result.** First activation remeasures and still requires the
   exact retained grid. Only a successful post-panel `Present1` with matching
   target pixels and viewport cells qualifies the interactive frame. No
   manual terminal text or pixels are sampled. The [shell test](12-validation-and-proof.md#u3-measured-powershell-viewport)
   separately reads the client's own `WindowWidth` and `WindowHeight`.

The sealed result uses the recorded grid's dimensions and wrap flags. It is
never reflowed to fit the text viewer, even after a windowless exit.

### B6: gestures belong to a view

Keep the grid's actual scroll position and VT mouse modes across detach, but
not an unfinished drag, touch anchor, click sequence or fractional wheel
movement. [Detach](../../../src/cascadia/TerminalControl/ControlInteractivity.cpp#L78)
clears that transient state. Stop selection auto-scroll before giving up the
control. A queued timer tick or [direct wheel callback](../../../src/cascadia/TerminalControl/TermControl.cpp#L2460)
can outlive its XAML subscriptions and must not act on the successor.

The [fixed round trip](12-validation-and-proof.md#b6-fixed-interaction-round-trip)
checks two distinct destinations for a wheel event. Shift+wheel scrolls the
view locally. With mouse reporting enabled, an unmodified wheel instead sends
the event to the application at the measured cell. Verify both the viewport
and the native client's receipt, not just the return value of an event handler.

### B7: focus across tab switches and detach

Tab selection, XAML keyboard focus, the Text Services Framework (TSF) provider
and VT focus reporting are distinct. The [focus probe](12-validation-and-proof.md#b7-focus-and-selection)
checks each one. The XAML island can switch tabs before the terminal's
25 ms debounced focus callback runs. Cancelling a queued loss without
balancing an already delivered gain leaves the core focused while unbound:
the next gain can then be suppressed as a duplicate.

On managed [core detach](../../../src/cascadia/TerminalControl/ControlCore.cpp#L499),
retire the old callback generation and join its focus timer outside the grid
and shared-state locks. Report loss through the existing focus transition;
`Terminal::FocusChanged` suppresses redundant reports. On [view detach](../../../src/cascadia/TerminalControl/TermControl.cpp#L3093),
release the old TSF provider before the control can outlive its binding.
`Unfocus` compares the provider, so late cleanup cannot clear its successor.
An unresolved composition is not a successful handoff. In the [B8 pad](12-validation-and-proof.md#b8-hands-on-input-pad)
the action buttons do not request focus. Refuse a busy detach both on click
and on delivery. Flush an already completed TSF edit only for the current
provider and revalidate the binding before removal. Never save a pending
request to detach after the user finishes composing.

### Manual presentation after reopening

The B8 and [B9](12-validation-and-proof.md#b9-background-list) pads do not use
the B2 glyph probe on user input. They require a successful `Present1` begun
**after** XAML installed the panel handle. The first submission can precede
that assignment or return `DXGI_STATUS_OCCLUDED`. Preserve that first result;
while the exact view is selected, visible and not minimized, request a full
redraw of the same engine on a later dispatcher tick. Validate the presentation
cookie and renderer identity again before redrawing. Do not retry an actual
failure or wait indefinitely. The fixed B2–B7 probes still check their first
submission, not a later redraw.

## Deterministic oracle

Start at **120 × 40** with default origin and margins. Send the following VT
bytes from a fixture with VT processing enabled and input echo and line mode
disabled. `ESC` denotes a single escape character.

```text
ESC[2J ESC[3;5H ABCDE ESC[3;7H xy ESC[6n
```

Spaces above separate tokens and are not sent. Expect row 3, columns 5–9 to
read `ABxyE`, the cursor at row 3, column 9, and exactly one `ESC[3;9R`
response (VT coordinates are one-based). Stop at the boundary for the gate:

- **G1:** assert cells and replies against a recording connection **before**
  any layout. Also exercise alternate-screen entry/exit, wide and combining
  characters, split parser input and a scrolled viewport. No UI attach here.
- **G2:** repeat with the native fixture. It confirms the reply over a separate
  test channel and stays silent. Also split UTF-8 across reads and send a burst
  larger than the pipe buffer with a final marker. No presentation required.
- **G3:** attach that silent fixture at identical dimensions. Compare the first
  presented grid without asking the fixture to redraw. Only this gate requires
  a working first attach.
