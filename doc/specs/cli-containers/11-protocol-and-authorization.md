# M0: authority, launch and reconciliation

[Launch contract](01-launch.md) · [Identity](02-identity-and-lifecycle.md) · [Security model](../../security-model.md)

**Decision:** a later invocation may find the same terminal without inheriting
the launcher's privileges. The first external profile requires an explicit
local grant. Unattended cross-invocation delegation is a different capability,
not an assumption about processes running as the same Windows user.

## Authorization lifecycle

1. **Discover support, not authority.** Negotiate a versioned feature profile
   and effective limits. The [existing COM surface](../../../src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp#L732)
   lists methods; a method name is not a guarantee of target, lifetime or
   authorization semantics. Unknown required fields, older peers or an absent
   owner yield `unsupported` or `unavailable` before mutation. No retry using
   legacy commands with weaker semantics.
2. **Bind the request.** The owner validates the caller context, exact operation,
   normalized inputs, source and destination before asking for approval. A
   trusted local UI shows the action, affected content and scope; the user can
   select the intended terminal there without first exposing a global list to
   the caller. Bind approval to a pending request and its verified live return
   channel. The requesting application cannot supply the approver identity.
3. **Issue narrowly.** The owner records the approved subject or channel, owner
   incarnation, exact target incarnation or new launch recipe, permitted actions,
   expiry and revocation state. A launch is single-use. A read or observation
   grant lasts at most for that approved channel and deadline. Neither the
   result nor a `session_id` carries an implicit grant for another invocation.
4. **Apply and revoke.** Recheck authorization at the last reversible point and
   before returning private data. On expiry, channel loss or revocation, stop
   subscriptions, discard pending deliveries and invalidate uncommitted actions.
   The creation handoff commits independent ownership, even if the caller
   disappears before the success receipt. Losing the owner invalidates all
   grants. Changes of view do not expand them.
5. **Return later.** A new CLI invocation gets a fresh approval for the exact
   read, attach, input, wait or close. A query for a lost receipt can be approved
   against the original operation; it does not authorize a new launch. If the
   owner cannot verify the caller binding or present a trusted approval, deny
   the operation. Never treat a GUID, PID, executable name or `WT_COM_CLSID` as
   a credential.

With zero windows, a new external invocation cannot assume a usable approval
surface. If none is available, return unavailable without disclosing content,
creating a window or retaining an action for automatic execution. The user can
[open the local management list](08-system-architecture.md#recoverability-without-a-tray-icon)
and make a fresh decision. Opening that list approves nothing.

For WTA, the [session MCP and owning helper](../../../tools/wta/AGENTS.md)
remain the action and confirmation path. Bind to the exact ACP session and
owning window/tab context. If that path cannot represent a proposed action,
return `unsupported`, not an alternate route. Acceptance of a proposal is
not proof of process creation. A detached view never supplies approval.

| Scope | Boundary |
| --- | --- |
| Launch | One immutable recipe, placement and lifetime. No rights over other content. |
| Inspect / wait | Approved metadata and connection outcome, not screen text, environment or history. Discovery returns only approved records. |
| Read / subscribe | Named data surface and connection. History, events and future output require their own declared coverage. |
| Input | One approved operation on a writable target in the selected [unbound interval](04-observation.md#input-across-a-view-change). Not implied by read, attachment or parenthood. |
| Attach / detach | Exact binding and destination, including permission to change that layout. Showing content also requires permission to disclose it there. |
| Replace / close | Separate destructive actions. Closing a view is not authority to replace a process or cancel remote work. |

**Compatibility gate:** ordinary panes keep their existing semantics. Managed
content must obey the same access decisions through every projection, including
when attached: legacy enumeration, capture, input, focus, close, subscriptions,
layout persistence and diagnostics. Do not export private records through an
unfiltered legacy event. If an old surface cannot enforce this distinction,
exclude managed records there or withhold the new profile. This is a design
requirement, not a claim that current COM activation provides that boundary.
The authenticated channel, trusted approval UX and coverage of legacy surfaces
require review and integration evidence **before M3 is advertised**.

## One launch decision, not exactly-once execution

### The logical caller keeps the reference

If `wtcli` obtains R1 privately, starts work and dies before writing stdout,
its parent cannot tell that run from a failed invocation. A new `wtcli` could
allocate R2 for the same work. Atomic claims on R1 and R2 would both succeed.

Use **two explicit phases** in the first profile. `issue`, `execute` and `query`
below are logical operations, not new flags. The owner identifies an operation
by a non-reused reference scoped to its incarnation. It is neither an execution
address nor a grant. The logical caller is the human or framework making the
launch decision, not the disposable CLI process.

```text
Caller                 short-lived transport       same Terminal owner
issue(recipe)     -->  wtcli #1               -->  reserve R1, no launch
save R1           <--  stdout                 <--  issued(R1)
execute(R1)       -->  wtcli #2               -->  approve, claim, hand off once
                       [reply lost]
query(R1)         -->  wtcli #3               -->  independently authorize read
original outcome  <--  stdout                 <--  no process creation
```

1. Issue records a validated immutable recipe and expected source, not permission
   to run. The issuer returns the reference and exits without executing. Losing
   this reply can waste an expiring slot; it cannot start work. Store the
   reference outside the transport **before** execution. A caller unable to do
   that cannot offer automatic recovery. Never deduplicate by command text:
   identical test runs may have been requested intentionally.
2. Execute requires the original reference and a current approval for that
   recipe. Repeated fields must match. Only the first successful claim advances.
   If the channel dies after claim but before handoff, reject the operation
   permanently once cancellation wins. After handoff the owner finishes recording
   the outcome even with no remaining recipient.
3. On lost reply, query first with fresh authority. `issued` permits an explicit
   execute of **that reference**; `pending` permits another query only. A
   terminal disposition is replayed without mutation. An unavailable owner,
   missing reference or lost caller state cannot justify a fresh launch. Report
   uncertainty and require a new decision. Never send the old request to a new
   owner or silently combine issue and execute inside a retrying CLI.

A future single-call binding needs an equivalent stable caller-held operation
identity and expiry rules. Without those, do not advertise it.

### Owner record transitions

```text
issued -> claimed -> creation authorized -> started or failed after acceptance
   |         |                 |
   +---------+-> rejected      +-> uncertain evidence: reconcile, never relaunch
```

- Bind the record to owner incarnation, expected context and immutable request.
  Normalize defaults once; include executable, ordered arguments, cwd, environment
  changes, placement, target and lifetime. Compare the same logical inputs on
  retries without re-resolving a different focused pane. Keep private inputs
  out of diagnostics. Different inputs conflict; unauthorized queries disclose
  no outcome.
- Only an atomic `issued → claimed` transition admits work. Concurrent duplicates
  observe `pending` or the saved outcome. Authorization must still hold at the
  creation handoff. Rejection is terminal for this operation. A new attempt
  after rejection requires a new decision. A caller's wait timeout does not
  release the claim. If the CLI then exits, apply the channel-loss rule at the
  handoff boundary. Neither outcome makes a claimed record executable again.
- Resolve the launch outcome once, separately from later exit, removal or
  display events. A process that ran and exited immediately may have a successful
  launch and a nonzero exit. If creation may have happened but setup failed,
  disclose the stage, known process evidence, cleanup status and any retained
  content. Never represent it as a rejection with zero side effects.
- Expire unused issues and completed receipts under the [resource policy](08-system-architecture.md).
  **Execution never inserts a missing record.** An expired or prior-owner
  reference is unavailable or `unknown`, not permission to run. No infinite
  tombstone set is required. A later authorized caller may reconcile the
  original outcome but must make an explicit new decision to run again.

Thus, if the owner serializes claims and only the winning claim can reach the
single creation handoff, duplicate requests cannot create a second root.
This does not give exactly-once application side effects, cross-crash recovery
or a guarantee that every accepted request reaches creation.

### Other mutations

Bind each input, attach, detach or close decision to a single-use operation and
its expected state too. A repeated attach after the user detached returns the
original disposition, not another view. A repeated Enter is not a second key.
For input, report acceptance to the connection writer separately from any known
write error. If delivery is uncertain, return `unknown`; do not infer execution
from a screen change. Local emergency close and quit must remain available
without allocating protocol records.

## Evidence is not interchangeable

| Observation | Safe conclusion | Not established |
| --- | --- | --- |
| Root created and I/O initialized | `started` for headless; capture PID at creation when available | Still running, prompt ready, provider ready or successful task |
| Root process signaled | Root exit and, if available, its code | Last console client disconnected or final bytes consumed |
| Terminal stream ended | No further normal output from that stream | Root exited or descendants stopped |
| Final grid sealed | Last parsed state with `complete` or explicit `incomplete` drain status | Application result or permission to restart |
| Drain deadline with no safe snapshot | `incomplete`, reason and screen unavailable | A readable final grid or completed resource cleanup |
| Owner lost or outcome expired | Evidence unavailable | No work ran |

`query(request_id)` reconciles an operation. `wait(session_id)` follows the
original connection to finalization, not a shell prompt. A build may outlive
its launch receipt: receipt expiry does not cancel a running connection or
prevent a separately authorized lookup. Conversely, a saved launch receipt
cannot recreate an expired grid or prove an exit code. For a registered wait,
order finalization against removal: if finalization wins, preserve that wait's
outcome for authorized delivery even if the screen is subsequently released;
if removal wins, report removal. A waiter does not pin the screen. Return the
available facts separately, including unknown root status.
Surface removal, replacement, timeout, cancellation and owner loss distinctly.
Do not block connection finalization forever on a root that detached from its
console. [Disconnect](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp#L700)
resets the original process handles. The [private launch evidence](../../../src/cascadia/TerminalConnection/ConptyLaunch.h)
keeps the root PID and a limited wait/query handle independently of that reset.
The handle is never a protocol result. Neither this evidence nor the
[existing exit tests](../../../src/cascadia/LocalTests_TerminalApp/TabTests.cpp#L6608)
prove owner registration or the issue/execute/reconcile contract.
