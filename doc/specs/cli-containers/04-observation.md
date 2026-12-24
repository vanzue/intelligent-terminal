# Observation and input

[Overview](README.md) · [Connected I/O](05-connected-io.md)

**Goal:** let an authorized caller distinguish what the user sees, what the
terminal received, and what the process did. None of these alone establishes
that an application task succeeded.

## Read surfaces

| Surface | Proposed semantics |
| --- | --- |
| P0 inspect | Current `session_id`, attachment, location if attached, grid size, root process and connection state. Distinguish unknown from an exit. Do not infer an agent result. |
| P1 screen | The terminal's active grid, including the alternate screen when active, even before a view exists. A separate viewport request includes the attached user's scroll offset and is unavailable without a view. Neither is the last N lines of a raw log. Preserve blank rows, Unicode and wrapping. |
| P1 history | Bounded primary-buffer scrollback with line/byte limits, truncation and explicit wrap policy. A shell prompt extent is a separate optional source; no silent fallback when marks are missing. |
| P1 lifecycle | Changes in binding, process state, location, title, cwd or layout. Initial state plus ordered changes must cover short-lived processes as well as interactive ones. |
| P2 live output | Opt-in, connection-bound copy of future terminal output. Declare the representation (e.g. VT bytes). It is not a stream of screen snapshots, separate stdout and stderr, or application events. |

