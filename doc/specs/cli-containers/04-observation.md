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

Example lifecycle for one terminal (S1 abbreviates the connection GUID):

```text
cursor 12  S1  started    root_pid=4312 attached=false
cursor 13  S1  attached   window=7 tab=2
cursor 14  S1  detached
cursor 15  S1  exited     exit_code=0 retained=true
cursor 16  S1  attached   window=9 tab=0 read_only=true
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
