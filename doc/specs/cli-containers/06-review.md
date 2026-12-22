# Evidence and decision gates

[Overview](README.md)

Use this checklist alongside the [M1–M5 technical roadmap](07-technical-roadmap.md).
Neither document reports passing end-to-end tests. Resolve the P0 questions
before choosing a host process, transport, IDL or CLI spelling. Record each
decision and its acceptance example in the relevant contract.

## First review: does the terminal need its view?

Use the [headless round trip](attachable-terminals.md) as the platform test.
Start a full-screen fixture before any UI layout, query and change its grid,
attach, detach, and attach elsewhere. The same program must keep processing
I/O between views. Count process starts and check terminal state, not just
screenshots. A background tab, a log viewer or a new client reconnecting to
an application server would not prove this property.

## First review: can a human and a parent work with one agent?

Start with [agent interaction](00-agent-interaction.md) and the available
[I/O paths](05-connected-io.md), not the spelling of a launch command. For each
integration, identify its session authority, its notification mechanism and
who can run the model next. Review these scenarios before choosing a transport.

| Case | Expected evidence |
| --- | --- |
| Worker asks while the parent awaits completion | The question releases the wait or reaches another authorized responder. No recursive model call, indefinite cycle or automatic permission grant. |
| Human and parent steer the same busy worker | The two senders and the exact run are visible. Human guidance goes first at a shared safe point; deferred agent guidance expires with that run. No input is echoed twice. |
| Human and parent both answer one question | One committed answer and one resume. The losing sender sees that the question is closed. A generic steer does not resolve it. |
| Two application clients, one server conversation | Opening a client does not duplicate assignment, transcript input or model calls. Switching conversations within one terminal rejects stale session actions. |
| Three workers finish while the parent is idle | Progress wakes no model. Observe-only stores results. One authorized wait-all continuation consumes three outcomes once even after a duplicate notification. |
| Result races Stop or Take over | A preserved result is visible, but cannot restart stopped work or restore a revoked writer. A draft or private user message is not forwarded. |
| TTY-only, or runtime lacks steering | No false delivery receipt. A human may use the native TUI; start a new turn only by an explicit supported action. |

## Baseline: do not confuse CLI syntax with guarantees

The two working baselines differ. The source links below pin the fork at
`06cb0284`; the comparison is the local checkout at `f6c55387`. These are
source observations, not a claim about the version installed on a user's PATH.

| Surface | Evidence on the fork | Difference or remaining question |
| --- | --- | --- |
| Target window and focus | [new-tab and split-pane][cli] pass background=true. New-tab passes window ID 0, which resolves to the [most recent window][target]. | The local checkout also exposes explicit window and background flags on new-tab. Neither syntax alone proves where input will go during a concurrent split. |
| Launch arguments | The [protocol][protocol] takes a command line. Only tab creation takes an explicit starting directory. | Both need a defined argv, execution source and per-launch environment contract. An adapter must not overload `-c`: it means command in wtcli, cwd for a tmux split. |
| Receipt | [Creation JSON][receipt] includes `session_id` (connection), `tab_id` (index), `window_id` and `pid`. [SplitProtocolPane][split] reads the PID before layout. [The split helper][space] can return early for insufficient space. | The local split helper returns a boolean but its caller does not check it. Check actual installation, process evidence and receipt binding on both paths. |
| Topology | [ListPanes][geometry] supplies rows but sets columns to zero. | The local checkout supplies columns too. Neither snapshot gives all origins, bounds, stable logical IDs and layout revision required for layout decisions. |
| Observation | [capture-pane][capture] selects scrollback or last prompt; [Subscribe][protocol] provides protocol events. | Neither is a private live worker stream. Keep screen snapshots, process outcomes and application messages distinct. |

[cli]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/tools/wtcli/main.cpp#L470-L527
[target]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp#L768-L793
[protocol]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalProtocol/TerminalProtocol.idl#L108-L134
[receipt]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/WindowsTerminal/TerminalProtocolComServer.cpp#L291-L298
[split]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L635-L677
[space]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalApp/TerminalPage.cpp#L6905-L6917
[geometry]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L228-L263
[capture]: https://github.com/vanzue/intelligent-terminal/blob/06cb0284ea25f754f6ec655d20b9a81fe09add2a/src/tools/wtcli/main.cpp#L433-L449

## What existing callers actually need

These examples motivate capabilities; none is a compatibility promise. A
provider name or a successful version probe is not evidence of a working team.

