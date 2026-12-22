# P0: launch and receipts

[Overview](README.md) · [Identity and lifecycle](02-identity-and-lifecycle.md)

**Goal:** one request starts one program in a terminal, with or without a
view. A short-lived caller can hand the returned address to a later authorized
invocation. [Attaching a view](attachable-terminals.md) is not another launch.

## Proposed request

```json
{
  "request_id": "launch-17",
  "placement": { "kind": "headless", "columns": 120, "rows": 40 },
  "lifetime": "independent",
  "backend": { "kind": "host" },
  "program": {
    "executable": "test-runner.exe",
    "args": ["--suite", "path with spaces", "", "中文"],
    "cwd": "C:\\src\\project",
    "env": { "RUN_LABEL": "review", "OLD_LABEL": null }
  },
  "title": "Review tests"
}
```

| Input | Proposed behavior |
| --- | --- |
| Headless placement | `headless` needs no layout target. Use a positive, bounded cell size (explicit or from trusted terminal defaults), never a zero-sized UI control. Reject focus and split-only options. Return the effective grid size. |
| Attached placement | `split` requires an exact eligible anchor by `session_id`. `tab` requires a target window or the source's owning window. Reject conflicting, missing or stale targets. A split specifies a direction and optional fraction for the new leaf, strictly between 0 and 1. Default half. No fallback to a different target. |
| Focus | Default false for a new attached view. A background tab still has a view. See [focus guarantees](03-layout.md). |
| Lifetime | `independent` lets the launcher exit. `connected` requires an agreed [parent protocol](05-connected-io.md). Either can start headless; detaching a view never disconnects a parent. |
| Backend | Select the host or an explicit WSL distribution. Validate the executable, profile and cwd in that execution context. Unsupported distributions or launch types fail explicitly. Do not infer WSL from a path or switch back to host. |
| Program | Executable plus ordered argument vector, not shell text. Preserve empty arguments, spaces, Unicode, quotes and trailing backslashes for supported launchers. Script and shell invocation must be explicit. Do not reinterpret a legacy command string as argv. |
| Working directory | Same rules for all placements. Use an explicit absolute directory or the trusted source cwd if known and compatible. If neither is available, require the caller to choose. Do not use another pane's cwd. |
| Environment | Apply policy-approved additions, replacements and removals to this launch only. Null removes a key. Respect host key comparison rules. Reserved Terminal routing, identity and private channel values cannot be supplied by the caller. Do not dump the parent's environment into a new pane. |
| Title | Optional display label, not identity. Never use the task prompt or full command line as its default. |

The trusted integration supplies the caller binding and request identity, not
model-generated text. Validate before approval; after approval revalidate the
same binding and requested placement at execution. Denial, cancellation or a
changed source must not produce a child. If the approval flow cannot express
the action, return unsupported; do not fall back to typing a command into
another shell.

## What success means

```json
{
  "request_id": "launch-17",
  "session_id": "d560a453-a344-4015-abac-0abc8816ecfb",
  "attached": false,
  "window_id": null,
  "tab_id": null,
  "size": { "columns": 120, "rows": 40 },
  "launch": "started",
  "root_pid": 4312
}
```

- `started` proves the terminal was registered, its I/O path initialized and
  the root process created. For `tab` or `split` it also proves installation
  in the requested layout. For `headless` the absence of a view is intentional,
  not a missing target. The owner returns the connection GUID; never guess it
  by diffing lists. The root may be a launcher, not its child.
- An asynchronous `pending` reply is not success. It carries the request ID;
  resolve it by query or event. Never invent a PID or use zero as proof. A
  caller requesting a synchronous receipt gets a bounded wait, not a wait for
  the application to accept input or finish a task.
- A fast exit still has a launch outcome and a separate exit outcome. An
  invalid executable, rejected split or failed initialization must not return
  a live handle. Clean up uninstalled resources. If a process could already
  have run, disclose that uncertainty rather than claiming zero side effects.
- A lost reply is not a reason to launch again. Within the same owner and
  authorization scope, replaying the same request ID and inputs returns the
  original operation's outcome, never a new process. Changed inputs conflict.
  If the owner can no longer reconcile the request, report `unknown` and
  require an explicit new decision. No cross-restart exactly-once promise.
- An independent launch transfers ownership to Terminal on commit. The
  launcher can exit without cancelling the child. Retention policy still
  applies. Receipt metadata travels separately from worker output.

### Separate launch from session readiness

For a cooperating agent, establish the return route before assigning work.
A process receipt identifies the terminal, not a conversation. Require the
[session binding and advertised actions](00-agent-interaction.md) before
sending a structured prompt. If a native framework already dispatched the
assignment, attach only; never send it a second time during registration.

## Caller decisions after a reply

| Outcome | What the caller can do next |
| --- | --- |
| Started | Store `session_id`, inspect the terminal, attach a view or wait for this connection. Application readiness needs a separate signal. |
| Pending | Query the same request ID. Do not start another process. |
| Rejected | No mutation. Distinguish invalid input, unsupported capability, denial, stale source and insufficient space. Change the request or get fresh approval before trying again. |
| Failed after acceptance | Report the failing stage and whether inspectable terminal content remains. A retained failure is not a running worker. |
| Unknown | Reconcile against the original owner. If evidence has expired, tell the user that work may have run; never silently repeat it. |

For one-shot machine clients, return one structured outcome on stdout and put
human diagnostics on stderr. A nonzero exit must distinguish a failed or
indeterminate launch from a successfully started program's *later* exit.
[Connected stdio](05-connected-io.md) needs a separate control path instead.

## Review examples

1. Launch a split from window A while typing in B. The runner receives exactly the
   requested argv, cwd and environment. Closing the launcher does not stop it.
2. Request a split too small for both panes. No success ID, no switch to a
   tab, no abandoned process. A subsequent request can still split normally.
3. Lose the first reply, retry once and inspect the original operation. Only
   one child ran. A retry with a different executable is rejected.
4. Close or replace the source while approval is pending. Approval cannot
   authorize the replacement. Logs contain neither arguments nor env values.
5. Launch headless, exit the caller, then attach to the returned `session_id`.
   The terminal grid was already live and no tab appeared during launch.
