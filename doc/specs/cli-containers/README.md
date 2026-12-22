# Attachable terminals in Intelligent Terminal

**Draft for discussion. No implementation or new public API is included.**

**A terminal is independent of its presentation.** Start a shell, a build or
an agent once. Show it in a pane now, later, or never. Detach the view and
the program continues. Reattach to the same screen, not a replay of its log.

```text
Application  <---->  Terminal  <---->  View (optional)
TUI behavior         VT and grid       pane in a tab
```

Here, “container” means an interactive terminal, not a sandbox or an agent
runtime. Headless is the same terminal with **zero attached views**, not a
second execution engine. The initial scope is one Terminal process and at most
one attached view per terminal. No new daemon is required. A live terminal
does not survive the exit of the Terminal process.

Start with [the terminal and its view](attachable-terminals.md) and
[agent interaction and scheduling](00-agent-interaction.md). A user showing
or hiding a worker must not change who receives its result or wake the model.

**[Technical roadmap: M1–M5](07-technical-roadmap.md)** — prove a live grid
without layout, attach it to a view, then expose the round trip through
`wtcli`. Application and ecosystem integrations build on that platform.

## Two examples

1. **Fire-and-forget.** A build tool starts a test runner headless, receives
   its `session_id` and exits. The user opens the running tests in a split,
   detaches, then checks the same terminal's final output in a new tab if
   retained. No new test run is started.
2. **Connected.** A coding agent starts a worker. The user can steer it from
   its pane while the worker can ask the parent a question. The parent receives
   the result through the application protocol. Finishing a task does not have
   to end the conversation, exit the CLI, or close the pane.

A server-backed application may already have created the worker. In that case
start **one client attached to that session**, not another worker with the
same prompt. The local terminal hosts the client, not the remote execution.

## Architecture at a glance

![Current layout-dependent startup and three gaps: headless grid initialization, lookup without a pane and attaching one terminal at a time](architecture.svg)

[Open the vector diagram](architecture.svg) · [中文大图 (PNG)](architecture.zh-CN.png)

The top strip shows today's startup dependency. The diagram below it maps the
[reviewed baselines](06-review.md) to the proposed first round trip. Reuse
means a building block exists, not that the end-to-end behavior is working.

```text
Presentation    Human <-> pane / native TUI or structured controls
                                       | input and state
Communication   Parent <-> scoped session endpoint / inbox <-> human controls
                                       | typed intents and receipts
Scheduling      Recipient runtime: answer a wait, steer, queue, start or stop

Control         Authorized caller -> wtcli -> WT Protocol -> terminal content
View binding    Terminal content <-> TermControl in a window/tab, if attached
```

This diagram shows responsibilities, not a required process tree. In the
stdio-only case an adapter owns the worker's pipes and provides the human UI.
There is no requirement for a new broker or for application data to pass
through the Terminal UI thread.

- **Terminal** owns the logical screen, process evidence and optional view.
  Terminal operations address a connection; agent messages address a conversation.
- **The agent framework** owns delegation, task state and completion. The
  recipient runtime orders human and agent actions for each session. Steer is
  one possible scheduling action, not the transport or the default for results.
- **Adapters** bind authorized endpoints to views, report supported actions and
  translate them into a particular provider protocol. A terminal address alone
  grants no read, write or process-control authority.

Do not conflate a background tab (attached but not selected), a headless
terminal (no attached view), and a fire-and-forget launch (no ongoing caller
required). A connected parent can exchange application messages while the
terminal has no view. A fire-and-forget CLI can still use its own mailbox.

## Reading order and scope

| Priority | Contract | Question for review |
| --- | --- | --- |
| P0 | [Attachable terminals](attachable-terminals.md) | How does a full-screen application keep working without a view? |
| P0 | [Agent interaction and scheduling](00-agent-interaction.md) | What is shown, what is sent, and when does the receiving agent act? |
| P0 | [Launch and receipts](01-launch.md) | What exactly may the caller conclude when creation returns? |
| P0 | [Identity and lifecycle](02-identity-and-lifecycle.md) | What survives a move, exit, restart or replacement? |
| P1 | [Layout and focus](03-layout.md) | Can a second caller arrange workers without stealing input? |
| P0–P2 | [Observation and input](04-observation.md) | Which snapshots, events and streams are safe to consume? |
| P0 design / P2 optional transport | [Connected I/O](05-connected-io.md) | Which interface carries each interaction, and who owns the streams? |
| Review | [Evidence and decision gates](06-review.md) | What must be decided or demonstrated before each step? |

P0 reviews both the terminal contract and the agent interaction contract. A plain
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
