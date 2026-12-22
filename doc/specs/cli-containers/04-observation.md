# P1/P2: observation and input

[Overview](README.md) · [Connected I/O](05-connected-io.md)

**Goal:** let an authorized caller distinguish what the user sees, what the
terminal received, and what the process did. None of these alone establishes
that an application task succeeded.

## Read surfaces

| Surface | Proposed semantics |
| --- | --- |
| P1 inspect | Current pane, location, generation, root process, title, cwd if known and state. Distinguish unknown, starting, running, exited, failed and closed. Report the source of optional progress; never infer an agent result. |
| P1 screen | The visible viewport at capture time, including scroll offset, or the active alternate screen. Not the last N lines of the main buffer. Preserve blank rows, Unicode and wrap information needed to interpret the snapshot. |
| P1 history | Bounded primary-buffer scrollback with line/byte limits, truncation and explicit wrap policy. A shell prompt extent is a separate optional source; no silent fallback when marks are missing. |
| P1 lifecycle | Changes in binding, process state, location, title, cwd or layout. Initial state plus ordered changes must cover short-lived processes as well as interactive ones. |
| P2 live output | Opt-in, generation-bound copy of future terminal output. Declare the representation (e.g. VT bytes). It is not a stream of screen snapshots, separate stdout and stderr, or application events. |

## Subscription contract

1. Authorize a concrete scope. Return a snapshot and cursor with no unreported
   gap between them. A consumer may subscribe to lifecycle by logical pane or
   to output by exact generation. Close output on replacement; do not follow
   a new process automatically.
2. Each event identifies its stream, pane, generation and sequence. Order is
   per stream, not global. Supply the current window and tab for routing.
   A duplicate sequence is not a second transition. A gap, stale cursor or
   server restart requires explicit resynchronization.
3. Keep output and lifecycle delivery independent. A slow viewer gets a
   bounded queue and explicit gap or disconnect. Never stall ConPTY, UI or
   command cancellation waiting for it. Lifecycle consumers must be able to
   reconcile a missed exit with a retained outcome or explicit `unknown`.
4. Unsubscribe, pane close or authority revocation stops delivery. Never send
   private output over a global event broadcast. A diagnostic log must not
   contain terminal text, task prompts, private messages or environment values.

Example lifecycle for a retained pane (illustrative, not a wire encoding):

```text
cursor 12  P2/1  started       root_pid=4312
cursor 13  P2/1  moved         window=9
cursor 14  P2/1  exited        exit_code=0
cursor 15  P2/2  starting      replaced_generation=1
cursor 16  P2/2  started       root_pid=5810
```

## Input is a separate permission

Observing output must not grant input. Literal text and named keys are
separate operations: `C-c` as text sends three literal characters,
whereas the named key sends Ctrl+C. Submission is explicit. Specify newline
normalization and paste behavior; never append Enter just because output looks
like a prompt. Reject input to an exited, replaced or unverified target.
A delivery acknowledgement only confirms acceptance by the terminal, not that
the CLI executed it. Avoid input broadcast and never use automated keystrokes
to approve a permission prompt.

A user steering a native TUI types directly in that TUI. A structured action
from a human or an agent goes to the [recipient scheduler](00-agent-interaction.md),
not through the terminal input stream. A rendered status, visible prompt or
successful keystroke is not evidence that guidance was consumed. A viewer
cannot turn an observation into a message just by replaying it.

## Review examples

- Scroll back ten rows, then run a full-screen program. Verify viewport,
  history and live output differ as described; old prompts are not current.
- A subscriber is slow while the worker emits large bursts and exits. Input
  remains responsive, the exit is observable and dropped output is detectable.
- A viewer reconnects after replacement. It can discover the new generation
  if authorized, but cannot continue reading or typing on its old grant.