- **Terminal-hosted worker.** [Claude Teams](https://code.claude.com/docs/en/agent-teams)
  coordinates through its own mailbox. [An older Herdr observation][legacy]
  describes split followed by text and Enter. [PSMux's later notes][probe]
  describe a shell probe and replacement in the same pane. Test these as
  distinct versions. A POSIX launch string is not a PowerShell command.
- **Existing session.** [OpenAgent][omo] can allocate a placeholder and later
  [attach a client][attach]. Its [layout reader][grid] asks for real pane
  coordinates, window size and activity. An integration can instead launch an
  attach client directly. Count **one** execution even if two views appear.
- **Conditional changes.** [Oh My Codex][omx] checks ownership and a split
  receipt. A sequence of unrelated inspect and mutate calls is not an atomic
  condition. A [cmux compatibility handler][cmux] rejecting `if-shell -F`
  illustrates why accepting the verb is not enough. Consider a native backend
  before implementing arbitrary shell conditions or global tmux emulation.

[legacy]: https://github.com/david-lutz/herdr-claude-teams/blob/2c141f039434dad05780bd7aae2f25b805f5bfc7/openspec/changes/archive/2026-06-12-herdr-teams/design.md#L3-L21
[probe]: https://github.com/psmux/psmux/blob/2917fd3f26adee42d555a511695dc698ea2557e2/src/claude_compat.rs#L1-L32
[omo]: https://github.com/code-yeongyu/oh-my-openagent/blob/835dccab524615a63152b85c9bc8a910ae49d3b1/packages/tmux-core/src/tmux-utils/pane-spawn.ts#L86-L126
[attach]: https://github.com/code-yeongyu/oh-my-openagent/blob/835dccab524615a63152b85c9bc8a910ae49d3b1/packages/tmux-core/src/tmux-utils/pane-activate.ts#L25-L55
[grid]: https://github.com/code-yeongyu/oh-my-openagent/blob/835dccab524615a63152b85c9bc8a910ae49d3b1/packages/omo-opencode/src/features/tmux-subagent/pane-state-querier.ts#L20-L54
[omx]: https://github.com/Yeachan-Heo/oh-my-codex/blob/ab87da6adb1635561dc30ab56dc4d3023b22e1b9/src/team/tmux-session.ts#L369-L440
[cmux]: https://github.com/manaflow-ai/cmux/blob/1a7cc9caa9a49a8ca273b4f190adceb18d2122f7/CLI/cmux.swift#L30440-L30462

## Decisions still open

| ID | Decision | Proposed starting point | Evidence needed to close it |
| --- | --- | --- | --- |
| P0.T1 | What supplies the grid before the first view? | Use explicit cells or trusted defaults, retain the last valid size on detach and resize on successful attach. | Agree on size limits and test query replies, resize, alternate screen and Unicode without a measured panel. |
| P0.T2 | What keeps an unbound terminal alive and discoverable? | Retain content in the current Terminal process. Keep an explicit user path to show or close it, including after the last window closes. No crash recovery guarantee. | Decide the zero-window lifetime, retention budgets, exit policy and discoverability for live and exited content. Test bounded cleanup. |
| P0.T3 | What is the unit of attachment? | One interactive view per terminal. A whole retained tab keeps exclusive ownership of its members. | Race attach, detach, close and replacement. Confirm stale control callbacks cannot affect the new view and rollback never launches a duplicate. |
| P0.A | Which provider interface actually orders native input, agent messages and controls? | One authority per session. Advertise reply, steer, follow-up, cancellation and wake independently. | Trace a native submission and an agent message to the same run, or document the reduced guarantee. |
| P0.B | Who can authorize another model invocation? | Explicit assignment, follow-up or scoped continuation; no automatic wake for progress. | Specify expiry, budgets and timeout handling. Exercise observe, await and resume-once, including reconnect and duplicate results. |
| P0.C | How are competing human and automated actions resolved? | Human guidance first at a shared boundary, single committed answer, explicit takeover, separate approvals. | Demonstrate all first-review races above, including a non-yielding parent tool and unsupported input paths. |
| P0.1 | Which operations can an external caller request, and how is a grant issued and revoked? | Explicit opt-in with separate launch, read, input, replace and close scopes. No implicit access to sibling panes. | Trace a grant through approval, a move and revocation. A stale or unrelated request has no effect. |
| P0.2 | How long should a request outcome remain queryable? | Bounded per-owner retention, no automatic retry across owner restart. | Specify wait timeout, retention limit and expired-request response. Cover lost reply, crash and fast exit. |
| P0.3 | Which targets can the first launch contract support faithfully? | Start with native executables. Require explicit support for scripts, WSL distributions and shell syntax. | Round-trip argv/cwd/env examples on each supported backend; unsupported combinations fail before mutation. |
| P0.4 | What survives replacement, including history and descendants? | Keep the content and its placement, clear old input and private channels, and return the replacement connection's address. | Decide scrollback retention, graceful-stop timeout, descendant ownership, restart eligibility and fail-after-retirement UX. |
| P1.1 | Which measurements can we represent across mixed fonts, DPI and zoom? | Return unavailable rather than approximate authoritative geometry. | Define rounding and verify resize/reorder across two windows with different scales. |
| P1.2 | Which output sources and replay limits are appropriate? | Start with scoped snapshot plus lifecycle, not a continuous broadcast. | Define byte/time budgets, overflow behavior, privacy controls and reconnect semantics. |
| P2.1 | Which missing capability, if any, requires a *new Terminal transport*? | Keep the P0 interaction contract independent of its transport. Prefer an existing application protocol. | Demonstrate a concrete delivery requirement that cannot be met by the existing client, mailbox or RPC interface. |
| P2.2 | When can ownership pass to the user? | Explicit consent and acknowledgement; no silent handoff on disconnect. | Specify grace period, unsupported handoff, late ACK and cancellation ordering. |

A phase is ready for implementation review when its decisions have owners and
recorded outcomes, the examples in its contract have unambiguous expected
results, and rejection behavior is defined for older clients and servers.
