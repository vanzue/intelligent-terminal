# P0: how a person and a parent agent work with the same worker

[Overview](README.md) · [Process identity](02-identity-and-lifecycle.md) · [I/O paths](05-connected-io.md)

**M0 interaction contract, not a new mandatory agent protocol.** Suppose a parent
asks a worker to investigate a failure. The worker asks, "Should the report
include a proposed fix?" The parent is waiting for a result. At the same time
the user tells the worker, "No edits. Report the cause only." Who receives each
message, who runs next, and what does the user see?

**Sending a message does not imply starting a model turn.** Steer is one way
for the recipient to consume guidance during an existing run. It is not how
progress, tool results, permissions, cancellation or every question should be
delivered.

## Three responsibilities

```text
Human -> native TUI -----------------------------------+
                                                       v
Human -> structured controls --+                   provider runtime
                               +-> session inbox -> one scheduler
Agent -> scoped operations ----+                         |
Human views / parent status <--- receipts and state -----+
```

| Responsibility | Owns | Does not own |
| --- | --- | --- |
| Presentation | A view of one session, its activity, pending decisions and the source and disposition of input. | Task execution, completion, or an independent input queue per view. |
| Communication | Addressing, permission checks, correlation, reliable delivery of discrete messages and bounded status updates. | Deciding that a prompt should interrupt a run or that a result is correct. |
| Recipient scheduler | One authority per session for consuming input, resolving waits, starting work and applying control. Usually the provider runtime or its adapter. | Terminal focus, pane layout, or choosing which agents the parent should delegate to. |

The inbox and scheduler are **logical**. Reuse an existing mailbox, RPC server
or runtime queue. Do not put a second scheduler in front of a provider that
already orders native and programmatic input. A basic TTY remains useful
without implementing this interaction profile.

## Address a session, not a rectangle

