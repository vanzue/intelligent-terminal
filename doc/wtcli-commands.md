# wtcli Command Reference

`wtcli` is the CLI client for the Windows Terminal Protocol. It looks up the
running Terminal via the `WT_COM_CLSID` environment variable, calls
`CoCreateInstance(CLSCTX_LOCAL_SERVER)` to obtain `ITerminalProtocol`, and
exposes a tmux-style command surface over its IDL methods. The
[Terminal Server inventory](specs/cli-containers/17-terminal-server.md#ts1-current-protocol-inventory)
maps each command to its COM calls and distinguishes the proposed architecture
from the current implementation.

`agent-hook` and `send-event` with an `agent.` topic instead use `GetActiveObject`
with the same fixed `WT_COM_CLSID`, then call the existing factory's
`CreateInstance`. These notifications never activate Terminal or retry through
`CoCreateInstance` if it is stopped or exits during the call. Native hooks remain
silent and exit successfully when disconnected; `send-event` reports the
connection failure, which cached hook wrappers already suppress. External
`agent.*` publishers still need only `WT_COM_CLSID`, but Terminal must be running.
`native-profile-resume`, `publish --existing-only` and `listen --existing-only`
also require a running factory. `set-env` is local; it does not connect.
Non-agent `send-event` topics retain normal COM activation.
WTA uses these opt-in modes for passive notifications and subscriptions so late
shutdown messages or listener retries cannot recreate Terminal. Explicit public
publication and listening retain their existing activation behavior by default.

`listen --existing-only` uses the same non-activating running-factory lookup and
reports a connection failure if it is unavailable; it never falls back to
`CoCreateInstance`. WTA passes this flag for every managed listener start/retry.
Public `listen` without the flag retains normal COM activation, including a
headless server. `--ready-token` emits its JSON marker only after `Subscribe`
succeeds, not merely after finding a factory.

`wtcli --json listen` converts numeric Unix-millisecond
`agent_event.params.payload.timestamp` values to UTC ISO 8601 strings, such as
`"2026-10-20T05:19:05.608Z"`. Existing timestamp strings and other event fields
are preserved. Plain `wtcli listen` and the original COM broadcasts remain
unchanged. Unsupported numeric timestamps or malformed JSON are reported on
stderr and forwarded unchanged; missing timestamps are not invented. Each event
still occupies one stdout line.

`publish --existing-only` uses that same non-activating lookup for passive
notifications. Every WTA-managed publisher passes this flag, including
`session_registry_changed` during shutdown. If Terminal is absent or its
running factory is closing/incompatible, the command reports the normal
connection failure without any activation fallback; WTA reports publication
failure through its existing warning path. Public `publish` without the flag
retains its activating behavior for both positional JSON and `--stdin`.

- Source: `src/tools/wtcli/main.cpp`
- Classic COM IDL: `src/host/proxy/ITerminalProtocol.idl`
- Primary in-tree caller: [WTA CLI channel](../tools/wta/src/shell/wt_channel/cli_channel.rs#L1065).
  See also [managed notifications](../tools/wta/src/wt_protocol_events.rs#L175).

## Global flags

| Flag | Effect |
|------|--------|
| `--json` | Emit machine-readable JSON. Required for any caller that parses output. |
| `--skip-authenticate` | Testing only: skip the compatibility handshake. Not supported by `get-pane-context`. |

## Commands

Examples use PowerShell. `$sid` stands for the `session_id` GUID returned by
`list-panes`, **not** the numeric tab index. For `list-panes` itself, `-t`
selects a tab. The last column describes production callers and integration
points, not test invocations.

| Command | Alias | What it does | Example | Used in repo |
|---------|-------|--------------|---------|--------------|
| `list-windows` | `lsw` | List all Terminal windows. | `wtcli --json list-windows` | ✅ `cli_channel.rs` (`list_windows`) |
| `list-tabs` | `lst` | List tabs in a window. `-w` defaults to the first window. | `wtcli --json list-tabs -w 1` | ✅ `cli_channel.rs` (`list_tabs`) |
| `list-panes` | `lsp` | List terminal panes, including hidden splits. With no filters, defaults to the first tab of the first window. `-t` alone passes the tab index across windows. | `wtcli --json list-panes -t 2` | ✅ `cli_channel.rs` (`list_panes`) |
| `list-profiles` | — | List effective active profiles, including dynamically generated agent profiles. Hidden and orphaned profiles are excluded. | `wtcli --json list-profiles` | Agent profile discovery via `terminal-agent.md` |
| `get-settings` | — | Read settings JSON. `--custom-acp-commands` projects the policy-allowed custom command catalog. | `wtcli --json get-settings` | ✅ `cli_channel.rs` (`get_settings`, `get_custom_acp_commands`) |
| `active-pane` | — | Return the effective source pane of the most recently active window. Used by commands with an optional pane target. | `wtcli --json active-pane` | ✅ `cli_channel.rs` (`get_active_pane`) |
| `capture-pane` | `capturep` | Read pane scrollback as text. `-l` caps line count. `--last-prompt` returns only the most recent completed shell prompt (requires OSC 133 shell integration). | `wtcli --json capture-pane -t $sid --last-prompt` | ✅ `cli_channel.rs` (`read_pane_output`) |
| `get-pane-context` | — | Resolve an explicit or effective source pane and return bounded context. Requires protocol 2.3 and `get_pane_context`. | `wtcli --json get-pane-context -t $sid --max-lines 30 --max-chars 4000` | ✅ `cli_channel.rs` (`get_pane_context`) |
| `pane-status` | — | Report `pid`, `state` (`running`, `exited` or `unknown`) and `has_exit_code`. `exit_code` is omitted when unavailable. | `wtcli --json pane-status -t $sid` | ✅ `cli_channel.rs` (`get_process_status`) |
| `new-tab` | `neww` | Create a new tab. `-c` command, `-n` title, `-d` cwd. `--background` leaves the new tab unselected; it does not launch a headless terminal. | `wtcli --json new-tab -c "pwsh" -n "build" -d C:\src` | ✅ `cli_channel.rs` (`create_tab`) |
| `native-profile-resume` | — | Internal: request a native profile resume tab in an exact window and return a creation receipt. | `wtcli native-profile-resume --help` | ✅ `cli_channel.rs` (`create_tab` resume branch) |
| `split-pane` | `splitw` | Split a visible pane. An explicit hidden anchor fails instead of splitting the active shell. `-d right\|left\|up\|down\|auto` (default `automatic`). `-H`/`-v` are legacy aliases for `down`/`right`. `-s` is size fraction; `-c` is the command to run. | `wtcli --json split-pane -t $sid -d right -s 0.4` | ✅ `cli_channel.rs` (`split_pane`) |
| `kill-pane` | `killp` | Close a pane. | `wtcli kill-pane -t $sid` | ✅ `cli_channel.rs` (`close_pane`) |
| `send-keys` | `send` | Send keys to a pane. `--raw` skips key-token translation; the page still converts LF to CR. | `wtcli send-keys -t $sid --raw -- "Enter"` | ✅ `cli_channel.rs` (`send_input`) |
| `focus-pane` | `focusp` | Focus the given pane. Can restore a kept tab and reveal a specific hidden split. | `wtcli focus-pane -t $sid` | ✅ `cli_channel.rs` (`focus_pane`) |
| `wait-for` | — | Poll `GetProcessStatus` on one COM connection until `exited`. `--interval` is in ms; `--timeout` is in seconds (`0` = forever). | `wtcli wait-for -t $sid --timeout 60` | ✅ [WTA CLI](../tools/wta/src/cli/wt.rs#L622) and [shell manager](../tools/wta/src/shell/shell_manager.rs#L376) |
| `listen` | — | Long-running. Subscribe to `ITerminalProtocol` and stream every event JSON line to stdout until Ctrl-C. `-t` filters by pane id; `--event` filters ordinary protocol events by top-level `method`, and filters `agent_event` by either that envelope name or its string `params.event` subtype. A trailing `*` wildcard is supported. `--existing-only` never activates Terminal. Internal callers use `--parent-pid` to terminate the listener if its owner crashes. | `wtcli --json listen --event "agent.*"` | ✅ `cli_channel.rs` (non-activating background listener task) |
| `send-event` | `se` | Publish an event using the `agent_event` envelope: sets `type=event`, `method=agent_event`, fills `params.event` from `-e` and `params.pane_id` from `-p`. Omitting `-p` publishes an empty `pane_id` meaning "source pane unknown" — it is **not** attributed to the focused pane, because guessing a pane corrupts session-to-pane binding, while an unattributed event is routed by `cli_source` instead. Extra params come from the trailing JSON object. | `wtcli send-event -p $sid -e agent.task.completed '{"exit_code":0}'` | [Hook debugger](../tools/wta/wt-agent-hooks/hook-debug/state-logger.ps1#L134), legacy PowerShell hook bundles and external agents. |
| `agent-hook` | — | Internal: forward a supported lifecycle event from stdin without activating Terminal. Silent, best-effort delivery. | `wtcli agent-hook --help` | ✅ [Native hook bundles](../tools/wta/wt-agent-hooks/README.md) |
| `publish` | — | Low-level escape hatch: forwards raw JSON straight to `ITerminalProtocol::SendEvent` with no envelope. Pass JSON as a positional argument for compatibility, or use `--stdin` for payloads that may exceed the Windows command-line limit. The two input forms are mutually exclusive. `--existing-only` prevents COM activation. | `Get-Content event.json -Raw \| wtcli publish --stdin` | ✅ `tools/wta/src/wt_protocol_events.rs` (non-activating managed notifications) |
| `info` | — | Print `WT_COM_CLSID`, connection status, protocol version, and the server's `GetCapabilities()` method list. | `wtcli --json info` | ✅ `cli_channel.rs` maps `get_capabilities` → `wtcli info` |
| `test-pipe` | — | Smoke test: connect, run `list-windows` + `get_capabilities`, print results. Diagnostic only. | `wtcli test-pipe` | ❌ Not called. Manual diagnostic. |
| `set-env` | `setenv` | Print the inherited `WT_COM_CLSID` as a shell-specific assignment (`-s powershell\|bash\|cmd`). No output if unset. | `wtcli set-env -s powershell` | Manual diagnostic; does not discover an absent CLSID. |

## Profile discovery

When a user requests a specific terminal profile, agents can run
`wtcli --json list-profiles` through their own shell tool before submitting
`create_workspace` through the existing session MCP. No additional MCP tool is
needed. The query reads the running Terminal's settings model, including dynamic
profiles and settings fragments, rather than reading `settings.json`.

JSON output is an object containing a `profiles` array. Each entry has `id`
(profile GUID), `name`, and `is_default`; managed agent profiles also include
`agent_id`, such as `copilot`. Command lines and environment variables are not
returned. Use the selected entry's `id` as `create_workspace.profile` or the
`--profile` argument to `new-tab` / `split-pane`. Preserve the user's requested
placement and direction. An agent profile launch is not task delegation.

This requires protocol 2.4 with the `list_profiles` capability. Older servers
return exit code 2 and `WT_PROTOCOL_UNSUPPORTED_LIST_PROFILES` on stderr without
calling the appended COM method. Query/connection errors return exit code 1.
Do not interpret either failure as an empty profile list or silently substitute
the default profile.

## Summary

- WTA uses the CLI channel, dedicated wait calls and managed publishers.
  `new-tab` and `split-pane` can also select the native-agent COM extension
  with `--agent-provider`.
- `agent-hook` and legacy `send-event` serve hook integrations; `list-profiles`
  supports agent-driven profile discovery. `test-pipe` and `set-env` are diagnostics.
- `GetSessionVariable` and `SetSessionVariable` are COM methods, not `wtcli`
  subcommands. The CLI does not expose independent container verbs yet.

## Native CLI regression tests

Native mock tests compile the real CLI parser and connection code with mocked
COM entry points. They verify default activation, class-unregistered recovery
through the running factory, existing-factory routing, and
failure without activation when the factory is absent or incompatible for
`listen` and both `publish` input forms; no Terminal or agent is launched.
They also check schema-aware event filtering, JSON-listener timestamp
normalization, raw-listener pass-through, existing ISO strings, unchanged
unrelated fields, and invalid timestamp handling.
Status cases check one `pane-status` read, `wait-for` polling on one connection
with the original target, and immediate failure of both verbs on a missing pane.
Profile-query cases cover successful and empty results, query failures,
malformed responses, and rejecting unsupported servers before invoking the
appended COM method.
From a razzle CMD session at the repository root:

```cmd
MSBuild src\tools\wtcli\wtcli.vcxproj /nologo /m /v:minimal /p:Configuration=Debug /p:Platform=x64 /p:SolutionDir=%CD%\ /p:ForceImportBeforeCppTargets=%CD%\src\tools\wtcli\tests\ListenerConnection.Tests.targets
bin\x64\Debug\wtcli\wtcli-listener-native-tests.exe
```

The test build uses a separate executable name and copies the adjacent proxy DLL
so the shared all-mode proxy initialization uses the built DLL in native tests.
Rebuild `wtcli.vcxproj` without
the test import to produce the normal product binary. WTA unit tests cover the
managed argument contract, bounded retries, and transient listener recovery
delivering a real mocked shell-error event to Autofix. The existing
`Feature.HookShutdown.Tests.ps1` package checks also exercise stopped/live
`listen --existing-only` alongside activating/headless compatibility; run them
only against an explicitly selected, matching deployed package with no existing
user processes.
