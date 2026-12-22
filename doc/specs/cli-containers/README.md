# CLI containers in Intelligent Terminal

**Draft for discussion. No implementation or new public API is included.**

A caller should be able to open a terminal for a program, get a reliable address
back, and exit. The user can see the program, switch to it and work with it.
If the caller stays connected, it can exchange messages with the program without
competing with the user's keyboard or parsing the screen for a final answer.

A **container** here is a logical terminal pane with a replaceable process. It is
not a sandbox, VM, background service, or agent session. A tab is a placement
choice: a new tab initially contains one addressable pane.

## Two examples

1. **Fire-and-forget.** A build tool starts a test runner to the right of its
   own pane while the user types in another window. It receives a pane handle
   and exits. The runner remains visible. A later authorized invocation of
   `wtcli` can locate the pane even after the user moves its tab.
2. **Connected.** A coding agent starts a worker. The user can steer it from
   its pane while the worker can ask the parent a question. The parent receives
   the result through the application protocol. Finishing a task does not have
   to end the conversation, exit the CLI, or close the pane.

A server-backed application may already have created the worker. In that case
start **one client attached to that session**, not another worker with the
same prompt. The pane owns the client, not the remote execution.

## Architecture at a glance

```text
Caller / adapter -> wtcli -> WT Protocol -> owning window and tab -> logical pane
                                                                        |
Human <-------------------- Terminal UI / ConPTY ----------------> interactive CLI
                                                                        |
Parent application <----- application protocol or private channel -------+
```

This diagram shows responsibilities, not a required process tree. In the
stdio-only case an adapter owns the worker's pipes and provides the human UI.
There is no requirement for a new broker or for application data to pass
through the Terminal UI thread.

- **Terminal** owns placement, identity, launch, process evidence, presentation,
  routing, and the lifetime of any transport it provides.
- **The caller or framework** owns delegation, models, prompts, task state,
  messages, permissions within its own tools, and the definition of completion.
- **Adapters** translate a particular CLI, RPC protocol or tmux dialect. They
  may use fewer capabilities than a full connected host. A pane handle alone
  grants no read, write or process-control authority.

Three choices are independent: who owns execution (the pane or an application
server), how long the launch caller stays (detached or connected), and who
owns I/O (TTY, TTY plus private channel, or redirected stdio plus frontend).
In particular, a detached CLI can still communicate through its own mailbox.

## Reading order and scope

| Priority | Contract | Question for review |
| --- | --- | --- |
| P0 | [Launch and receipts](01-launch.md) | What exactly may the caller conclude when creation returns? |
| P0 | [Identity and lifecycle](02-identity-and-lifecycle.md) | What survives a move, exit, restart or replacement? |
| P1 | [Layout and focus](03-layout.md) | Can a second caller arrange workers without stealing input? |
| P1 / P2 | [Observation and input](04-observation.md) | Which snapshots, events and streams are safe to consume? |
| P2 | [Connected I/O](05-connected-io.md) | How do the human and parent communicate concurrently? |
| Review | [Evidence and decision gates](06-review.md) | What must be decided or demonstrated before each step? |

P0 must stand alone: no tmux shim, agent plugin, stream reader or connected
parent is required to launch, inspect and replace a process. P1 adds richer
presentation and observation. P2 is optional and needs a concrete consumer.
Priorities are discussion order, not a release commitment. Contract examples
use proposed operation names and illustrative values, **not** runnable flags.

## Compatibility and authority

Keep [existing wtcli behavior](../../wtcli-commands.md) and connection-based
identifiers intact. New contracts must be discoverable through capabilities;
reject unsupported semantics before mutation rather than ignoring fields or
silently changing a split into a tab. No global replacement of tmux, implicit
agent routing or changes to normal shell and assistant-pane behavior.

Follow the [Terminal security model](../../security-model.md). A request from a
WTA agent stays on the owning helper's confirmation-gated session action path;
a proposal accepted for review is **not** a launch receipt. External integrations
need explicit scoped authorization, not ambient trust from a GUID, environment
variable or command name. The draft does not enable any new integration by default.
