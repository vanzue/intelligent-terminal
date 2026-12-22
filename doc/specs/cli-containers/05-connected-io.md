# Connected execution: P0 interaction paths, optional P2 transports

[Overview](README.md) · [Observation](04-observation.md)

**Review now:** identify the channel for every [agent interaction](00-agent-interaction.md),
including who can wake a waiting parent and who orders user and agent input.
**Decide later:** whether Terminal needs to provide a new transport. Use the
application's existing mechanism first. These are profiles, not a new mandatory
wire protocol.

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

## Disconnect and ownership

| Event | Proposed result |
| --- | --- |
| Independent launcher exits | No cancellation. The terminal follows its own close policy. |
| User detaches a view | Keep the same connection and communication path. Do not cancel the worker or release the parent. |
| Connected owner disappears | Apply the agreed loss policy. Proposed default: cancel only the owned execution after a bounded grace period. Never close an unrelated pane or remote session. |
| User transfers process ownership | Separate from a one-off steer or holding automated session input. Require an explicit supported handoff and acknowledgement before ending the parent's control. Revoke previous writers. Reject if no autonomous owner can take over, as with many stdio-only workers. |
| User closes a viewer | Close its local client. Do not infer remote cancellation or task success. Verify the application's disconnect semantics separately. |
| Process is replaced | End the old channel and revoke its authority. The replacement needs a fresh handshake. |
| Parent cancels | Distinguish an application cancellation request, process termination and pane close. A missing response is not proof of any of them. |

## Review examples

- The worker asks for clarification while the parent is waiting. The user
  adds guidance. Both receive the intended responses without corrupting RPC.
- A worker writes on both pipes after stdin EOF. The parent receives all data
  without a JSON banner, then the worker exit outcome. A stalled viewer cannot
  delay cancellation.
- Disconnect before and after acknowledged handoff. Only the pre-handoff
  scenario can trigger the connected owner's loss policy. A second pane cannot
  subscribe to either channel by guessing a pane ID.
