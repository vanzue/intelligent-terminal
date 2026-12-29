# P0: launch and receipts

[Overview](README.md) · [Identity and lifecycle](02-identity-and-lifecycle.md)

**Goal:** one request starts one program in a terminal, with or without a
view. A short-lived caller can hand the returned address to a later authorized
invocation. [Attaching a view](attachable-terminals.md) is not another launch.

## Proposed request

The [first profile](08-system-architecture.md) supports **independent,
headless, native Windows** launch only. Attached launch, connected lifetime
and WSL below describe separately negotiated extensions. Unsupported options
are rejected before execution, including when only part of a request is
supported. An explicit later `attach` has its own outcome; it cannot undo a
committed launch.

This example is the **execute** request. The logical caller has already saved
`launch-17` from a separate [issue operation](11-protocol-and-authorization.md#the-logical-caller-keeps-the-reference).
A `wtcli` invocation is transport, not the owner of retry state.

```json
{
  "request_id": "launch-17",
  "placement": { "kind": "headless", "columns": 120, "rows": 40 },
  "lifetime": "independent",
  "backend": { "kind": "host" },
  "program": {
    "executable": "C:\\tools\\test-runner.exe",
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
| Working directory | Require an explicit absolute directory in the first profile. An extension may snapshot a compatible trusted source cwd at issue time. Never substitute the focused pane's cwd at execution. |
| Environment | Apply policy-approved additions, replacements and removals to this launch only. Null removes a key. Respect host key comparison rules. Reserved Terminal routing, identity and private channel values cannot be supplied by the caller. Do not dump the parent's environment into a new pane. |
| Title | Optional display label, not identity. Never use the task prompt or full command line as its default. |

For the first profile, require absolute host executable and working directory
paths. Qualify the Windows C runtime argument convention, not arbitrary custom
command-line parsers. Round-trip quotes, empty arguments and trailing backslashes
in a native fixture. Reject embedded NULs, duplicate environment keys under
host comparison, reserved overrides and unrepresentable requests. Use a trusted
host environment plus the approved changes; do not implicitly apply shell,
profile or WSL command rewriting.

### Structured native launch

Keep the executable, argument vector and cwd separate until the process creation
boundary. Supply the absolute executable explicitly; encode `argv[0]` and the
ordered arguments once using the qualified Windows C runtime convention. The
`args` array excludes `argv[0]`. A literal `%TEST_LABEL%` stays literal even
when the host or child environment defines `TEST_LABEL`. Do not route the
encoded line through [legacy environment expansion](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L364)
or [shell](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L209)
and [WSL rewriting](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L227).
Retain those behaviors for existing profile launches. Reject before handoff
if only the legacy path is available. Test the child-observed values, not the
string produced by the encoder.

The [internal experiment](../../../src/cascadia/TerminalConnection/NativeLaunch.h)
accepts drive-rooted Windows paths and CRT arguments. It snapshots the data,
regenerates a host environment and applies literal edits using ordinal,
case-insensitive keys. In the private string array, `NAME` removes a variable
and `NAME=` sets an empty value. This is not the wire encoding of `env`.
The owner supplies Terminal identity and routing. Rejecting known shell names
and non-`.exe` paths is a scope check, not validation of executable identity or
an authorization policy. The fixture remains a trusted test input.

The owner [issues a request reference](11-protocol-and-authorization.md) before
execution. Trusted bindings, not model-generated text, identify the caller.
Validate before approval and revalidate at the creation handoff. Denial,
cancellation or a changed required source before handoff must not produce a
child. After handoff, disclose possible execution and handle cancellation as a
separate stop request. If the approval flow cannot express the action, return
unsupported; do not fall back to typing a command into another shell.

### Separate fixed PowerShell workload (U2)

The normal structured native recipe still rejects `pwsh.exe`. In the
instrumented Debug DLL only, a distinct [lab selector](../../../src/cascadia/TerminalConnection/NativeLaunch.h)
accepts exactly two true Boolean fields: the managed transport choice and
the PowerShell workload choice. It accepts no executable, arguments, cwd,
environment or user command text. [The fixture](../../../src/cascadia/ut_app/HeadlessContent/ColdBindPowerShell.h)
checks the dedicated portable layout, resolves the standard PowerShell 7
installation and starts its own shell in `Workspace`. No PATH search or
fallback to a default terminal profile. There is no `wtcli` verb for this.

A fixed bootstrap prepares the interactive shell without loading user
profiles. It sets the **new console's** input and output to UTF-8 and turns
off PSReadLine history saving in that process. The manual and smoke modes
are separate. Only the latter defines the fixed probe functions and accepts
the test button sequence. Both use normal owner creation, not a wrapper
process or a series of one-shot PowerShell commands.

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
  resolve it by query or a separately negotiated event. A caller's wait deadline
  is not cancellation, but losing its required approval channel before handoff
  invalidates the uncommitted request. Never invent a PID or use zero as proof. A
  caller requesting a synchronous receipt gets a bounded wait, not a wait for
  the application to accept input or finish a task.
- A fast exit still has a launch outcome and a separate exit outcome. An
  invalid executable, rejected split or failed initialization must not return
  a live handle. Clean up uninstalled resources. If a process could already
  have run, disclose that uncertainty rather than claiming zero side effects.
- A lost execution reply is not a reason to allocate a new request. Reconcile
  by the saved reference. Once claimed, replay of the same authorized request
  returns pending or the original outcome, never another process. Changed
  inputs conflict.
  If the owner can no longer reconcile the request, report `unknown` and
  require an explicit new decision. No cross-restart exactly-once promise.
- Terminal reserves lifetime before handoff. Once committed, an independent
  launch survives the launcher's exit. The original receipt records placement
  at commit, not the current location. Use inspect for current facts.
  [Retention policy](08-system-architecture.md) still applies. Receipt metadata
  travels separately from worker output.

### Internal creation evidence

The [native connection](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L230)
supplies `lpApplicationName` explicitly. It records the PID at `CreateProcessW`
success and keeps a wait/query-only handle until explicit close, independent of
last-client disconnect. [LaunchEvidence](../../../src/cascadia/TerminalConnection/ConptyLaunch.h)
reports `E_PENDING` before startup settles, `S_OK` after reader setup, or the
startup HRESULT. It also records the last stage reached: `BeforeCreation`,
`ProcessCreated`, `StartingReader` or `Ready`. The PID and `ProcessCreated`
are recorded together before duplicating the process handle. A later failure
does not clear either the PID or the stage reached. `Ready` means the output
thread was created, not that the application is still running or accepts input.

A nonzero PID with an error means the program may have run. The owner returns
the failure evidence without publishing a content ID. Its release event tracks
resource cleanup, not root or process-tree exit. A process exit code is a
separate observation. This private one-shot connection cannot establish owner
registration, approval or logical request idempotency.

### Close during first-client connection

On the managed path, a private [static-library entry](../../../src/inc/ConptySession.h)
gives the matching side-by-side OpenConsole a single acknowledgement event.
[The host](../../../src/server/IoDispatchers.cpp) signals it **after** completing
the first console connection request. The terminal application does not inherit
this event. Neither the public pseudoconsole handle layout nor the public
creation methods change. This path requires the matching OpenConsole, not the
inbox fallback.

`CloseIndependent` still withdraws the record immediately. On the cleanup
worker, [CancelAndWait](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp)
keeps the reader and writer available for the initial device-attributes
exchange until attach is acknowledged or the reader ends. The wait consumes
the existing cancellation budget. It does not block launch or require a
prompt, first byte from the application or painted frame. A timeout is not
proof of process exit. See the [startup-close regression](12-validation-and-proof.md#u1-one-terminal-in-a-split-or-a-tab).

### Separate launch from session readiness

For a cooperating agent, establish the return route before assigning work.
A process receipt identifies the terminal, not a conversation. Require the
[session binding and advertised actions](00-agent-interaction.md) before
sending a structured prompt. If a native framework already dispatched the
assignment, attach only; never send it a second time during registration.

## Caller decisions after a reply

| Outcome | What the caller can do next |
| --- | --- |
| Issued | Save the operation reference outside the issuing invocation. No authority to launch or evidence of a process. Explicitly request execution using that reference. |
| Started | Store `session_id`, inspect the terminal, attach a view or wait for this connection. Application readiness needs a separate signal. |
| Pending | Query the same request ID. Do not start another process. |
| Rejected | No launch or placement effect. Distinguish invalid input, unsupported capability, denial, stale source and insufficient space. A rejected operation is terminal; a new attempt requires a new decision. |
| Failed after acceptance | Report the failing stage and whether inspectable terminal content remains. A retained failure is not a running worker. |
| Unknown | Reconcile against the original owner. If evidence has expired, tell the user that work may have run; never silently repeat it. |

For one-shot machine clients, return one structured outcome **per invocation**
(issue, execute or query) on stdout and put human diagnostics on stderr. A
nonzero exit must distinguish a failed or indeterminate launch from a
successfully started program's *later* exit.
[Connected stdio](05-connected-io.md) needs a separate control path instead.

## Review examples

1. Launch headless from window A while typing in B. The runner receives exactly
   the requested argv, cwd and environment. Closing the launcher does not stop it.
2. Request direct split launch. The first profile returns unsupported without
   starting anything. A future server advertising it must reject a split too
   small for both panes without a success ID, fallback tab or abandoned process.
   By contrast, failure to attach an existing terminal must leave it running.
3. Lose the issue reply: no child ran. Separately, lose `wtcli` after creation
   but before its stdout reply. Reconcile from a fresh invocation using the
   saved reference: one child ran. A changed executable conflicts.
4. Close or replace the source while approval is pending. Approval cannot
   authorize the replacement. Logs contain neither arguments nor env values.
5. Launch headless, exit the caller, then attach to the returned `session_id`.
   The terminal grid was already live and no tab appeared during launch.
