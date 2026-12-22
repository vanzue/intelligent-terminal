# CLI containers in Intelligent Terminal

**Draft for discussion. No implementation or new public API is included.**

A caller should be able to open a terminal for a program, get a reliable address
back, and exit. The user can see the program, switch to it and work with it.
If the caller stays connected, it can exchange messages with the program without
competing with the user's keyboard or parsing the screen for a final answer.

A **container** here is a logical terminal pane with a replaceable process. It is
not a sandbox, VM, background service, or agent session. A tab is a placement
choice: a new tab initially contains one addressable pane.

**Start with [agent interaction and scheduling](00-agent-interaction.md).**
When a worker asks its waiting parent a question and a person intervenes,
what does the worker do next? This is a first-review question even when the
answer uses an existing provider protocol and needs no new Terminal transport.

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
Presentation    Human <-> pane / native TUI or structured controls
                                       | input and state
Communication   Parent <-> scoped session endpoint / inbox <-> human controls
                                       | typed intents and receipts
Scheduling      Recipient runtime: answer a wait, steer, queue, start or stop

Pane control    Authorized caller -> wtcli -> WT Protocol -> owning window/tab
```

This diagram shows responsibilities, not a required process tree. In the
stdio-only case an adapter owns the worker's pipes and provides the human UI.
There is no requirement for a new broker or for application data to pass
through the Terminal UI thread.

- **Terminal** owns placement, process evidence and the human surface. Pane
  commands target a slot and generation. Session messages do not.
- **The agent framework** owns delegation, task state and completion. The
  recipient runtime orders human and agent actions for each session. Steer is
  one possible scheduling action, not the transport or the default for results.
- **Adapters** bind authorized endpoints to views, report supported actions and
  translate them into a particular provider protocol. A pane handle alone
  grants no read, write or process-control authority.

Three choices are independent: who owns execution (the pane or an application
server), how long the launch caller stays (detached or connected), and who
owns I/O (TTY, TTY plus private channel, or redirected stdio plus frontend).
In particular, a detached CLI can still communicate through its own mailbox.

## Reading order and scope

| Priority | Contract | Question for review |
| --- | --- | --- |
| P0 | [Agent interaction and scheduling](00-agent-interaction.md) | What is shown, what is sent, and when does the receiving agent act? |
| P0 | [Launch and receipts](01-launch.md) | What exactly may the caller conclude when creation returns? |
| P0 | [Identity and lifecycle](02-identity-and-lifecycle.md) | What survives a move, exit, restart or replacement? |
| P1 | [Layout and focus](03-layout.md) | Can a second caller arrange workers without stealing input? |
| P1 / P2 | [Observation and input](04-observation.md) | Which snapshots, events and streams are safe to consume? |
| P0 design / P2 optional transport | [Connected I/O](05-connected-io.md) | Which interface carries each interaction, and who owns the streams? |
| Review | [Evidence and decision gates](06-review.md) | What must be decided or demonstrated before each step? |

P0 reviews both the pane contract and the agent interaction contract. A plain
CLI needs no agent support to launch, inspect or replace a process. An agent
integration must say how it receives, schedules and displays messages before
claiming interactive support. P1 adds richer layout and observation. A new
transport is a separate P2 decision, not a prerequisite for that discussion.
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
