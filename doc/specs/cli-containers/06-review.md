# Evidence and decision register

[Overview](README.md) · [Final review and scope](16-architecture-review.md)

Use this checklist alongside the [M0–M5 roadmap](07-technical-roadmap.md).
The [register](#decision-register) records proposed answers, not approvals or
passing end-to-end tests. The linked contracts define behavior; the
[verification plan](12-validation-and-proof.md) identifies the required evidence.
The [reverse review](14-design-resolutions.md) maps DC-01 through DC-12 to
invariants and tests that would disprove each proposed resolution. The
[scenario walkthroughs](15-scenario-walkthroughs.md) trace S1–S10 across
contracts, including the cases where refusing an operation is correct.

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

M0 reviewed the branch at `983da8d85` (code from `e81b04d2e`). Current
[content retention](../../../src/cascadia/TerminalApp/ContentManager.cpp#L1074),
[owner shutdown](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp#L1171)
and [control transfer](../../../src/cascadia/TerminalControl/TermControl.cpp#L515)
are reusable, but none proves a cold headless start. In particular, the
[current split caller](../../../src/cascadia/TerminalApp/TerminalPage.Protocol.cpp#L849)
focuses the anchor, reads the PID before layout and does not check the split
result. A UI creation result is not the proposed process receipt.

The following **historical comparison** pins the fork at `06cb0284` and a
local checkout at `f6c55387`. It explains the original requirements, not the
current feature list or the version installed on a user's PATH.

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

## Decision register

**Core** is required by the first profile. **Conditional** needs an identified
mechanism and review before the named capability is enabled. **Deferred** means
reject the operation, not guess at its semantics. G1–G6 refer to the
[verification plan](12-validation-and-proof.md). The responsible component owns
the evidence; its presence in the table is not sign-off.

| ID | Scope | Decision and reason | Owner / evidence |
| --- | --- | --- | --- |
| P0.T1 | Core | [Initialize cells independently](10-headless-rendering.md). Preserve protocol deadlines, presentation definitions and last-chunk ordering without a paint cycle. | ControlCore and ConPTY / G1, G2 |
| P0.T2 | Core | [Retain independent content](08-system-architecture.md) with a tray-independent recovery path and account for buffers until actual release. | ContentManager and WindowEmperor / G2 |
| P0.T3 | Core | [One claim and one committed view](09-state-machines.md). Prepare without side effects, verify the exact destination incarnation and fence stale callbacks. | TerminalApp / G3 |
| P0.A | Conditional | One [recipient scheduler](00-agent-interaction.md) must arbitrate native and structured actions; otherwise offer only verified actions. | Provider adapter / G5 |
| P0.B | Conditional | Register a bounded continuation before dispatch. For [group waits](00-agent-interaction.md#waiting-for-a-group), count final dispositions of distinct members, not messages. | Recipient runtime / G5 |
| P0.C | Conditional | Human guidance first at a shared safe point; first committed answer wins. [Handback](00-agent-interaction.md#human-control-and-presentation) never revives old automated actions. | Recipient runtime / G5 |
| P0.1 | Conditional | [Local approval per verified channel](11-protocol-and-authorization.md). No ambient rights or implicit grant for another invocation. Block M3 until the binding and legacy projections are qualified. | WT Protocol and approval UI / G4 |
| P0.2 | Core | [Issue to the logical caller before execution](11-protocol-and-authorization.md#the-logical-caller-keeps-the-reference). Retain outcomes separately from the screen. Expiry never makes the same reference executable again. | Owner operations / G2, G4 |
| P0.3 | Core | [Independent native launch](01-launch.md) with explicit argument convention. Reject direct attached launch, scripts, WSL and connected lifetime in this profile. | ConPTY and WT Protocol / G2, G4 |
| P0.4 | Deferred | [Replacement](02-identity-and-lifecycle.md) requires proven process ownership, fresh binding, cleared history and a defined retirement failure path. | TerminalApp / additional replacement tests |
| P1.1 | Core | [Exact placement](03-layout.md) only. Reject an unmeasurable split; common geometry is unavailable when cell metrics differ. | TerminalApp / G3 |
| P1.2 | Core | [Bounded screen and wait](04-observation.md), not a broadcast. Streaming and replay need separate capacity and privacy qualification. | ControlCore and WT Protocol / G1, G4 |
| P2.1 | Deferred | Prefer a [provider-owned protocol](05-connected-io.md). No new transport until a specific unmet requirement is demonstrated. | Integration owner / G5, G6 |
| P2.2 | Deferred | No implicit transfer on disconnect. Handoff requires an autonomous recipient and committed acknowledgment ordered against expiry. | Integration owner / additional handoff tests |

### Scope of the decision

The [M0 review](16-architecture-review.md) selects the grid, parser, reply and
lifetime boundaries for an internal test. It does not approve the full profile.

- **M1.1:** demonstrate the cell-first path, early reply ordering, active-grid
  snapshots and visible initialization regression tests. No new user launch.
- **M1.2:** verify real ConPTY behavior, no-tray recovery and measured resource
  costs. Review retention and close policy before independent admission.
- **M2:** demonstrate same-dispatcher placement, group exclusion, exact rollback
  before commit and recovery after a failed first frame.
- **M3:** identify and review the actual caller binding and demonstrate that
  every managed projection honors it. Unattended delegation is not included.
- **M4–M5:** identify a versioned interface and [result owner](05-connected-io.md#who-keeps-the-result).
  Verify ordering, cancellation and delivery after helper loss separately.
  Do not mark a provider supported by design.
