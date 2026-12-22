# P0: launch and receipts

[Overview](README.md) · [Identity and lifecycle](02-identity-and-lifecycle.md)

**Goal:** one request starts one program in the specified place. A short-lived
caller can hand the returned address to a later authorized invocation without
remaining in the process tree. Background placement and detached lifetime are
separate options.

## Proposed request

```json
{
  "request_id": "launch-17",
  "source": { "pane_id": "P1", "generation": 3 },
  "placement": { "kind": "split", "direction": "right", "fraction": 0.4 },
  "focus": false,
  "lifetime": "detached",
  "execution": { "kind": "host" },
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
| Source and target | A split requires an exact eligible source pane. A new tab targets an explicit window or the source's owning window. Reject conflicting, missing or stale targets. Never use the first, most recent or currently focused window as a substitute. |
| Placement | `split` or `tab`. A split specifies a direction and optional fraction of space for the **new** pane, strictly between 0 and 1. Default half. Reject split-only fields on a tab. No space means no split. |
| Focus | Default false for the new contract. The source is a layout anchor, not necessarily the active pane. See [focus guarantees](03-layout.md). |
| Execution | Select the host or an explicit WSL distribution. Validate the executable, profile and cwd in that execution context. Unsupported distributions or launch types fail explicitly. Do not infer WSL from a path or switch back to host. |
| Program | Executable plus ordered argument vector, not shell text. Preserve empty arguments, spaces, Unicode, quotes and trailing backslashes for supported launchers. Script and shell invocation must be explicit. Do not reinterpret a legacy command string as argv. |
| Working directory | Same rules for splits and tabs. Use an explicit absolute directory or the trusted source cwd if known and compatible. If neither is available, require the caller to choose. Do not use another pane's cwd. |
| Environment | Apply policy-approved additions, replacements and removals to this launch only. Null removes a key. Respect host key comparison rules. Reserved Terminal routing, identity and private channel values cannot be supplied by the caller. Do not dump the parent's environment into a new pane. |
| Title | Optional display label, not identity. Never use the task prompt or full command line as its default. |

The trusted integration supplies the source binding and request identity, not
model-generated text. Validate before approval; after approval revalidate the
same binding and placement at execution. Denial, cancellation or a changed
source must not produce a child. If the approval flow cannot express the action,
return unsupported; do not fall back to typing a command into another shell.

## What success means

```json
{
  "request_id": "launch-17",
  "pane_id": "P2",
  "generation": 1,
  "connection_id": "d560a453-a344-4015-abac-0abc8816ecfb",
  "window_id": 7,
  "tab_id": 2,
  "launch": "started",
  "root_pid": 4312
}
```

- `started` proves the pane was installed in the intended layout and the root
  process was created for that generation. The ID is returned by the owner,
  never guessed by diffing two lists. The root may be a launcher, not its child.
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
- Detached ownership transfers to Terminal on commit. After that, the launcher
  may exit without cancelling the child. An address is still subject to the
  pane's close policy. Receipt metadata travels separately from worker output.

### Separate launch from session readiness

For a cooperating agent, establish the return route before assigning work.
A process receipt identifies the pane, not a conversation. Require the
[session binding and advertised actions](00-agent-interaction.md) before
sending a structured prompt. If a native framework already dispatched the
assignment, attach only; never send it a second time during registration.

## Caller decisions after a reply

| Outcome | What the caller can do next |
| --- | --- |
| Started | Store the handle, inspect or focus it later, and optionally wait for this generation. Application readiness needs a separate signal. |
| Pending | Query the same request ID. Do not allocate a second pane. |
| Rejected | No mutation. Distinguish invalid input, unsupported capability, denial, stale source and insufficient space. Change the request or get fresh approval before trying again. |
| Failed after acceptance | Report the failing stage and whether an owned diagnostic pane remains. Do not mistake a retained failed slot for a running worker. |
| Unknown | Reconcile against the original owner. If evidence has expired, tell the user that work may have run; never silently repeat it. |

For one-shot machine clients, return one structured outcome on stdout and put
human diagnostics on stderr. A nonzero exit must distinguish a failed or
indeterminate launch from a successfully started program's *later* exit.
[Connected stdio](05-connected-io.md) needs a separate control path instead.

## Review examples

1. Launch from window A while typing in B. The runner receives exactly the
   requested argv, cwd and environment. Closing the launcher does not stop it.
2. Request a split too small for both panes. No success ID, no switch to a
   tab, no abandoned process. A subsequent request can still split normally.
3. Lose the first reply, retry once and inspect the original operation. Only
   one child ran. A retry with a different executable is rejected.
4. Close or replace the source while approval is pending. Approval cannot
   authorize the replacement. Logs contain neither arguments nor env values.
