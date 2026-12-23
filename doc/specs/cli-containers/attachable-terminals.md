# P0: a terminal can run without a view

[Overview](README.md) · [Launch](01-launch.md) · [Identity and lifecycle](02-identity-and-lifecycle.md)

**Proposal:** choose how to host a program at launch. Choose when and where to
show it later. A user can show a running build or interactive agent in a split,
detach it, and show it again in another window without a second launch, a second
prompt, or a break in the parent application's communication.

## Application, terminal, view

```text
Application  <---- ConPTY ---->  Terminal content  <---->  View (0 or 1)
  TUI logic                      VT parser, screen,        TermControl in
  and actions                    cursor, modes, history    a pane or tab
                                         ^
                                         | scoped inspection and control
                                  Programmatic caller
```

- **Application:** decides what to display, how to lay out its TUI in the
  available cells, and what input means. A shell is one application, not a
  prerequisite. An editor or agent can be the program launched directly.
- **Terminal:** interprets the output, maintains the logical screen and history,
  answers supported terminal queries and carries input back to the application.
  This work continues even if nobody is watching.
- **View:** presents that screen using a window's font, DPI and renderer and
  routes human input. Detaching the view must not destroy the terminal.
  [Explicit close](08-system-architecture.md#three-different-retention-rules)
  is a different operation. A programmatic observer is not a second
  interactive view or a resize owner.

Think of a browser's live page and its tab, not an HTML file and a screenshot.
The visible control is replaceable; the state that determines the next frame
is not. Unlike a browser DOM, a terminal grid does not identify application
widgets, permission prompts or successful agent results.

**Headless** means zero attached interactive views. An unselected tab, a
minimized window and a hidden assistant are not headless launches. Attaching
changes presentation, not the process or who is authorized to steer an agent.
Size and focus changes can still be observable to the TUI.

## What tmux demonstrates

The relevant precedent is the server's ownership of a logical screen, not the
spelling of tmux commands. For example, in a tmux environment:

```sh
tmux new-session -d -s review -x 120 -y 40 'vim'
tmux capture-pane -p -t review:
tmux attach-session -t review
# Detach the client with the default prefix Ctrl+B, then d. Attach again later.
```

1. [Detached creation][tm-create] selects a size and starts work without
   attaching the initiating client. A [tmux pane][tm-pane] has its own screen
   and PTY even when the session has no attached clients.
2. In [the PTY read callback][tm-read], forwarding output to control clients
   is conditional. Parsing the pane output is **outside** that client loop.
   [The parser][tm-parse] updates the virtual screen, not just a log of bytes.
3. On [client attachment][tm-attach] the server can recalculate sizes and
   request a redraw. [Redraw][tm-redraw] reads the pane's current screen.
   It need not replay all historical output or relaunch the application.

A tmux client attaches to a **session**; tmux retains its windows and logical
panes. Our proposed unit is an individual terminal's content. We do not need
its exact object hierarchy, a separate server process or multiple writers.
[Control mode](https://github.com/tmux/tmux/wiki/Control-Mode) exposes terminal
operations and output, not the program's original stdout/stderr pair or an
agent messaging protocol.

## One terminal, many placements over time

| User action | What changes | What must survive |
| --- | --- | --- |
| Start headless | Initialize a grid and start the connection with no tab, split or focus change. | A discoverable terminal and its launch receipt. |
| Show in a split | Bind a view at an explicit anchor. Resize to its measured cells and paint current state. | Same content, connection and running program. |
| Detach | Remove the view and its input/resize ownership. Keep the last valid grid size. | Screen updates, terminal replies, bounded history and parent communication. |
| Show in a new tab | Claim that content again and bind a new control. | Work done while detached, including cursor movement and overwritten cells. |
| Inspect after exit | If retained, display final state and exit evidence read-only. | No automatic restart. If released, report unavailable. |

Discovery must include authorized terminals with **no** location. A user can
choose Show in tab, Show in split, Detach or Close terminal. A caller can list,
inspect, capture, wait and request authorized input by `session_id` without
opening a view. A shell command inside an existing shell does not automatically
get its own terminal. Independently attachable work must be hosted that way
from the start.

The [first profile](08-system-architecture.md) starts headless and treats
placement as a separate request. A failed attach must not change the launch
outcome. [Grid initialization](10-headless-rendering.md) and the [view
transaction](09-state-machines.md) describe what happens before and after
commit, including first attach without a previous swap chain.

For example, these are logical operations, not existing CLI flags:

```text
R = issue(program, placement=headless, grid=120x40)
save(R)                          -> retained by the logical caller
S = execute(R)                   -> started, session_id=S
inspect(S)                       -> running, attached=false
attach(S, splitRightOf=anchor)   -> same S, attached=true
detach(S)                        -> same S, attached=false
attach(S, newTabIn=window)       -> same S, attached=true
```

Two distinctions matter:

- **Attach a terminal** binds a view to live content. **Attach an application
  client** can launch a new local client for a server-owned conversation.
  **Resume** can create a new process from history. Never silently substitute
  one for another, or try to adopt an arbitrary PID.
- A program launched on redirected pipes has no native terminal screen to
  recover. Its output can have a viewer or an application-specific frontend;
  see [connected I/O](05-connected-io.md). Headless ConPTY is not pipe capture.

## Reuse before adding abstractions

The fork already has [content registration and lookup][wt-content],
[detach and reattach hooks][wt-detach] and [control creation from existing
content][wt-attach]. Extend those lifetimes instead of adding an execution
manager, a new public execution ID or a second terminal emulator.

The missing step is **first initialization without layout**. Today
[TermControl][wt-start] waits for nonzero panel dimensions before starting a
new connection. [ControlCore][wt-grid] derives the grid from the renderer and
font. Separate grid initialization in cells from first paint. Install the
[output and reply path][wt-output] before starting the program. A first attach
to already-running content must initialize presentation only, not reset the
grid or start the connection twice. Lookups must also work without walking a
[visible pane tree][wt-query]. These are design requirements, not claims that
the existing reparenting path supports a permanently absent control.

The [current baseline](06-review.md#baseline-do-not-confuse-cli-syntax-with-guarantees)
supports keeping a **whole tab** running. That retains its tree after a visible
launch; it is not a cold headless start. Reuse its ownership and rollback rules,
not the tree itself. Never separately claim a member of a retained group. The
historical fork links below predate the current baseline.

## Review cases

- Start with no view at 120 × 40. A fixture writes a line, overwrites part
  using cursor motion, queries the cursor and waits. Confirm its reply and
  capture the final cells **before the first attach**. Attach at the
  same size. The first paint must match without further fixture output.
- While detached, produce more data than an OS pipe buffer, switch to the
  alternate screen and wait for input. Reattach twice at different sizes.
  Verify continued draining, bounded history, mode preservation, one active
  input target and no duplicate process. A normal resize-driven redraw is OK.
- Race two attaches, fail a split during layout and close the destination
  window mid-attach. At most one view wins. Failed requests must not lose the
  content, launch another program or steal focus.
- Detach does not answer an existing application question. It stays pending
  until resolved, cancelled or expired. A new external operation with no
  [trusted approval surface](11-protocol-and-authorization.md#authorization-lifecycle)
  is unavailable, not queued for execution on the next attach.

[tm-create]: https://github.com/tmux/tmux/blob/24721d98e6f292a1d28fcf4818139cb7869d1cd4/cmd-new-session.c#L254-L348
[tm-pane]: https://github.com/tmux/tmux/blob/24721d98e6f292a1d28fcf4818139cb7869d1cd4/window.c#L1623-L1625
[tm-read]: https://github.com/tmux/tmux/blob/24721d98e6f292a1d28fcf4818139cb7869d1cd4/window.c#L1828-L1852
[tm-parse]: https://github.com/tmux/tmux/blob/24721d98e6f292a1d28fcf4818139cb7869d1cd4/input.c#L1066-L1105
[tm-attach]: https://github.com/tmux/tmux/blob/24721d98e6f292a1d28fcf4818139cb7869d1cd4/server-client.c#L417-L455
[tm-redraw]: https://github.com/tmux/tmux/blob/24721d98e6f292a1d28fcf4818139cb7869d1cd4/screen-redraw.c#L1408-L1422
[wt-content]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalApp/ContentManager.cpp#L24-L58
[wt-detach]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalControl/ControlCore.cpp#L285-L309
[wt-attach]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalApp/TerminalPage.cpp#L7728-L7753
[wt-start]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalControl/TermControl.cpp#L1371-L1418
[wt-grid]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalControl/ControlCore.cpp#L373-L443
[wt-output]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalControl/ControlCore.cpp#L2289-L2318
[wt-query]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L273-L300