The first profile includes inspect, the active screen and bounded wait. A
screen sample names its connection and grid revision, dimensions, active buffer,
cursor and row boundaries. Read one consistent set of cells including blank
rows, continuation cells and wrap flags; never truncate half a character. Use
zero-based cell coordinates here, not the one-based VT reply convention. A
sample during synchronized output identifies a frame in progress. Root exit
alone does not make a sample final. During drain return a nonfinal revision;
after the [finalization barrier](10-headless-rendering.md#finalization-barrier)
return the sealed revision with `complete` or `incomplete` and a reason for
incomplete output. A location change must not splice together two samples.
History, viewport, event subscriptions and future output are separately negotiated.

### Internal final-screen copy

The [private interface](../../../src/cascadia/TerminalControl/HeadlessControl.h)
returns `E_PENDING` before sealing. After sealing it returns one immutable
[logical text screen](../../../src/cascadia/TerminalControl/FinalScreen.h) for
that connection, or an explicit error. Each row supplies its readable width,
wrap flag and UTF-16 boundaries. For column `i` take `[offset[i], offset[i+1])`;
equal offsets denote the continuation of a wide glyph, not a blank. The leading
cell owns the complete grapheme. Blank cells contain spaces. Readable width
can be less than the grid width, for example on a double-width line.

The revision counts parsed output batches and the final seal within this
connection. It is not an event-stream cursor. This copy excludes scrollback,
attributes, palette and images; it cannot replace the retained terminal for
rendering. It is neither a public capture operation nor a live subscription.

### Active grid versus visible rows

Read the active buffer and its [mutable bounds](../../../src/cascadia/TerminalCore/Terminal.cpp#L1112)
under the same lock as the cursor and revision. A renderer's
[`GetViewport()`](../../../src/cascadia/TerminalCore/terminalrenderdata.cpp#L11)
uses the user's [visible offset](../../../src/cascadia/TerminalCore/Terminal.cpp#L1167).
It is not the origin for active-grid capture. For example, after ten lines of
scrollback, scroll up three rows: the visible origin moves by three but the
active origin and active-relative cursor do not. The alternate screen uses
its own size and zero origin even while main-buffer reflow is deferred.

Return a copy, not a reference into the live buffer. If a drain deadline leaves
no safely sealed prefix, return `incomplete` with screen unavailable. Never
synthesize a blank grid or substitute an earlier viewport.

## Subscription contract

1. Authorize a concrete scope. Return a snapshot and cursor with no unreported
   gap between them. A connection subscription follows the same `session_id`
   through attach, detach and move. End it on replacement; never follow a
   new process automatically.
2. Each event identifies its stream, `session_id` and sequence. Order is per
   stream, not global. Supply the current window and tab only when attached.
   A duplicate sequence is not a second transition. A gap, stale cursor or
   server restart requires explicit resynchronization.
3. Keep output and lifecycle delivery independent. A slow viewer gets a
   bounded queue and explicit gap or disconnect. Never stall ConPTY, UI or
   command cancellation waiting for it. Lifecycle consumers must be able to
   reconcile a missed exit with a retained outcome or explicit `unknown`.
4. Unsubscribe, terminal close or authority revocation stops delivery. Never send
   private output over a global event broadcast. A diagnostic log must not
   contain terminal text, task prompts, private messages or environment values.

Example lifecycle for one terminal (S1 abbreviates the connection GUID).
Root exit can also arrive later or remain unknown:

```text
cursor 12  S1  started    root_pid=4312 attached=false
cursor 13  S1  attached   window=7 tab=2
cursor 14  S1  detached
cursor 15  S1  root_exited   exit_code=0
cursor 16  S1  stream_ended
cursor 17  S1  finalized     drain=complete retained=true
cursor 18  S1  attached      window=9 tab=0 read_only=true
```

## Input is a separate permission

Observing output must not grant input. Literal text and named keys are
separate operations: `C-c` as text sends three literal characters,
whereas the named key sends Ctrl+C. Submission is explicit. Specify newline
normalization and paste behavior; never append Enter just because output looks
like a prompt. Reject input to an exited, replaced or unverified target. An
independently authorized writer may address a running headless terminal;
detaching a view does not give an observer permission to type.
A delivery acknowledgement only confirms acceptance by the terminal, not that
the CLI executed it. Avoid input broadcast and never use automated keystrokes
to approve a permission prompt.

For the first profile automated input is **detached only**. Accept an explicit
literal or a supported named key, not both. Literal input does not synthesize
Enter, interpret key names or normalize newlines; reject control characters
and multiline paste in this profile. Submission is a separately requested
Enter key. Reject unsupported keys rather than forwarding their names. The
[legacy input path](../../../src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L924)
normalizes line endings and is not the new literal contract.

### Input across a view change

Bind an automated request to the exact connection **and the unbound interval
in which it was selected**, before waiting for approval. Reuse the internal
view generation, including while no view exists. Advance it at each committed
attach and detach. A check for `attached=false` alone would allow a delayed
Enter to submit text edited by a human during an intervening attachment.

Serialize the last reversible write decision with claim and publication. While
a claim is outstanding, return busy for a competing write; do not queue it for
later. An aborted claim alone does not change the interval. Recheck the grant,
request disposition and interval at application. A previously rejected request
does not become executable again. Settle already issued writes before enabling
human input or fail the claim by its deadline. Never resend uncertain input.

Already issued text may still be in the application buffer: neither attach nor
detach erases a partial command. New automated input after human use requires
a fresh decision, not a continuation of an earlier input sequence. Terminal
replies are protocol traffic, not an automated writer grant. An extension
allowing concurrent writers must specify arbitration first.

A user steering a native TUI types directly in that TUI. A structured action
from a human or an agent goes to the [recipient scheduler](00-agent-interaction.md),
not through the terminal input stream. A rendered status, visible prompt or
successful keystroke is not evidence that guidance was consumed. A viewer
cannot turn an observation into a message just by replaying it.

## Review examples

- Scroll back ten rows. The viewport and active grid can differ. Detach:
  the viewport becomes unavailable, but the grid and history remain readable
  within the caller's scope.
- A subscriber is slow while the worker emits large bursts and exits. Input
  remains responsive, the exit is observable and dropped output is detectable.
- A viewer reconnects after replacement. It can discover the new connection
  if authorized, but cannot continue reading or typing on its old grant.
