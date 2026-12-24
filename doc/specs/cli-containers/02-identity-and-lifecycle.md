# P0: terminal identity and lifecycle

[Overview](README.md) · [Attachable terminals](attachable-terminals.md) · [Launch](01-launch.md)

**Goal:** address the same terminal before it has a view, through repeated
attach/detach and across a tab move. Never deliver a delayed operation to a
replacement process. Do this without a second public ID for execution.

## Which identity answers which question?

| Question | Reuse | Scope |
| --- | --- | --- |
| What should a caller address? | `session_id`, the connection GUID used by `wtcli` and `WT_SESSION` | The current connection in the authorized live Terminal instance, including its retained outcome. Unchanged by view changes. |
| Which content should the UI rebind? | `ContentId` | Internal, process-local key in `ContentManager`. Identifies the retained core across controls and can survive connection replacement. Not a persistent public handle. |
| Where is it displayed? | Window, tab and pane location | Optional snapshot. A tab index can change and a closed window's number can be reassigned. Do not route by a remembered position. |
| Is this still the approved destination? | Owner and window incarnations, plus the [placement context](03-layout.md#destination-identity) | Captured before waiting. A recreated window is a different target even with the same numeric ID and initial layout revision. |
| What program started? | Root process handle and PID | Evidence for that launch, not identity. A shell may have many children; PIDs can be reused. |
| Which conversation receives a message? | [Application endpoint](00-agent-interaction.md) | Provider-owned. One process can switch conversations; a server conversation can outlive a local client. |

The fork already distinguishes [moving live content from persisting a session][move].
[Content IDs][id] are local counters. A [connection GUID][guid] can be supplied
by settings, so it is not proof of continuity across restore. Resolve a target
inside the caller's authorized owner, check the actual connection binding at
commit and invalidate outstanding operations on replacement or owner loss.
Fence connection callbacks with the original incarnation and UI callbacks
with the original view generation. Callers need not manage internal counters.
Never authorize a request using an ID alone. Existing GUID arguments and
`pane_id` event meanings do not change.

## Two independent dimensions

| Connection outcome | View attached | No view attached |
| --- | --- | --- |
| Running | Interactive terminal in a pane | Headless terminal, still processing I/O |
| Finalized, grid retained | Sealed screen visible read-only | Sealed screen available for later inspection |
| Failed, evidence retained | Diagnostics, not a restart prompt | Authorized failure evidence without a view |

Use the existing connection state and process evidence; these rows are not a
new state enum. The [M0 transitions](09-state-machines.md) also cover pending
claims, retirement and the gap between disconnection and final output. The
[owner policy](08-system-architecture.md) defines window close, explicit quit,
resource limits and release. A starting process is not ready for input.
A root exit alone need not end the connection. A drain deadline can leave
only failure evidence, not an attachable grid. When content is released,
the address no longer resolves. Never recreate a process from history alone.

### Final content is not a restart prompt

For managed content, **natural exit does not request pane close**. Override
[profile auto-close](../../../src/cascadia/TerminalApp/TerminalPaneContent.cpp#L260)
for this lifecycle only. Fence queued close events from the old view. At stream
end stop accepting human and programmatic input; while draining, wait for the
[finalization barrier](10-headless-rendering.md#finalization-barrier). If a view
is already bound, keep it read-only. An unbound final grid can be shown under
the same policy. Neither path starts another application.

Guard the [Enter and Ctrl+D shortcuts](../../../src/cascadia/TerminalControl/ControlCore.cpp#L1182)
before dispatch, not only at the connection writer. On a final managed view,
Enter cannot restart and Ctrl+D cannot release content. Allow scrolling,
selection, authorized copy, detach and explicit close. A new launch requires
a fresh decision. Apply ordinary profile behavior to unmanaged panes as before.

## What each operation changes

| Operation | Content | Connection | View |
| --- | --- | --- | --- |
| Start headless | Create and retain | Start once | None |
| Attach | Reuse | Same | Bind to a new tab or split |
| Detach | Retain | Same | Remove only the binding |
| Move | Reuse | Same | Update location and event routing |
| Restart / respawn | Reuse | Replace; return the new `session_id` | Preserve current placement or stay headless |
| Terminate and retain | Keep for inspection | Stop the authorized target | Preserve current presentation, read-only |
| Close terminal | Release | Shut down if still owned | Remove any attached view |

**Inspect** reports connection and presentation separately. **Focus** selects
an existing view; it does not invent a destination for a headless terminal.
**Wait** follows the original connection through view changes. It reports
finalization and available exit evidence, replacement, removal, timeout,
cancellation or loss of evidence, never a successor's result.
Root exit alone does not prove that the console has no remaining clients.
Only stop an owned process tree, never unrelated executables by name. Existing
tab close, pane close and whole-tab retention keep their own policies. Detach
is a distinct, explicit operation, not a new interpretation of Close.

### Attaching without duplicating

Reserve the retained content for one destination, verify the layout anchor and
permission, then commit the binding. A second attach reports already attached
or busy; it never steals the view. A precommit failure releases only that
reservation. A [postcommit display failure](09-state-machines.md#a-view-transaction-is-not-a-process-transaction)
does not undo the placement decision. Do not use a fallback launch. Serialize
close, move and replacement with that claim. Update the trusted owning tab
and window route at commit. Stop input and resize callbacks
from the old view before a new one can write. Losing a view does not revoke a
separately authorized programmatic observer.

### Replacing without retargeting

Replacement is **not in the first profile**. Do not route a managed restart
through a legacy path with different semantics. A future replacement must
clear the old grid, history, terminal modes, pending writes, private channels
and grants before admitting the new application. Old waiters receive a bounded
outcome, never access to the new screen. Do not replace a live process unless
ownership and shutdown of the intended execution can be established.

Restart reuses a valid authorized launch recipe; respawn supplies a new one.
Reject a running target unless explicit replacement was authorized.
Use the existing [connection replacement path][restart] as a starting point,
not close plus split. Check the expected connection before retiring it. If
validation fails, leave it alone. Once retired, reject its queued input,
close requests and late exit events against the successor. Require a fresh
binding and fresh authority for the new process. If startup fails after
retirement, report failure, not a live predecessor. Never transfer private
channels or assume application identity survived.

A tmux adapter may keep a stable `%42` alias for content whose connection
changes from S1 to S2. Update that scoped mapping only on confirmed replacement.
A native caller targeting S1 must not silently operate on S2. Retain no control
rights across Terminal process exit, even if restored content uses the same GUID.

## Review examples

- Reorder tabs and move a split to another window. Reattach the original
  content by its connection address, never by the old tab index.
- Race two replacements for S1. Only one launches S2. A delayed close or exit
  for S1 cannot stop S2, change its status, or redirect input to it.
- Detach while a user is typing, then attach in another window. A queued
  resize or input callback from the first view must not affect the second.

[move]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalApp/TerminalPaneContent.cpp#L129-L145
[id]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalControl/ControlInteractivity.cpp#L28-L47
[guid]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalConnection/ConptyConnection.cpp#L294-L359
[restart]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalApp/TerminalPage.cpp#L8167-L8184
