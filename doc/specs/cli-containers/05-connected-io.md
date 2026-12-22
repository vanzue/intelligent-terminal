# P2: connected execution and private I/O

[Overview](README.md) · [Observation](04-observation.md)

**Goal:** a parent can exchange requests and responses with a worker while a
person observes or steers it. This is an optional transport contract, not a
new agent protocol. Use the application's existing communication mechanism if
it already has one.

## Choose the mode by who owns the streams

| Mode | Who owns stdin/stdout/stderr? | Human interface | Parent interface |
| --- | --- | --- | --- |
| Detached TTY | Interactive CLI on ConPTY | Native TUI | Launch receipt and separately authorized pane operations. The application may have a mailbox or server. |
| Attached client | A local TUI client on ConPTY | Native client for an existing session | Existing application's server protocol. Terminal does not launch another copy of the work. |
| Connected TTY | Interactive CLI on ConPTY | Native TUI | Extra private bidirectional channel, requiring CLI or extension cooperation. |
| Connected stdio | One driver owns the worker's three redirected streams | Adapter-provided frontend on ConPTY, if available | Worker protocol on pipes, preserving stdout and stderr separately. |

An unmodified TTY-only application cannot also provide machine-readable
progress just because Terminal copies its output. A one-shot JSON producer is
not steerable without an input protocol. Report the capabilities actually
available; do not claim interactive control for a read-only view.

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

1. The owner authorizes a specific parent, pane generation and endpoint pair.
   Establish the channel before declaring it ready. The pane receipt, OS PID
   and connection GUID are not channel credentials.
2. Parent and worker can initiate messages independently. While waiting for a
   final answer the parent must still be able to receive and answer a worker's
   question. Correlation, retries and the meaning of `steer` or `result` belong
   to the application. Terminal neither parses nor synthesizes these messages.
3. User input follows the native TUI. The application decides how it orders
   human guidance and parent messages. A final answer can be sent while the
   TUI remains open for a person to continue the conversation.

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
| Detached launcher exits | No cancellation. The container follows its own close policy. |
| Connected owner disappears | Apply the agreed loss policy. Proposed default: cancel only the owned execution after a bounded grace period. Never close an unrelated pane or remote session. |
| User takes over | Require an explicit supported handoff and acknowledgement before ending the parent's control. Revoke previous writers. Reject if no autonomous owner can take over, as with many stdio-only workers. |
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
