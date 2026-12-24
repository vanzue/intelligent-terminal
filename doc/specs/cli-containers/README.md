# Attachable terminals in Intelligent Terminal

**[G1 passed](12-validation-and-proof.md#m11-recording-connection); G2 is open.**
The [M1.2a native fixture](12-validation-and-proof.md#m12a-native-conpty) ran
through real ConPTY without a view. It verified structured CRT arguments,
creation evidence after fast exit, continued I/O after root exit and
[drain under backpressure](12-validation-and-proof.md#backpressure-cancellation-and-output-evidence).
The [M1.2b owner tests](12-validation-and-proof.md#m12b-handoff) use
`ContentManager` to retain and retire the same projected content without a
view. They cover [failure after root creation](12-validation-and-proof.md#reader-setup-failure-after-creation),
[sealed text screens, expiry and full-budget samples](12-validation-and-proof.md#retention-and-resource-samples).
The [M1.2c portable Debug preview](12-validation-and-proof.md#m12c-portable-preview)
now exercises the real window manager with a fixed native counter. The
[M1.2d native resize test](12-validation-and-proof.md#m12d-deferred-reflow)
checks that shrinking an alternate screen does not free the old primary's
budget. The [M1.2e recovery tests](12-validation-and-proof.md#m12e-local-recovery-loss)
block reopening the real preview executable and verify that existing work is
still manageable. M1.2f adds [matched recovery samples](12-validation-and-proof.md#m12f-recovery-resources)
and [limits on unfinished sequences and retained links](08-system-architecture.md#managed-output-limits).
[M1.2g](12-validation-and-proof.md#m12g-dec-page-capacity) charges DEC page
buffers only when allocated and includes temporary overlap during resize.
[M1.2h](12-validation-and-proof.md#m12h-decoded-images) limits decoded image
storage per terminal and across the owner, including copies and reallocation.
[M1.2i](12-validation-and-proof.md#m12i-variable-row-storage) accounts for
heap-backed row text and attributes. [B1](12-validation-and-proof.md#b1-owner-only-binding)
exercises exclusive claims, generation changes and retention in the real
owner with synthetic layout targets. [B2](12-validation-and-proof.md#b2-silent-first-frame)
uses a separate instrumented Debug build to show a silent retained grid in a
real tab and detach it without restarting the client. There is no input grant,
preview Attach button, general launch command or public protocol. Production
resource limits remain open.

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

## Try the local preview

Use the [staged executable](12-validation-and-proof.md#m12c-portable-preview),
not the installed app or a new build directory. In **Background terminals / Preview**:

1. Select **Start counter** and **Run 10s**. Note both session IDs. Neither
   counter opens a tab. The ordinary shell below the list is separate.
2. Close the window with **X**, wait about 15 seconds, then reopen **the same
   executable**. The long counter should have advanced with its original PID
   and session. The brief one should read **Finished · Counter 10**.
3. **Close** removes only that row and stops its program if still running.
   **Quit preview** asks before stopping all work. Try **Cancel** first.

The long counter runs for up to 15 minutes. Finished screens normally expire
10 minutes after sealing. A different portable directory starts a different
owner. This experiment does not recover work after the owner process dies.

If the launcher becomes inaccessible, the preview pauses new starts. With
no ordinary window left, **Background terminal recovery** appears without
starting another shell. Its **Close** buttons still work. **X** minimizes
this fallback; it goes away when the original route is available again or
there is nothing left to manage.

## M0: what must be true before implementation?

Start with the [ten end-to-end scenarios](15-scenario-walkthroughs.md) for the
user-visible outcomes. The [decision register](06-review.md#decision-register)
and [reverse review](14-design-resolutions.md) explain their constraints.

The first profile is deliberately narrow: a native Windows program starts
independently in an existing Terminal process. An authorized caller can inspect the live
grid, show it, detach it and wait for the original connection. Provider support
is optional. A hidden tab, replayed log or second launch does not qualify.

| Design question | Authoritative contract |
| --- | --- |
| Who owns a terminal with no window? What is bounded? | [System boundary, ownership and lifetime](08-system-architecture.md) |
| Which operation wins a race? What may be rolled back? | [State transitions and transactions](09-state-machines.md) |
| How can the first query and the first frame work without prior layout? | [The grid before first paint](10-headless-rendering.md) |
| How does a later caller get authority without launching twice? | [Authorization and reconciliation](11-protocol-and-authorization.md) |
| What follows from the design, and what still needs runtime evidence? | [Verification gates](12-validation-and-proof.md) and [reproducible ordering checks](13-interleavings.md) |
| What can the first change do, and where must it stop? | [M1.1 handoff](16-architecture-review.md#m11-handoff) |

The [M0–M5 roadmap](07-technical-roadmap.md) separates design review from
native, UI, protocol and provider qualification. Sections 00–05 also describe
optional extensions. When in doubt, the [first profile](08-system-architecture.md)
limits what may be advertised.

## Two examples

1. **Fire-and-forget.** A build tool saves a [request reference](11-protocol-and-authorization.md#the-logical-caller-keeps-the-reference),
   starts the test runner headless, receives its `session_id` and exits. The user
   opens the running tests in a split, detaches, then checks final output if
   retained. No new test run is started.
2. **Connected (extension).** A coding agent starts a worker. The user can steer it from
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
| Review | [Evidence and decision register](06-review.md) | Which decisions have a proposed answer, and what must still be demonstrated? |

P0 reviews both the terminal contract and the agent interaction contract. A plain
CLI needs no agent support to launch or inspect a process. Replacement is a
separate extension. An agent integration must say how it receives, schedules
and displays messages before claiming interactive support. P1 adds richer layout and observation. A new
transport is a separate P2 decision, not a prerequisite for that discussion.
Priorities are discussion order, not a release commitment. Contract examples
use proposed operation names and illustrative values, **not** runnable flags.

## Compatibility and authority

Keep [existing wtcli behavior](../../wtcli-commands.md) for ordinary panes and
preserve connection-based identifiers. Managed content must also satisfy the
[legacy compatibility gate](11-protocol-and-authorization.md#authorization-lifecycle).
New contracts must be discoverable through capabilities. Reject unsupported
semantics before mutation rather than ignoring fields or silently changing a
split into a tab. No global replacement of tmux, implicit
agent routing or changes to normal shell and assistant-pane behavior.

Follow the [Terminal security model](../../security-model.md). A request from a
WTA agent stays on the owning helper's confirmation-gated session action path;
a proposal accepted for review is **not** a launch receipt. External integrations
need explicit scoped authorization, not ambient trust from a GUID, environment
variable or command name. The draft does not enable any new integration by default.