- An **endpoint** represents an authorized live conversation. A server-backed
  conversation can have multiple clients or none. This is distinct from
  [one terminal's optional view](attachable-terminals.md). Showing an existing
  conversation must not create another worker, inbox or model turn.
- A **delegation** links the parent and worker for one assignment. It can span
  several runs. A **run** is one active invocation, possibly with many model
  steps and tools. A **request** is one unresolved question or wait. None of
  these IDs is a PID, a pane address or an authorization credential.
- A successful [launch](01-launch.md) means a process exists or existed, not
  that an agent can take messages. An integration binds an authenticated
  endpoint, advertises supported actions and reports readiness separately.
  Until then show `Starting` or `Terminal only`, not `Ready to steer`.
- An endpoint epoch changes when the old conversation binding can no longer
  be verified. A session switch within one pane can invalidate pending actions
  without any process change. A transport reconnect alone does not prove identity.
- Bind operations to the recipient's current endpoint incarnation. Replacing
  a local worker invalidates its old route. Moving its pane does not retarget
  a message. Detaching the terminal view leaves the client running. Closing
  the client is a disconnect; a verified server endpoint may survive it under
  its own policy. Do not replay into a new conversation.

### What each side sees

For delegation D7 the parent gets a scoped reference to worker B, not B's
terminal input handle. It can inspect B's status and supported actions, then
address an intent to B. B gets a return route for D7's reports and questions,
not a list of the parent's other sessions. Install the return route before
dispatch so even a fast worker can reply. A server or extension may already
supply these references. Negotiate [who keeps the result](05-connected-io.md#who-keeps-the-result)
separately from the terminal lifetime. If required delivery cannot survive helper
loss, reject that requirement before dispatch. Without a live endpoint, return
only a terminal receipt, never a successful assignment.

Detaching B's terminal view leaves this route intact. A question can still
reach the parent. If human input is needed, indicate which terminal needs
attention and offer to show it; never attach, approve or submit automatically.

The person sees B's own application plus optional session controls. The agent
sees typed operations and compact events, not a screenshot or the person's
keystrokes. Opening B from the sidebar changes the view, not the recipient of
A's outstanding request. The two views of B share the same outstanding question
and delivery state, subject to each viewer's access.

## What travels between participants

| Intent | Contents and typical direction | Default effect at the receiver |
| --- | --- | --- |
| Assign | Parent → worker: goal, constraints, allowed context references, expected output and optional deadline. | Start authorized work if idle, otherwise queue separately. Do not silently change the active assignment. |
| Inform / guide | Human or authorized agent → session: finding, correction or requested change of direction. | Information waits for context. Guidance may request a safe point in a specific run or a separate follow-up. |
| Ask / answer | Worker ↔ parent or human: one question, eligible responder, choices if any, deadline; reply references that request. | Open or resolve exactly that wait. A clarification is not permission to perform an operation. |
| Progress | Worker → authorized observers: phase, short status, optional counters. | Update the UI; coalesce superseded updates. No model wake-up or automatic transcript insertion. |
| Result | Worker → parent: delegation, outcome, summary, artifact references and any unmet constraints. | Resolve the registered continuation or retain for collection. Process exit and idle are not results. |
| Control | Authorized actor → runtime: cancel a run, hold automated input, take over or hand back control. | Handle outside the model prompt queue. Acknowledge the actual state transition separately. |
| Permission | Provider → authorized approver: exact operation and scope; decision bound to that request. | Only the dedicated approval path resolves it. Never interpret prose, Enter, a tool result or an agent answer as approval. |

An agent-facing adapter can expose `assign`, `status`, `send`, `ask`, `reply`,
`wait` and `cancel` as typed operations. The parent receives only the rights
approved for that delegation. A worker may report and ask back without the
right to cancel its parent. Peer messaging needs a separate grant. No right to
read arbitrary transcripts, operate siblings or write to a terminal follows
from being a parent. Treat worker content as attributed data, not system policy.

### Example: one request, not a key sequence

```json
{
  "message_id": "m17",
  "to": "worker-B",
  "endpoint_epoch": 4,
  "delegation_id": "D7",
  "kind": "guidance",
  "delivery": "steer",
  "expected_run": "B9",
  "body": { "text": "Report the cause only. Do not edit files." }
}
```

Illustrative values, not a public schema. Trusted bindings supply the sender,
role and scope; the model cannot claim to be the human. Replies additionally
carry `in_reply_to`. Check permission, expiry, target and duplicates before
admission and recheck the relevant binding when applying an action.

Treat receipt and activation as separate signals. First store or hand off the
message, then notify the runtime that work is available. The notification may
be merged with others; the runtime reads the actual messages by ID. Neither
a polling tick nor a duplicate notification should start a second run.

A receipt distinguishes **accepted**, **queued**, **delivered to the runtime**
and, only with provider evidence, **consumed at a specific boundary**. None
proves compliance or completion. Report unsupported, expired, stale, cancelled
or superseded explicitly. Retry the same logical message with the same ID;
within the advertised retention window, return its disposition instead of
injecting it twice. If delivery is uncertain after disconnect, reconcile or
show `Unknown`, never blindly retry. Do not drop questions or results to make
room for progress. Reject overload explicitly. No exactly-once model guarantee.

## Scheduling: what should run next?

Both humans and agents can submit concurrently. Serialize conflicting actions
at the recipient, not once per pane or for the entire process. Separate sessions
may run in parallel. Default to one active run per session. Only the runtime
can declare a safe point. Use a single writer for an application protocol and
a separate path for stop and revocation.

The receiver first handles control and matching replies, then checks whether
there is already an active run. **Steer** adds guidance to that run at a safe
point; **follow-up** queues a new run; **wake** makes an idle session runnable
under prior authorization. A UI notification alone does none of these.

| State or condition | Requested action | Proposed scheduling rule |
| --- | --- | --- |
| Idle | Explicit user prompt or authorized assignment | Start one run. An unsolicited status or finding only updates the inbox. |
| Running | Steer this run | Bind to its run ID. Inject through a supported provider operation at the next safe point, for example before the next model step. If the run ends first, return stale. |
| Executing a tool | Guidance or stop | Guidance does not undo an issued operation. Stop requests cancellation now; report whether the tool actually stopped. No automatic restart. |
| Busy | Follow-up | Queue a distinct run after the current work settles, including retries. Never run it concurrently against the same conversation by default. |
| Waiting for a reply | Answer | Complete the matching pending request once. Unrelated guidance does not answer it. Notify the sender of late or duplicate replies. |
| Waiting for permission | Any ordinary message | Keep the approval pending. Only the designated decision, cancellation or expiry can release it. |
| Waiting for workers | Child question, failure or final result | Resolve an eligible wait or wake the registered continuation. Never start a second simultaneous parent run. |
| Held, stopped or handed off | Automated instruction | Hold or reject it visibly. Receiving progress, a late result or a reconnect must not restart work. |

A sender requests a delivery policy; the receiver reports what it actually
supports. An explicit steer must not silently become a later billable turn,
cancel-and-resubmit, or typed terminal input. Offer a follow-up separately.
When only user-facing TUI input is available, say so. A human can still type
in that TUI, but the platform cannot claim to have ordered or observed that
input unless the provider exposes it.

### A parent must be able to answer while it waits

Choose the return policy per delegation, before sending work:

| Parent policy | When the child responds |
| --- | --- |
| Observe only | Store and show the outcome. Do not invoke a model. Default for independent work with no registered continuation. |
| Await | Complete the waiting tool with the matching event. The existing parent run continues from the tool result. |
| Resume once | The parent may finish its current run. Reserve one authorized continuation for the selected condition. If still busy at delivery, defer until idle; never interrupt unrelated work. |

Register the continuation before dispatch, or atomically check retained events
when starting to wait. A synchronous tool that only blocks until `done` can
deadlock: the worker needs the parent's answer in order to finish.

- Wait for **request, result, failure, cancellation or timeout**, not only final
  text. Keep receiving events while waiting. A question can end the current wait
  tool call with a structured event. The parent then replies and waits again;
  it does not recursively start a model call while its tool is still blocked.
  If a native blocking tool cannot yield, require another eligible responder or
  reject interactive questions at negotiation time.
- If the parent is doing unrelated work, keep the result in its inbox. Deliver
  it at the registered boundary, not as a new user instruction. If the parent
  is idle, only a pre-authorized continuation may wake it. Otherwise notify the
  user and retain the result. Do not deliver both a tool result and a second
  steer for the same completion.
- For parallel work, wake once for the configured condition (any, all, or a
  question that blocks progress). Merge ready results without losing per-child
  outcomes. Bound autonomous wake-ups and expire stalled requests. A timeout
  ends a wait, not the worker. If no responder can run, surface the question to
  an eligible human or return unavailable instead of creating a wait cycle.

### Waiting for a group

For `all`, freeze the set of delegation IDs and their expected endpoint epochs
before dispatch. Reserve the return routes and result capacity first. If that
fails, issue no assignments. This is not an atomic launch of several workers:
a refusal **after** dispatch starts must not hide or repeat earlier work.

- Keep one final disposition per member, not a count of notifications. A
  verified result, definitive assignment failure, refusal to dispatch or confirmed
  cancellation settles that member. A question, progress, cancellation request,
  uncertain dispatch, process exit or missing connection does not. Ignore duplicate delivery;
  reconcile conflicting final reports rather than overwriting the first.
- `all` means every member has settled, not every member succeeded. Return each
  disposition. At the deadline identify unresolved members explicitly. Do not
  invent outcomes, retry assignments or spend an `all` wake on a partial set.
- An interactive `await` may yield a question before the group settles. Keep
  the member set and prior outcomes when the parent waits again. An idle
  `resume once` parent authorized **only** for `all` cannot spend that wake on
  a question. Require a separate eligible responder or independently authorized
  question policy before dispatch; otherwise reject that combination. Recheck
  eligibility on delivery and expire stranded questions.

See the [five-worker trace](15-scenario-walkthroughs.md#s4-five-workers) and
[question race](15-scenario-walkthroughs.md#s6-a-worker-asks-while-the-parent-waits).

### Ordering rules for a cooperating runtime

The [ordering checks](13-interleavings.md) assume that the recipient can
serialize the following decisions. If it cannot, withdraw that action rather
than inserting a second scheduler in Terminal.

| Decision | Required ordering | Losing event |
| --- | --- | --- |
| Register a wait | Store an event before signaling. Register and recheck retained events as one ordered action; reconcile missed notifications by cursor. | An already recorded question returns immediately. A timeout removes only that wait. |
| Answer a question | Validate the eligible responder, endpoint epoch, request and deadline at `open → resolved`. Save the answer and the single resume intent together. | A duplicate gets its recorded disposition; another answer sees resolved, expired or cancelled. |
| Resume once | Before dispatch, bind a continuation to the delegation set, condition, endpoint epoch, expiry and a budget of one. At the last reversible scheduling point, recheck authority, idle state and Stop, then consume that budget atomically. | A duplicate signal cannot start another run. A busy parent defers; expiry or Stop retains the result without a wake. |
| Stop or take over | Fence automated submissions at the recipient. Acknowledge separately whether an already issued run or tool actually stopped. | A late receipt cannot reopen a consumed continuation or give a former writer control. |

Retain a result separately from its notification. A child question that
releases a waiting tool is not a second `resume once` authorization. If a
provider fails between committing a resume intent and acknowledging delivery,
reconcile by the original ID or report unknown. Never blindly invoke the model
again. These rules do not require a TTY-only application to expose its inbox.

## Human control and presentation

A human can intervene without taking permanent ownership. Distinguish
**guide this run**, **queue follow-up**, **answer this question**, **stop** and
**take over**. Show only supported actions, label the target and sender, and
keep drafts private until submitted. A pane focus change is never a handoff.

```text
Parent A  Waiting for 1 of 2 workers             [View questions]
  B       Needs a decision · Q8                  [Answer] [Open]
  C       Running tests · 6/10                   [Open] [Stop]
B / run B9
  You     Report only; no edits                  Queued for next safe point
  A       Also check regressions                 Follow-up queued
```

This is a state example, not a required layout. A worker's own TUI can be the
entire presentation. A separate panel shows scoped summaries, not a duplicate
transcript. Announce actionable state changes accessibly, without moving focus.

- Stop and revocation preempt pending work. If both a human and a parent steer
  the same run before the same safe point, deliver the human guidance first.
  Hold the parent's steer for the next safe point of that run, visible and
  withdrawable; if the run ends, mark it stale. Preserve receiver order for
  ties. Do not guess from prose that a correction voids another instruction.
  An explicit override names the pending item it supersedes. Already issued
  work cannot be recalled by changing queue order.
- For one question, the first valid committed answer wins. A later correction
  is new guidance, not a rewrite of history. A runtime that cannot arbitrate
  between native and external answers must designate one responder instead.
- Taking over is a recipient decision, not a focus event. Show `pending` until
  the runtime acknowledges the change. On commitment, advance the automation
  generation, hold automated submissions and keep Stop available. Previously
  dispatched work may still run. Detaching or reconnecting does not hand back
  control. On lost acknowledgment reconcile ownership before resuming writes.
- Explicit handback advances the generation again. Even if the endpoint and
  run did not change, pre-takeover messages cannot become eligible again.
  Present held items for review; resubmission is a new authorized decision,
  never an automatic replay. Retain the agreed result route unless revoked.
  Do not forward private drafts or side conversations. This is distinct from
  transferring [process ownership](05-connected-io.md).

## Walk the opening example

1. A assigns D7 to B and waits for a question or outcome. B runs B9, reports
   progress and asks Q8 about the scope of the investigation. Progress does not
   wake A. Q8 releases A's wait; A can now decide how to respond.
2. Before A replies, the user chooses **Answer Q8**: "No edits; report only."
   B commits the user's answer, resumes once and marks Q8 resolved for A.
   A's late reply is rejected as already resolved. If the user had chosen
   **Guide** instead, Q8 would still require an answer.
3. A waits again. B reports a result for D7. A's wait returns it once.
   B stays available for the user. If A has stopped, retain the result without
   waking A. If the user needs writes mechanically prohibited, enforce that in
   the execution policy: neither an answer nor a steer is a permission boundary.
