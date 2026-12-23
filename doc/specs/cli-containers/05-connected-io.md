# Connected execution: P0 interaction paths, optional P2 transports

[Overview](README.md) · [Observation](04-observation.md)

**Review now:** identify the channel for every [agent interaction](00-agent-interaction.md),
including who can wake a waiting parent and who orders user and agent input.
**Decide later:** whether Terminal needs to provide a new transport. Use the
application's existing mechanism first. These are profiles, not a new mandatory
wire protocol.

## Qualify capabilities independently

| Profile | Required evidence | What it does not promise |
| --- | --- | --- |
| Terminal only | A live grid, process evidence and the supported terminal operations | Conversation identity, progress or scheduling |
| Session aware | A verified provider endpoint and epoch plus attributed state | The ability to inject guidance, arbitrate answers or wake a model |
| Cooperative agent | Per-action receipts and an authoritative [recipient scheduler](00-agent-interaction.md) | Every provider action or exactly-once execution |

The first terminal profile requires no application transport. These labels are
not a single feature bit: a server may support answering a question but not
steering a run. Record each verified action separately. If a binding expires,
withdraw its actions; do not translate them into keystrokes or infer a result
from a status line.

### Evidence is specific to an interface

The [configured ACP commands](../../../src/cascadia/inc/AcpModelUtils.h#L180)
are not interchangeable with a provider's native TUI or server API. Record the
actual binary, adapter and protocol versions, backend and conversation identity,
and observed receipts for each integration. The following are constraints on
qualification, **not** a list of passing integrations.

| Candidate | What to verify before exposing the action |
| --- | --- |
| [ACP v1 prompt turn](https://agentclientprotocol.com/protocol/prompt-turn) | A session prompt and its stop reason do not prove ordering against a separate native client. Withhold joint arbitration without a shared ordering point. |
| [Codex app-server](https://developers.openai.com/codex/app-server/) | For `turn/steer`, verify the same thread and expected active turn. A stale turn must fail. Do not infer this method from the presence of `codex-acp`. |
| [OpenCode ACP](https://opencode.ai/docs/cli/acp/) versus [native CLI](https://opencode.ai/docs/cli/) | Distinguish a private ACP backend from a client of an existing server. Require the same live worker and no second assignment; shared history is not evidence. |
| [Claude Code teams](https://code.claude.com/docs/en/agent-teams) | In-process teammates and multiplexer panes are different paths. Verify the actual Windows backend, launch, ownership and replacement behavior; ACP availability does not establish native pane support. |

For each action test an active session, a busy session, a mismatched run and
reconnection to another endpoint. If the evidence proves only terminal access,
offer only that. If the user requires an unavailable structured action, reject
it before dispatch, not after launching a second client.

### Showing an existing worker

A framework that offers **show this existing worker** must distinguish three
operations: find a verified local client, create a client for an existing server
session if necessary, then place a view. None authorizes another assignment.

For concurrent Show requests within the same approved presentation scope,
serialize selection by backend instance, conversation identity and endpoint
epoch. Reuse an eligible client or reserve its creation before launching one.
Other requests join the pending lookup or see busy; a lost client-launch
receipt requires reconciliation, not another client. Verify the selected live
endpoint and recheck its binding at view publication and action dispatch. A
conversation switch between verification and placement invalidates the claim.
A mismatch ends that attempt; clean up only a provisional client the adapter
owns. Never cancel the server worker or fall back to resuming history.

An earlier remote status query is not an atomic check. Require a client pinned
to the selected conversation or an adapter that can order binding changes
against publication. Do not wait on a remote call inside the UI commit. If the
interface cannot provide this guarantee, withhold exact worker Show; ordinary
terminal attachment does not promise a specific application conversation.

Each caller still needs its own disclosure and placement rights. If placement
fails, report the existing local terminal and its actual binding to authorized
callers. A retry places that terminal, not a fresh client. This policy does not
forbid independently authorized clients of the same conversation; it prevents
one Show operation from creating duplicates. See [S9](15-scenario-walkthroughs.md#s9-show-an-existing-opencode-worker).

## Choose the mode by who owns the streams

| Mode | Who owns stdin/stdout/stderr? | Human interface | Parent interface |
| --- | --- | --- | --- |
| Independent TTY | Interactive CLI on ConPTY | Native TUI, view optional | Launch receipt and separately authorized terminal operations. The application may have a mailbox or server. |
| Application client | A local TUI client on ConPTY | Native client for an existing server session | Existing application's server protocol. Terminal does not launch another copy of the work. |
| Connected TTY | Interactive CLI on ConPTY | Native TUI | Extra private bidirectional channel, requiring CLI or extension cooperation. |
| Connected stdio | One driver owns the worker's three redirected streams | Adapter-provided frontend on ConPTY, if available | Worker protocol on pipes, preserving stdout and stderr separately. |

A [headless terminal](attachable-terminals.md) still presents a terminal to
the program. It is not a request to switch that program to JSON or print mode.
Showing or detaching its view must not rewire the parent's streams or change
the session scheduler. An application client connecting to its server is a
different operation from a view attaching to existing terminal content.

An unmodified TTY-only application cannot also provide machine-readable
progress just because Terminal copies its output. A one-shot JSON producer is
not steerable without an input protocol. Report the capabilities actually
available; do not claim interactive control for a read-only view.

## How messages reach a running agent

| Existing mechanism | Delivery and scheduling boundary |
| --- | --- |
| Native team mailbox | The framework writes to the recipient's scoped inbox and signals it or checks on its normal poll cycle. The runtime drains the inbox at supported boundaries. Writing a record alone does not wake an idle model. |
| Server session API | Address the existing session over its supported client protocol. A view subscribes to its state. A successful attach is not another assignment, and a successful request is not proof the model saw it. |
| Interactive extension | A cooperating extension accepts requests over a private endpoint and calls the runtime's reply, steer or follow-up API. Its event subscription supplies receipts and state. Keyboard input stays on ConPTY. |
| Stdio RPC | The owning driver reads responses and unsolicited events continuously, including while waiting on a tool. It multiplexes requests by ID and forwards structured human actions using the same protocol. |
| TTY only | A human uses the native application. Expose terminal controls and limited observation, not structured agent-to-agent messaging, confirmed steering or automatic completion. |

Choose one authoritative route for each request and one source of completion.
Do not mirror a native handback into another inbox as a second result. A
Terminal event broadcast is neither a private mailbox nor a scheduling API.
An implementation must advertise delivery and wake-up capabilities separately.

## Two connected process models

```text
Native UI + sideband
  Parent <---------- private application messages ---------> Worker extension
  Human  <------------------- ConPTY ----------------------> Worker TUI
  Both interfaces belong to one worker session.

Redirected stdio + frontend
  Parent driver ----------------- stdin -------------------> Worker
       |       <------------ stdout / stderr ---------------+
       +-------> presentation updates -------> Pane frontend <-> Human
       <------------- user intents -----------------+
```

These are logical paths. The driver may already belong to the caller. If a
launcher proxy and pane host are needed, they must preserve the paths below;
this draft does not mandate a daemon, a transport encoding or a new WTA role.

### Native UI with a private channel

1. The owner authorizes a specific parent, terminal connection and endpoint
   pair. Establish the channel before declaring it ready. A launch receipt,
   OS PID or connection GUID is not a channel credential.
2. Parent and worker can initiate messages independently. While waiting for a
   final answer the parent must still be able to receive and answer a worker's
   question. The application or its adapter implements correlation, retries
   and scheduling. The transport neither parses nor synthesizes agent intent.
3. Native input goes directly to the TUI. The runtime arbitrates concurrent
   submissions. If it cannot report ordering or consumption, the UI exposes
   that limitation. A final answer may be sent while the TUI stays open.

### Redirected stdio with a frontend

- Preserve byte order within each stream, including binary data. Keep launch
  receipts, diagnostics from the host and exit events off the worker's stdout
  and stderr. Reading both streams concurrently must be possible.
- Only one protocol driver writes worker stdin. A frontend forwards a user
  intent to that driver, not raw keystrokes mixed into RPC frames. If no
  adapter understands the protocol, expose at most a clearly labeled view.
- Closing stdin means EOF, not kill. Drain both output streams after process
  exit before finalizing the parent-side close. If a timeout or transport loss
  prevents a complete drain, report incomplete output, not a clean close.
- A slow presentation subscriber may lose preview events with an explicit
  gap. The underlying machine stream is lossless or fails explicitly. Bound
  memory, allow backpressure and keep cancellation independent of bulk data.

## Who keeps the result?

Terminal owns the connection. The application runtime owns the conversation.
The delegating framework owns the return route for an assignment. A helper
can display a result without being its sole owner.

This distinction matters for WTA: [prompt forwarding](../../../tools/wta/src/master/mod.rs#L4912)
can drop a response when its original helper has gone, and [session MCP](../../../tools/wta/src/master/session_mcp.rs#L1275)
requires the owning helper. Do not infer continued result delivery or continuing
action authority from a resident master or a pooled agent process.

Before dispatch choose one explicit delivery contract:

- **Helper-bound.** Detach does not disconnect a helper. If the actual helper
  disconnects, end that delivery route, disarm its wake and report delivery
  unavailable or unknown to a surviving observer. Never redirect a reply to a
  replacement helper by tab ID. Refuse a request requiring delivery across
  helper loss before dispatch if this is the only available contract.
- **Retained by the framework.** Require a recipient independent of the helper.
  Reserve bounded result capacity and install the route before assignment.
  Key it by delegation, verified endpoint epoch and result ID. Record the
  outcome before notifying; deduplicate redelivery. On helper loss keep the
  result for authorized collection until the declared deadline, not a runnable
  continuation for a new helper. Reconnection needs verified identity and new
  authority. Expiry or owner loss returns unavailable, not success. No replay
  of the assignment, automated permission or implicit model wake.

For both contracts close or replacement of a presentation alone changes no
result route. A retained result never restores a disconnected helper's MCP
rights. Test an actual disconnect both before and after result storage; merely
hiding a pane exercises neither case.

## Disconnect and ownership

| Event | Proposed result |
| --- | --- |
| Independent launcher exits | After creation handoff, no cancellation. Before handoff the original approval must still be valid. The terminal follows its own close policy. |
| User detaches a view | Keep the same connection and communication path. Do not cancel the worker or release the parent. |
| Connected owner disappears | Apply the agreed loss policy. Proposed default: cancel only the owned execution after a bounded grace period. Never close an unrelated pane or remote session. |
| User transfers process ownership | Separate from a one-off steer or holding automated session input. Require an explicit supported handoff and acknowledgement before ending the parent's control. Revoke previous writers. Reject if no autonomous owner can take over, as with many stdio-only workers. |
| User closes a viewer | Close its local client. Do not infer remote cancellation or task success. Verify the application's disconnect semantics separately. |
| Process is replaced | End the old channel and revoke its authority. The replacement needs a fresh handshake. |
| Parent cancels | Distinguish an application cancellation request, process termination and pane close. A missing response is not proof of any of them. |

For the first integration, keep process ownership fixed. A connected profile
must declare its disconnect deadline, which execution it owns, and whether
cancellation can be acknowledged. Without that evidence, do not offer connected
ownership. Detect loss of the **declared owner**, not loss of a window, CLI
invocation or display subscriber. Bind the grace timer to that ownership
incarnation. Only a verified reconnect of that owner before expiry can disarm
it, not a new helper with the same tab or a matching session label. Serialize
expiry with reconnect; report the actual cancellation outcome separately.

A later handoff extension must serialize acknowledgment with expiry:
only a committed transfer invalidates the old loss timer. A late acknowledgment
cannot revive an expired transfer or restore a revoked writer.

## Review examples

- The worker asks for clarification while the parent is waiting. The user
  adds guidance. Both receive the intended responses without corrupting RPC.
- A worker writes on both pipes after stdin EOF. The parent receives all data
  without a JSON banner, then the worker exit outcome. A stalled viewer cannot
  delay cancellation.
- Disconnect before and after acknowledged handoff. Only the pre-handoff
  scenario can trigger the connected owner's loss policy. A second pane cannot
  subscribe to either channel by guessing a pane ID.
