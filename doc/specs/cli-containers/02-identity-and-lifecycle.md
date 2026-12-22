# P0: pane identity and process lifecycle

[Overview](README.md) · [Launch contract](01-launch.md)

**Goal:** a caller can find the same pane after tab reorder, move or process
replacement. A delayed operation must never affect a different process.

## Address versus instance

| Identifier | Meaning and lifetime |
| --- | --- |
| Logical `pane_id` | Opaque, server-assigned address of a terminal leaf. Stable across supported moves and replacements. Never reused for another leaf within a server lifetime. |
| `generation` | Monotonically increasing incarnation of the process binding in that pane. Use the pair `(pane_id, generation)` for process operations. |
| `connection_id` | Current Terminal connection GUID. Existing `wtcli` creation JSON calls this `session_id`. Existing `WT_SESSION`, event fields and GUID targets retain their original meaning. |
| Location | Owning window and tab, reported as a snapshot. Tab indices may change. Keep the trusted stable tab and window routing context internally. |
| `root_pid` | Evidence for the launched process, not a permanent ID. PIDs can be reused. Unknown is not zero, and absence of evidence is not an exit. |
| `parent_pane_id` | Optional historical source, not OS parentage, an authorization grant or a cascade-close rule. The parent may be gone. |

The new handle belongs to a versioned contract. Do not silently change existing
`pane_id` event payloads or reuse an application conversation ID as a target.
A process can discover its own logical address by resolving its connection in
its authorized scope. Impersonating an environment value must not grant access.

[Agent endpoints](00-agent-interaction.md) have their own lifetime. The
relationship between a view and an endpoint is a binding, not identity:
closing a view need not stop the session, and a CLI may switch conversations
without replacing its process. In either direction, invalidate the old view's
pending controls before binding it to another conversation.

## Operations and transitions

```text
create -> starting -> running -> exited (retained) -> close
                |          |                  |
                v          +---- replace -----+--> starting (next generation)
              failed (retained or removed according to policy)
```

- **Inspect** returns the current binding, location, process state and exit
  code if known. **Focus** addresses the logical pane. Neither reparents the
  process. Process-directed input, termination, replacement and automatic
  cleanup must include the expected generation and current authority.
- **Wait** binds to one generation. It reports exit, replacement, removal,
  timeout or loss of evidence. It does not start waiting for a successor.
- **Terminate and retain** stops the owned execution but keeps its pane for
  diagnostics. **Close** removes that pane. The initial contract must say which
  process tree can be stopped; it must never terminate unrelated executables
  by name. Root exit alone need not imply the console has no clients.
- **Respawn** installs a new launch in the same slot. **Restart** is respawn
  using a still-valid authorized launch recipe, not a captured command line.
  Reject a running target unless explicit replacement was authorized. Preserve
  layout, title override and focus policy. Never emulate with close plus split.
- **Move** updates the route, not the handle. A move or ownership transfer in
  progress must serialize with mutations or reject them. If a move cannot
  preserve a verified binding, invalidate it. A closed or restored pane never
  inherits stale control rights from a previous server instance.

## Replacement boundary

1. Validate scope, expected generation, launch spec and current target. If
   validation fails, leave the old process and binding unchanged.
2. Serialize replacement with close and input. Once the old binding is retired,
   invalidate its writers and generation-bound readers, then advance the
   generation. Pane-level lifecycle observers can see the change. Reject
   requests aimed at the old generation even while the new one is starting.
3. Publish the new connection and actual launch result. If startup fails after
   retirement, keep a visible failed slot with no live PID. Do not claim that
   the old process is still running or silently relaunch it.
4. Attribute late exit or output only to the retired generation. A successful
   replacement does not transfer application identity, approvals, environment
   overrides or private channels unless separately authorized.

## Review examples

- Close the first of three siblings and move the last one to another window.
  The middle pane remains independently addressable; no lookup uses position.
- A caller replaces `P2/1` with `P2/2`, then receives a late `P2/1` exit and
  a queued `P2/1` close. Neither changes `P2/2`. A concurrent second replacement
  using generation 1 loses without launching another process.
- Close the launcher of a detached worker. The worker stays open. Close a
  viewer of server-owned work. Report the viewer exit, not application success
  or cancellation; remote semantics belong to the application.
