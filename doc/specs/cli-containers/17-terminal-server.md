# Terminal Server: one owner, multiple clients

[Overview](README.md) · [Roadmap](07-technical-roadmap.md) · [wtcli reference](../../wtcli-commands.md)

**Decision: separate responsibilities before processes.** The target is one
Terminal Server per instance scope. It owns the WT Protocol endpoint and the
managed terminal runtime. A GUI client owns windows and renders views. `wtcli`
and WTA use the same protocol; the runtime must also work without WTA.

**Status:** The in-process [services](#ts4d-event-routing-and-subscriptions)
route legacy reads, commands and events without looking up GUI objects in COM.
The content owner and the pane adapter share a [read-only process snapshot](#ts22-read-only-session-lookup).
The server is not a separate process. B9 demonstrates a living `WindowsTerminal.exe`
with zero windows, not a surviving server after that process exits.
[TS5a](#ts5a-a-cross-process-screen-replica) replaces a test viewer across a
real process boundary while its test owner remains alive. [TS5b](#ts5b-native-atlas-viewer)
adds native Atlas in the independent viewer, not another parser.
[TS5c](#ts5c-interactive-atlas-viewer) adds a return path for input from that
viewer to one fixed PowerShell session. The [existing release gates](12-validation-and-proof.md#evidence-required-to-advance)
still apply. TS numbers distinguish this work from the S1–S10 scenarios.

```text
wtcli ────────────────┐
WTA (via wtcli today) ├── WT Protocol ── Terminal Server
other clients ────────┘                   ├─ compatibility and event delivery
                                          ├─ managed session registry
                                          │    └─ terminal core ↔ ConPTY ↔ app / TUI
                                          └─ binding coordinator ↔ GUI client(s)
                                                                   └─ window / tab / pane
                                                                      input, IME, Atlas
```

The diagram shows ownership, not a requirement to serialize frames over COM.
A request for a terminal's exit status must not need a window. A request to
focus a pane must not succeed merely because a connection is alive.

## TS1: Current protocol inventory

The [client](../../../src/tools/wtcli/main.cpp#L88) discovers a per-brand CLSID
through `WT_COM_CLSID`. [WindowEmperor](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L2169)
sets up the [classic COM factory](../../../src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp#L249)
in `WindowsTerminal.exe`. The wire contract is [ITerminalProtocol.idl](../../../src/host/proxy/ITerminalProtocol.idl)
with `OpenConsoleProxy.dll`, not the `IProtocolServer` declaration alongside the
[WinRT result types](../../../src/cascadia/TerminalProtocol/TerminalProtocol.idl).
The [package](../../../src/cascadia/CascadiaPackage/Package.appxmanifest#L199)
registers the interfaces, proxy and executable. Moving just the class would
not move activation or instance discovery.

There are two different searches today. `GetWindows()` snapshots live hosts.
[GetProtocolPages](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1314)
also includes retained pages. On a page, [_RuntimeTabs](../../../src/cascadia/TerminalApp/TabManagement.cpp#L1032)
includes kept tabs. Neither search is the independent session registry.
Preserve that distinction during extraction, including with zero visible windows.

The table covers the 23 command registrations, the 21 `ITerminalProtocol`
methods, three `ITerminalProtocolNativeAgent` methods and the client callback.
It lists primary calls, not every handshake or helper lookup. **Today** refers
to the [COM implementation](../../../src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp#L623)
and [page operations](../../../src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L158).
The last column is a target responsibility, not a change to old verbs.

| wtcli command | COM method | Today | Target responsibility |
| --- | --- | --- | --- |
| `info` | `Authenticate`, `GetCapabilities` | Compatibility handshake and method list | Server advertises supported contracts; client formats diagnostics. |
| `test-pipe` | `ListWindows`, `GetCapabilities` | Connection probe, not a second pipe protocol | Client composes server and GUI diagnostics. |
| `set-env` | — | Formats the inherited CLSID locally | Client only. No registration, lookup or session variable mutation. |
| `list-windows` | `ListWindows` | Live hosts and most recent activation | Server aggregates GUI snapshots. No synthetic window for a detached job. |
| `list-tabs` | `ListTabs` | Protocol pages; client defaults to first window | GUI reports tabs, including existing kept-tab semantics. |
| `list-panes` | `ListPanes` | Full pane trees, including hidden splits; client can resolve first tab | GUI reports layout. Window ID `0` and tab ID `UINT32_MAX` are filter sentinels. |
| `active-pane` | `GetActivePane` | Most recent host, focused tab, effective source pane | GUI resolves the source, not necessarily the focused agent control. |
| `list-profiles` | `ListProfiles` | Capability check, then effective profiles on most recent page | Settings adapter; keep dynamic profile resolution, not a settings-file parse. |
| `get-settings` | `GetSettings` | Reads settings file without a page; custom ACP projection in client | Settings adapter plus existing client projection. Do not confuse file and effective settings. |
| `capture-pane` | `ReadPaneOutput` | Page finds control; text tail or last marked prompt | Keep the pane projection. New managed capture reads the authoritative grid, not the last N lines. |
| `get-pane-context` | `GetPaneContext` | Explicit source across pages or effective source on most recent host; bounded text and pane metadata | GUI resolves source and membership; read the matching connection only. No focus fallback on explicit miss. |
| `pane-status` | `GetProcessStatus` | Page resolves pane and projects connection state and optional root evidence | Preserve legacy mapping. Runtime supplies managed process and drain evidence separately. |
| `wait-for` | `GetProcessStatus` | Client resolves once and polls on one connection | Keep legacy polling. A future managed wait follows the original connection, not its view. |
| `new-tab` | `CreateTab`, `CreateAgentCliTab` | Explicit or most recent host, profile selection, pane creation and layout | GUI owns placement; server coordinates managed launch. `--background` still creates a tab. |
| `split-pane` | `SplitPane`, `SplitAgentCliPane` | Live host, visible anchor, directory and split layout. A hidden anchor fails. | GUI owns split geometry and focus. Existing split may focus the anchor; it is not an inert attach. |
| `native-profile-resume` | `CreateNativeProfileResumeTab` | Exact nonzero window; direct creation receipt | Native-agent adapter plus GUI. Never convert a request result to a broadcast. |
| `kill-pane` | `ClosePane` | Page requests normal pane close | GUI applies close policy. Not detach, and not an arbitrary process kill. |
| `focus-pane` | `FocusPane` | Most recent window first; can restore a kept group and reveal the addressed hidden leaf | Route to the GUI. Do not invent a view for an unbound session. |
| `send-keys` | `SendInput` | Client translates tokens unless `--raw`; page normalizes LF to CR and calls `TermControl` | Preserve the pane path. Managed input is a separate operation, not a fallback writer. |
| `publish` | `SendEvent` | Raw JSON, classified at server | Server routes by event kind; receiving GUI performs UI work. |
| `send-event` | `SendEvent` | Builds the `agent_event` envelope | Keep legacy hook compatibility. Missing source stays unknown, never the active pane. |
| `agent-hook` | `SendEvent`, sometimes `GetPaneContext` | Hook bridge with explicit origin; best-effort delivery | Client adapts hook data; server routes; WTA owns agent semantics. |
| `listen` | `Subscribe`, `Unsubscribe`, `OnEvent` | Per-subscriber delivery, reverse callback into client, local filtering | Server owns bounded delivery; client owns filtering, readiness and stdout. |
| No dedicated CLI verbs | `GetSessionVariable`, `SetSessionVariable` | [Stored on Pane](../../../src/cascadia/TerminalApp/Pane.cpp#L2808) | Keep pane-scoped. Do not silently create runtime metadata with different lifetime. |

### Compatibility cases that cross components

- Preserve normal COM activation and the distinct existing-factory-only mode.
  `native-profile-resume`, `agent-hook`, `send-event` for `agent.*`, and
  `publish`/`listen` with `--existing-only` must never start a replacement
  owner. A child of a long-lived session must still find its original endpoint
  after GUI replacement. A brand CLSID alone does not identify a session.
- Preserve HRESULTs, JSON shapes, optional fields, CLI exit codes, aliases,
  version/capability checks and interface IDs/order. `--raw` does not remove
  [page-side normalization](../../../src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L902).
  An empty `SendInput` with a valid nonzero target remains a no-op.
- [SendEvent](../../../src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp#L1050)
  is not just pub/sub. Preserve directed UI notifications, broadcasts and
  request results as distinct paths. Do not block producers on a slow sink.
  Disconnecting a subscriber ends its delivery, not its terminal.
- WTA's [CLI channel](../../../tools/wta/src/shell/wt_channel/cli_channel.rs#L1065)
  is not the only consumer. Both [shell waits](../../../tools/wta/src/shell/shell_manager.rs#L376)
  and the [WTA CLI](../../../tools/wta/src/cli/wt.rs#L622) use `wtcli wait-for`;
  [managed publishers](../../../tools/wta/src/wt_protocol_events.rs#L175) use
  non-activating delivery. Preserve session MCP confirmations and per-tab event
  routing. The server does not acquire ACP sessions, prompts or scheduling.

## TS2: State and interface boundaries

| Object | Authoritative owner | Stable across | Not interchangeable with |
| --- | --- | --- | --- |
| Runtime instance | Server host | GUI disconnect/reconnect after process split | A brand, PID or previous owner after restart |
| CLI container | Runtime registry | Attach, detach and resize | A pane, shell command or agent conversation |
| Connection | Runtime, via `ConptyConnection` | A view change | Root process lifetime or a replacement connection |
| Screen and history | Terminal Core | No view and no renderer device | A replay log, scrolled viewport or GUI bitmap |
| GUI registration | Connected GUI client, registered at server | Window changes within that registration | A later registration with a reused numeric window ID |
| Window, tab, pane | GUI client | Only their actual incarnations | Tab index, current selection or terminal identity |
| Binding | Server coordinates; GUI confirms the installed leaf | One committed placement until invalidation | A pending claim or permanent ownership of content |

A container is the retained terminal record, not a second execution ID. In the
first profile its public address is the connection's `session_id` scoped to the
live owner. `ContentId` stays private. No respawn or transfer to a new owner is
implied. Each record has zero or one current binding. The GUI owns focus, TSF,
selection gestures and physical measurements. The server owns accepted cell
size, the ordered writer, parser, replies and finalization. Keep these
[identity rules](02-identity-and-lifecycle.md) separate from the [destination
checks](03-layout.md#destination-identity).

### Proposed internal interfaces

Extract the managed part of [ContentManager](../../../src/cascadia/TerminalApp/ContentManager.h#L67),
not the entire class. Kept tab trees, page references and agent UI metadata
stay with the GUI. Keep a single authoritative record per managed connection;
the GUI caches a binding, not a second lifecycle. Likewise, keep the logical
renderer state required for [headless parsing](10-headless-rendering.md#what-survives-without-an-engine)
with the core. Atlas, swap chains and display measurements stay in the GUI.

These are responsibilities, not new COM methods. Use immutable request/result
values. Do not pass `TerminalPage`, live controls, renderer pointers or process
handles as portable identities.

| Boundary | Operations | Failure rule |
| --- | --- | --- |
| Protocol adapter | Decode, negotiate, select a legacy or managed operation, encode result | Unsupported stays unsupported. Never retry as another verb. |
| Runtime registry | Start, inspect, wait, read grid, close, retain result | No page search or dependency on GUI message pumping. A missing record is not an exit code. |
| Presentation directory | Register GUI incarnation, enumerate snapshots, resolve source/destination, withdraw | No GUI means no active pane. A stale client cannot complete work for its successor. |
| Binding coordinator | Claim, commit/abort, resize, detach, revoke on disconnect | Serialize per record. Do not hold a registry lock over I/O, client calls or a renderer join. |
| GUI adapter | Prepare inert leaf, place, present, focus, remove, report layout changes | Do not start a second connection to satisfy a display request. |
| Event delivery | Publish ordered state changes and deliver eligible subscriptions | Bound each listener queue; never publish private managed state through the legacy broadcast path. |

For a legacy request, resolve a pane via the GUI adapter or return the existing
error. For a future managed request, resolve the session at the runtime, and
consult the GUI only for operations that require a destination or interaction.
Never search both registries until something matches. For example, a detached
terminal can have a readable grid but no valid `focus-pane` target.

**Example: a GUI disappears during attach.** The server reserves a claim for
one registration, window incarnation, layout revision, tab and leaf. The GUI
stages the inert destination and confirms that exact placement. Before commit,
client loss aborts only this claim. After commit, invalidate the binding and
old input/resize callbacks; keep independently owned content unbound unless
an explicit close already won. A late first frame cannot revive the route.
A lost acknowledgement is reconciled against the original request, never by
relaunching. An explicit tab/window close retains its existing policy;
pre-close detach in B9 and U2 is opt-in lab behavior, not a new default.

**Example: zero GUI clients.** A live runtime still drains ConPTY and answers
VT queries. The presentation directory has no windows; this says nothing about
how many terminals exist. A GUI reconnect first receives an eligible list,
not automatic focus or a new process. Availability of an external operation
still depends on the [M3 contract](11-protocol-and-authorization.md). Loss of
the runtime itself ends the live scope. No recovery from a saved GUID.

### TS2.1: Pane visibility and retention

The fork's [pane visibility](../drafts/pane-visibility.md) and independent
terminals solve different problems. Use the **same execution record**, not the
same operation. Visibility belongs to a layout, not to the connection.

| Operation | What remains | What changes |
| --- | --- | --- |
| Hide / restore | The full split tree, leaf, control, content and connection | [Tab](../../../src/cascadia/TerminalApp/Tab.Panes.cpp#L253) computes a visibility plan. [Pane](../../../src/cascadia/TerminalApp/Pane.Visibility.cpp#L51) removes or reinstalls borders in the visual tree. No new owner or binding. |
| Keep Running / restore group | The kept page and tab own the tree, including hidden siblings | [Group restore](../../../src/cascadia/TerminalApp/TabManagement.cpp#L1105) transfers the live content and replays the hidden reasons, not a command line. |
| Detach / attach independent content | The registry owns the terminal, grid and connection even without a tab | Revoke the old presentation and callbacks. A new binding requires a fresh claim and destination; a hidden leaf is not a free slot. |
| Close | Existing confirmation and lifetime policy | Explicitly closing a pane is not Hide or Detach. A kept-group member cannot independently opt out of its group. |

Keep `Pane::ContentId()` (layout key) distinct from `TermControl.ContentId()`
(owner key) and from the current connection GUID. A hidden ordinary pane can
be in a kept group. A running connection can be idle, blocked or working. Do
not derive program activity, focus, retention or visibility from a PID. The
assistant's stash/restore path stays separate.

### TS2.2: Read-only session lookup

[ContentManager::TryGetSessionSnapshot](../../../src/cascadia/TerminalApp/ContentManager.cpp#L270)
runs on the existing owner dispatcher. It needs no page, pane, `TermControl`
or visible window. It looks up the requested GUID in the live content table,
using the existing independent index for managed records. Ordinary GUIDs may
be supplied by settings: ambiguity, an empty ID, a helper, a replacement in
progress or a retired record returns no snapshot. Revalidate registration
after sampling, without holding the registry lock across projected calls.
The result contains no object or handle that keeps the session alive.

Both paths use [SessionProcess](../../../src/cascadia/TerminalConnection/SessionProcess.h).
The connection samples root facts under its own lock. A signaled root can
have an exit code while a second client still keeps ConPTY connected. Only
independent records also report the transport end, parser drain, finalization
timestamp, claim/binding phase and generation. These are observations, not
an input route, a wait result or an atomic snapshot of the OS and parser.
The [B9 list](../../../src/cascadia/ut_app/HeadlessContent/ColdBindBackground.h)
uses this snapshot for PID and binding state. [U1](08-system-architecture.md#the-first-shared-split-adapter)
lets the same record borrow a real split or a new tab. The pane host can be
hidden and restored without changing the binding or restarting the process.
[U2](12-validation-and-proof.md#u2-real-powershell-session) reuses that path
for a separately selected PowerShell workload. Its command can complete with
no window. Only after the terminal seals does the list offer the final grid;
this does not make the retained shell a legacy pane or a new COM endpoint.
[U3](10-headless-rendering.md#u3-live-viewport-sizing) adds a per-binding
measurement ticket. The GUI determines available cells and validates the
frame; the owner serializes reflow and signal submission. A detached session
can still have a pending resize. No window object crosses that boundary.
[U4](08-system-architecture.md#foreground-entry-without-a-second-launch-path)
lets native GUI actions ask for that same lifecycle from the start. An
existing unmanaged connection does not acquire independent ownership merely
because it sits next to a managed one. [U5](08-system-architecture.md#concurrent-presentations)
allows several independently owned terminals to share a layout. Each one
retains a distinct connection, binding, input route and resize lease.

## Migration and exit tests

| Step | Change | Evidence required to advance |
| --- | --- | --- |
| TS1 | Inventory the current WT Protocol surface above. | Compare the command table to the CLI registrations, both server interfaces and the event sink. |
| TS2 | Define ownership and failure rules above. | Review the two disconnect cases against the [binding state machine](09-state-machines.md) and existing gates. |
| TS3 | Extract the first legacy read path behind an adapter, still in `WindowsTerminal.exe`. | Same status results and errors with a fake source and with live/kept pages; no change to discovery. |
| TS4 | Route the remaining legacy methods through the in-process services. | No direct `WindowEmperor`/`TerminalPage` dependency in COM dispatch. Run CLI, WTA, event, kept-tab and multi-window regressions. |
| TS5 | Prototype renderer synchronization, separate from command RPC. | Compare a full snapshot plus revisioned changes against the in-process screen. Test a missed revision, late frame, reconnect, reflow, wide cells, cursor, alternate screen, device loss and a slow client. Measure latency, CPU, memory and bytes transferred before choosing IPC. |
| TS6 | Move the runtime and endpoint to a user-session `TerminalServer.exe` only after TS5 and the relevant gates. | One registration owner per scope across package variants, no double launch or split registry, existing-only behavior preserved, explicit quit drains and releases. |
| TS7 | Run the GUI as a replaceable client. | Terminate a test GUI unexpectedly; a second GUI must show the original application PID, session, grid and subsequent output. Server loss must not silently recreate work. |

### TS3 first change: pane status

[Tests and limits](12-validation-and-proof.md#ts3-process-status)

`pane-status` and `wait-for` both use [GetProcessStatus](../../../src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp#L834).
[WindowEmperor](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L2169)
installs a [value-only directory](../../../src/cascadia/TerminalProtocol/PaneDirectory.h)
before COM activation. The adapter searches live and retained pages. Each
[page](../../../src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L596) still
resolves the exact leaf on its dispatcher before sampling the leaf's connection.
COM keeps argument checking and [JSON encoding](../../../src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp#L493).
A pane miss never calls `TryGetSessionSnapshot`. A detached B9 session is not
a legacy pane, even if a caller knows its GUID.

Characterize no match (`E_FAIL`), a matching pane without a control (`unknown`),
connected (`running`), missing or non-connected connection (`exited`), and
exit code known versus absent. Preserve `has_exit_code` and omission of
`exit_code` when unavailable. Test no live windows with a kept page separately
from no pages. A legacy `exited` projection is **not** evidence of managed
stream completion. A managed wait must use the separate [finalization
barrier](10-headless-rendering.md#finalization-barrier).

### TS4a: legacy pane directory

`ListTabs`, `ListPanes`, `ReadPaneOutput`, `GetProcessStatus` and
`GetSessionVariable` share one [read-only service](../../../src/cascadia/TerminalProtocol/PaneDirectory.h).
For these methods COM handles the output pointer, BSTR conversion and the
unchanged JSON mapping. It no longer traverses hosts, reads window properties
or calls a projected page. The [GUI adapter](../../../src/cascadia/TerminalApp/ProtocolPageSource.h)
takes a fresh `GetProtocolPages()` snapshot per call, not at installation.
Iteration is synchronous on the COM worker, after the host and kept-page
locks have been released. The page methods do their own dispatcher hops.

- Preserve GUI order and page-local tab indices. Filter by the full 64-bit
  window ID before reading a page. Propagate the tab ID unchanged, including
  `0` and `UINT32_MAX`. Stamp the owning window on each result. An empty
  directory returns a successful empty list, not a fabricated active window.
- Session reads stop at the first nonempty identity. No answer or a different
  identity fails the lookup. Empty content, no marks and a missing variable
  on a **found** pane are valid results. A page exception is not a miss.
- Process polling does not read window metadata. Pane listings and process
  status use the same [connection-owned PID observation](../../../src/cascadia/TerminalConnection/SessionProcess.h),
  not a borrowed process handle. The legacy [status projection](../../../src/cascadia/TerminalProtocol/PaneStatus.h)
  remains distinct from independent-session completion.

[TS4a validation](12-validation-and-proof.md#ts4a-legacy-pane-directory)
does not imply a packaged cross-process COM test.

### TS4b: live hosts and context

The presentation directory now covers `ListWindows`, `ListProfiles`,
`GetActivePane` and `GetPaneContext` as well. All nine GUI-dependent reads
use typed requests and results rather than calling a page from COM. The
[window adapter](../../../src/cascadia/WindowsTerminal/ProtocolWindowSource.h)
borrows a fresh `GetWindows()` snapshot during a synchronous visit. The
[page adapter](../../../src/cascadia/TerminalApp/ProtocolPageSource.h) supplies
the same projected methods used before extraction. Neither collection is a
persistent registry of GUI objects.

- **Windows.** Preserve host order. The largest activation timestamp wins,
  with the first host winning ties and `INT64_MIN` not selecting a host.
  Skip missing window logic without promoting a different host. No windows
  means a successful empty list, not one synthetic window per kept group.
- **Profiles and active pane.** Use only the most recent live host. Do not
  fall back to another window on a missing page or empty pane. Get effective
  profiles from that page, not the settings file. `GetSettings` remains an
  independent file read. The COM projection retains braces around profile
  IDs and omits an absent `agent_id`.
- **Context.** Preserve the limits of 1,000 lines and 100,000 characters,
  including metadata-only requests. An explicit nonempty GUID uses protocol
  pages, including kept pages, and never falls back to focus. An unresolved
  explicit request returns `HRESULT_FROM_WIN32(ERROR_NOT_FOUND)`. Without
  an explicit source, discard any supplied GUID and let the most recent
  live page resolve its effective source. Missing host, page or pane returns
  `E_FAIL`. Query `is_background_tab` on the answering page and add it only
  in the JSON result, not in the IDL. Keep failure diagnostics separate from
  the result.

The query service is still in-process. [TS4b tests](12-validation-and-proof.md#ts4b-window-and-context-reads)
cover selection and the page bridge, not a second executable.

### TS4c: pane commands

[PaneCommands](../../../src/cascadia/TerminalProtocol/PaneCommands.h) borrows
the same directory as the nine reads. It never resolves an address on one
snapshot and dispatches the mutation through another. Each call keeps its
snapshot alive through the synchronous visit. Only the [GUI adapter](../../../src/cascadia/TerminalApp/ProtocolPageSource.h)
constructs `NewTerminalArgs` and calls a projected page method. The COM
boundary retains BSTR conversion, direction parsing, native provider checks
and result encoding. There is no new control surface for independent records.

| Command | Selection and failure rules |
| --- | --- |
| Create tab, including native agent | Select one live host by full 64-bit ID, or the most recent host for ID zero. A missing page or empty receipt fails without a second launch. Only a supplied title can enable title suppression. |
| Native profile resume | Require a nonzero exact window. Distinguish `ERROR_NOT_FOUND` for a missing host from `E_FAIL` for a missing page. Return its original receipt directly. |
| Split, including native agent | Visit live pages in snapshot order. Ask each to resolve the supplied leaf on its own dispatcher. No split at a hidden anchor or fallback to an active pane. Stamp the answering window on the creation result. |
| Focus | Most recent live host first, then the others in their original order. The page can restore the addressed kept group or hidden leaf. No live hosts means no focus target. |
| Close, input, set variable | Search live and retained pages. Close is the normal pane-close request, not detach or a process wait. The page normalizes input LF to CR. Empty input to a nonzero ID is a no-op. An empty variable value removes the key. |

A negative lookup may advance the search. A thrown error does not. No action
can turn an unbound runtime GUID into an implicit legacy pane. See the
[command tests](12-validation-and-proof.md#ts4c-pane-commands).

### TS4d: event routing and subscriptions

[TerminalServices](../../../src/cascadia/TerminalProtocol/TerminalServices.h)
combines the directory, command and event routes with a subscription broker.
It is installed before the class factory starts listening. The COM adapter
still decodes the BSTR, uses the original classifier, normalizes broadcasts
and owns the agile sink references and MTA delivery workers. It no longer
searches windows, holds page identities or dispatches a XAML callback.

[PaneEvents](../../../src/cascadia/TerminalProtocol/PaneEvents.h) chooses a
single destination set per operation. The [GUI adapter](../../../src/cascadia/TerminalApp/ProtocolPageEvents.h)
posts a copy of the message to each selected page. Tab lookup by stable ID
remains on the page, never in the transport. A successful post does not mean
the UI processed it; the page can close before dispatch.

| Route | Destination and ordering |
| --- | --- |
| Autofix, status, availability, switch, close agent pane, agent state, chip target, sessions retired | Protocol pages, including kept pages. No subscriber broadcast. Confirmed installation also publishes the original payload once after posting. |
| Pane/session association | Track once before posting to protocol pages. A direct association is not a broadcast. |
| Paste request, context menu, registry refresh | Live hosts only. No activation-order selection or kept-only destination. |
| Resume in a new agent tab | Only the matching live window. A missing, zero or unresolved ID does not redirect to the active window. This is not the native resume receipt path. |
| Restart | Stamp a missing request ID once before posting to all live windows. Preserve a supplied nonempty ID. |
| Normalized broadcast | Mirror the association before publishing, except for a qualified native hook: enqueue that association first, before a possible GUI Reset. Recheck the original evidence at UI delivery. |

Window insertion, XAML readiness and subscription all retry VT observation.
The adapter deduplicates by weak page identity, not an address or numeric
window ID. The [page event path](../../../src/cascadia/TerminalApp/TerminalPage.cpp#L3250)
selects **either** the live page bridge **or** the [detached-session bridge](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1309),
including while a kept group is the only reason the process remains alive.

[EventSubscriptions](../../../src/cascadia/TerminalProtocol/EventSubscriptions.h)
orders publication, subscription changes and the existing master-only replay
under one lock. It stores queues, not COM instances. Each subscriber gets
its own 4,096-entry FIFO with drop-oldest backpressure. Repeated subscription
replaces the sink on the same queue. Unsubscribe removes and stops that
queue without joining a worker. An in-flight callback may finish, but a later
subscription gets a fresh queue. No subscriber callback runs under the broker
lock. See the [routing and delivery tests](12-validation-and-proof.md#ts4d-event-routing-and-subscriptions).

This completes the in-process routing change, not a switch to a different
endpoint or an independent server.

### TS5a: a cross-process screen replica

[Try the read-only counter](README.md#try-the-ts5-screen-replica) ·
[Checks and measurements](12-validation-and-proof.md#ts5a-cross-process-screen-replica)

```text
fixed native client ↔ OpenConsole ↔ ConptyConnection ↔ ControlCore / Terminal
                                                        │ visible sample
                                     test owner process │
                                  ──────────────────────┼─────────────────────
                                        viewer process  │ snapshot or row patch
                                                        ▼
                                                 Replica → local DIB
```

The owner answers terminal queries, parses output and performs reflow even
when the viewer cannot read or does not exist. The viewer receives neither
raw VT nor a handle to the connection. It has no parser, input route, or
command dispatcher. This experiment uses a test host, not the installed
Terminal, and does not change COM discovery or the existing U5 layouts.

**Capture.** [Capture](../../../src/cascadia/TerminalCore/Screen/Capture.h)
copies `Terminal::GetViewport()` and the active text buffer under one read
lock, not the application viewport returned by `GetBufferAndViewport()`.
The latter can be several rows below a user reading history. The sample
contains only visible rows. Cursor coordinates remain buffer-relative, so
a cursor below the visible window is not painted on the last visible row.
Selection is clipped to that window. Synchronized output defers publication
until reset or the existing deadline. An unsupported visible image or an
over-budget sample leaves the caller's last image intact.

The [value model](../../../src/cascadia/TerminalCore/Screen/Frame.h) keeps
UTF-16 cluster ends, continuation cells, padding, wrap flags, line rendition,
attribute runs, resolved foreground/background/underline colors, selection and
cursor style. The owner resolves palette changes even if no text changed.
`e` plus a combining acute and `中` occupy three code units and three cells,
but the exclusive ends are `2,3,3`, not `1,2,3`. A reader cannot reconstruct
cell boundaries by counting characters or re-measuring them in its own font.
No hyperlink targets, scrollback archive, search results, soft fonts, images
or composition buffers are transferred. A live sample is not a sealed
[final screen](10-headless-rendering.md#finalization-barrier).

**Ordering and repair.** The [prototype codec](../../../src/cascadia/TerminalCore/Screen/Replica.h)
is private and versioned. It writes fixed-width little-endian fields, not C++
object layouts. Each stream has an expected session and presentation
generation. A new viewer is given a new stream; its first accepted frame must
be complete. Wire revisions count published observations, not PTY reads,
parser mutations or application commands.

- Base zero replaces the whole screen. A size or primary/alternate switch
  requires a snapshot. Otherwise send complete changed rows in increasing
  index order, plus current viewport and cursor metadata. Cursor-only changes
  need no rows. An unchanged sample normally produces no packet.
- Accept a patch only against its exact base. On a gap, retain the last good
  screen and require a full refresh at least as new as the gap. Neither an
  old snapshot nor the belated missing patch can roll the display backwards.
  A wrong session or generation cannot supply even a full refresh.
- Validate the complete packet and the size of the **merged** image before
  committing any changes. The prototype allows at most 512 × 256 cells,
  524,288 UTF-16 units in aggregate, 32,767 per line, and 4 MiB per packet.
  These are experiment bounds, not product admission limits.
- One pending sample can replace another **before** numbering. A frame
  already handed to the consumer cannot be overwritten. Comparison, encoding,
  publication, acknowledgement and drawing all happen outside the terminal
  lock. This iteration still samples every visible row; sparse wire traffic
  does not imply sparse work in the parser's critical section.

**Test transport.** An [anonymous single slot](../../../src/cascadia/UnitTests_Control/ScreenReplica/Transport.h)
and events are inherited by one [viewer](../../../src/cascadia/UnitTests_Control/ScreenReplica/Viewer.cpp).
The test can ask for a canonical full image back to check every byte. Normal
measurement and demonstration frames get an acknowledgement only. A quiet
terminal is not a disconnect. Stopping the viewer never closes a session by
itself: the demo owner decides whether to replace the viewer or end the test.
The generation values in this fixture are controlled by the test owner, not
new public binding handles.

The GDI control remains available. Recreating its DIB is not evidence of
Atlas rendering or of DXGI device recovery.

### TS5b: native Atlas viewer

[Try the viewer](README.md#try-the-ts5-screen-replica) ·
[Pixel oracle and measurements](12-validation-and-proof.md#ts5b-native-atlas-viewer)

The same owner now has two read-only display options. The [Atlas target](../../../src/cascadia/UnitTests_Control/ScreenReplica/AtlasViewer.vcxproj)
links the production renderer, Atlas, buffer and types libraries. It does not
link Terminal Core, `TerminalConnection` or XAML. The surrounding diagnostic
banner is Win32; the terminal pixels come from the Atlas D3D11 backend on its
own child HWND. This is not a transfer of the owner's swap chain.

```text
Terminal + ControlCore  →  sample  →  numbered packet
                                            ↓
                           validated client Replica
                                            ↓
                      viewport-only TextBuffer + IRenderData
                                            ↓
                    Renderer → AtlasEngine → local DXGI swap chain
```

**The display cache is not a session.** [AtlasSurface](../../../src/cascadia/UnitTests_Control/ScreenReplica/AtlasSurface.h)
implements the renderer's existing `IRenderData` contract. Its local buffer
contains only the visible rows. It has no scrollback, VT processor, execution
identity, reader, input writer or command handling. Its coordinates start at
zero. The adapter subtracts the visible top from the absolute cursor row and
hides an offscreen cursor. It preserves the owner's cell widths, wrapping,
line rendition and selection. The renderer still derives the cursor's glyph
width from the buffer; overwrite mode affects cursor height instead.

**Preserve rendering decisions.** The private TS5b packet adds the effective
default foreground and background and a per-run bold decision. A brightened
indexed foreground and an intense RGB foreground can resolve to the same
color but use different font faces. Translating both to RGB first and then
asking the renderer to choose the weight loses that distinction. Similarly,
reverse video, faint, concealment and the blink phase already contributed to
the transmitted colors and must not be applied twice. A TS5a packet is not
silently interpreted as TS5b. This change does not touch the WT Protocol.

**Damage and recovery.** The replica records the row indices from the last
successful transaction only. A cursor-only change writes no rows to the
renderer cache. A new binding, keyframe, geometry change or skipped display
revision rebuilds all rows. A packet gap needs an owner refresh. In contrast,
loss of a local D3D device needs a local redraw of retained rows, not a new
packet, binding or terminal. F5 exercises the `DXGI_ERROR_DEVICE_REMOVED`
handling path with a Debug-only, per-engine, single-frame probe. R actually
exits the viewer process and requires a new generation and full image.

**Limits.** This is a single-threaded, fixed-font, opaque diagnostic viewer.
It does not replace the normal XAML render loop. The tests use deterministic
cursor visibility and do not establish physical input, IME, accessibility,
font-setting changes, transparent surfaces, soft fonts or graphics support.
Tests of physical device loss, real cross-monitor DPI, sustained workloads
and multi-view resource usage remain open. Do not select an IPC mechanism
or move the registration to `TerminalServer.exe` on this evidence alone.

### TS5c: interactive Atlas viewer

[Try the shell](README.md#try-the-ts5c-powershell-viewer) ·
[Evidence](12-validation-and-proof.md#ts5c-interactive-powershell)

The viewer is now replaceable **while editing a command**. The owner and
PowerShell have different jobs: the grid remembers how the prompt looks;
PSReadLine remembers what the user can edit. Transferring only the displayed
text to a new shell would reproduce neither the editor nor the runspace.

```text
pwsh.exe ↔ OpenConsole / ConPTY ↔ ControlCore + Terminal (test owner)
                                     │                      ↑
                    snapshot / delta │                      │ ordered input
                                     ↓                      │
                                screen replica → Atlas + Win32 HWND
                                            (one viewer process)
```

**One owner, one stream at a time.** [ShellOwner](../../../src/cascadia/UnitTests_Control/ScreenReplica/ShellOwner.h)
starts the fixed U2 workload in a separate `TE.ProcessHost.exe` layout. A
private Debug connection build, not the ordinary DLL or the U5 layout,
selects this host. Each binding creates its own viewer, anonymous mapping,
requests, replies and stop event. The viewer has no ConPTY handle, parser,
command execution API or access to the owner's text buffer. Its first screen
is a snapshot. Replacing it discards the display cache, not the session.

**Input is not screen damage.** The [return channel](../../../src/cascadia/UnitTests_Control/ScreenReplica/Interaction.h)
contains at most 512 typed observations, copied out before dispatch. A poll
is permitted even when no pixels have changed. Every batch names a session,
binding and first sequence number. Acknowledgement means the owner accepted
that prefix, not that the application read it. Consecutive drag samples or
sizes for one frame can collapse; keys, committed Unicode scalars, focus
transitions and lifecycle actions cannot. On overflow the viewer fails rather
than evicting a key or publishing a partial batch. Never replay an uncertain
input to a replacement.

The owner checks the **whole** batch before dispatch. Events must refer to
the preceding or newly presented frame, in order: the user can type while
the next frame is being prepared. The frame includes viewport origin, grid
and primary/alternate identity. Pointer coordinates are checked again against
the live viewport. Focus is required for input, replacement and termination;
a window may detach before its first frame. The last action closes the gate.
The real window requires `Present1 == S_OK`; an occluded frame is not a new
input target. A different, explicit test mode uses WARP readbacks with no
visible window and no desktop input. It is never a fallback for manual use.

**Interpret once.** [ShellWindow](../../../src/cascadia/UnitTests_Control/ScreenReplica/ShellWindow.h)
handles local Win32 messages, IME result strings, pointer positions, focus
and display measurements. In-progress composition stays in that HWND and
blocks replacement and detach. Only committed text crosses the boundary.
The owner applies keyboard and mouse modes, selection, scrollback, VT
responses and resize using the existing core. A Win32 character represents
a key-down: the matching key-up matters even for adjacent identical letters.
There is no clipboard path. A viewport change does not change the binding.
The viewer measures full cells at the Atlas font DPI (96–192 in this lab),
with a 40 × 10 to 200 × 72 grid. Only the owner changes the actual terminal.
When detached it retains the most recent size. A replacement requests that
size, reduced if necessary to fit the monitor's work area.

**Lifetimes.** Ctrl+Shift+R retires the viewer and requests a fresh generation;
X retires it and parks the owner instead. The same staged launcher signals a
payload-free, layout-specific wake event. The owner waits on both the wake
and connection end, bounded by the original 15-minute deadline. `exit`, a
confirmed stop or expiry ends the experiment. A new launch after that is a
new session. Neither restoring a prompt from an image nor replaying its input
is a recovery strategy.

This remains a test owner, not a second `ContentManager`, a GUI transfer of
U5, a new `wtcli` endpoint or the production `TerminalServer.exe`. The pump
is serialized and polls even on a quiet grid. The next questions are latency
under sustained output, slow and lost viewers, real IME and multi-monitor
experience, and integration with the existing owner and GUI adapter.
