---
audience: internal
---

# CyAudioLab MCP integration

The optional `CyAudioLab::MCP` source-build library and `CyAudioLabMCP` native
stdio server use **CyMCPSDK 0.8.0**. The SDL3 desktop app does not start a server
implicitly. Core, UI and existing case files remain independent of MCP.

## Build and configuration

```sh
cmake -S . -B build/mcp -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCYAUDIOLAB_BUILD_MCP_SERVER=ON \
  -DCYAUDIOLAB_CYMCP_SOURCE_DIR=/deps/CyMCPSDK \
  -DCYMCP_BUILD_CODE_MODE=ON
cmake --build build/mcp --parallel 4
ctest --test-dir build/mcp --output-on-failure --parallel 4
```

Supply the normal FFmpeg and nlohmann-json dependencies. Windows builds use a
VS 2022 developer prompt, `FFmpeg_ROOT` and `CYAUDIOLAB_JSON_INCLUDE_DIR`.
`CYAUDIOLAB_BUILD_TOOLS=ON` and `CYAUDIOLAB_CYDSP_SOURCE_DIR` include all enabled
built-in plugin groups. Without a source path, CMake finds an exact installed
0.8.0 SDK package. A parent can instead provide the SDK targets before adding
this project. The installed Core package stays unchanged; MCP embedding currently
uses the source-build target via `add_subdirectory`.

For a library-only host set `CYAUDIOLAB_BUILD_MCP=ON`: the SDK's HTTP, AI, local
engine, process and MCP transport modules are not needed. Windows/Linux hosts
can build the stdio executable. Android hosts embed the library with NDK 26+,
a matching Android FFmpeg build, and `CYAUDIOLAB_BUILD_MCP_SERVER=OFF`. No desktop
UI or transport is required; enabling Code Mode alone does not provide FFmpeg.

`CYMCP_BUILD_CODE_MODE` defaults to ON when the integration is built; OFF remains supported. Runtime `code_mode:false` selects
ToolGateway even in an ON build; true selects CodeModeGateway. Requesting true
in an OFF build produces `Unsupported`. Build and test separate ON/OFF directories.
For offline Code Mode builds, set `CYMCP_QUICKJS_SOURCE_DIR` to QuickJS-NG 0.18.0
at `d7215b0ad3fc2c562e8317fd9bca058fd4863804`. QuickJS is statically embedded:
no Node.js, shell, JavaScript service or auxiliary executable is used.

Start `CyAudioLabMCP --config /absolute/path/host.json`. Copy
[`examples/mcp-host.json`](../examples/mcp-host.json), populate source IDs and
adapt documentation links. File paths are relative to the config file. URI
values are complete encoded URIs. The CyDoc entry's file path is resolved to the actual encoded local reader URI at startup.

| Setting | Default and behavior |
| --- | --- |
| `code_mode` | true in the shipped config; otherwise the compiled module availability |
| `allow` | empty; denies business operations and resource reads |
| `sources` | empty; explicit source ID → host-selected file map |
| `plugin_libraries` | empty; explicitly selected native plugins, loaded before serving |
| `max_decoded_samples` | 16777216 per selected input, including channels; overflow fails |
| `page_size` | 20 entries for tools/categories/documentation |
| `inline_bytes` | 16384; larger results become retained resources |
| `result_bytes` | 67108864 retained bytes total, SDK default 128 retained results |
| `result_ttl_ms` | 300000; expiry never replays an operation |
| `documentation` | absent/disabled; opt-in metadata plus explicit readable files |
| `trace_file` | absent; one host-owned capture when instrumentation is compiled in |

Grants match exact names or a category prefix such as `audio.*`. Grant
`processing.*` separately if needed. `resources.read` grants registered documents
and this connection's retained results. Metadata discovery shows all operations;
execution always uses the original Registry policy and schema validation.
The stdio child is one trusted local principal: use separate processes/configs
for different users. Embedded multi-user hosts supply authenticated principals
and their own policies, including checks of source IDs and `reference.source`.
All IDs in the configured source map are discoverable by that connection.

No arbitrary path/import/write operation is exposed to agents. Processing returns
audio data, changes no original file and does not record case evidence. Mappings
are copied; handlers retain shared ownership of plugins and their native libraries.

## Discovery and calls

Only five gateway tools are exposed initially, or six with Code Mode. Search
returns summaries; describe loads a selected full schema; call invokes the
original operation. No top-N pruning removes installed plugins.

```json
{"name":"cy_tools_search","arguments":{"view":"categories"}}
{"name":"cy_tools_search","arguments":{"category":"audio","query":"RMS"}}
{"name":"cy_tools_describe","arguments":{"name":"audio.measure"}}
{"name":"cy_tools_call","arguments":{"name":"audio.measure","arguments":{"source":"recording","frames":[0,8000]}}}
```

Categories are the prefix before the first dot: `audio`, `analysis`, `processing`.
Plugin IDs remain intact, e.g. `analysis.cy.loudness`, `processing.cy.dehum`.
Categories report `functions`, `total_categories` and `total_functions`.
Follow `nextCursor` with identical view/category/query filters. Full summaries
and parameter help remain searchable; schemas come from actual descriptors.

The audio facade exposes `audio.sources`, `audio.formats`, `audio.probe`,
`audio.measure`, `audio.waveform`, `audio.spectrum` and `audio.scan`. Every installed
plugin adds an operation. This is not a blanket export of C++ helpers, case
mutations, model downloads or the desktop UI. Hosts can add any other actual
operation to the supplied Registry without changing the gateway.

Selections accept `source`, optional `stream`, optional half-open `frames`, and
`channel:{mode:"single"|"average"|"difference",index?,other?}` (default: average).
Whole-track plugins ignore selected frames; file plugins read the source file.
Describe each plugin for parameters, bands, regions and reference requirements.
Bounds/defaults are preserved and checked again by `resolve_parameters`.
Processor results contain `samples`, `sample_rate`, `channels`, `first_frame`.

## Native grep without replay

```json
{"name":"cy_tools_call","arguments":{"name":"audio.formats","arguments":{},"grep":{"text":"wav","ignore_case":true,"limit":2,"context_lines":1}}}
```

The SDK invokes once, retains the complete result privately and returns matching
lines with context. Resume in `cy_resources_grep` with the returned `resource.uri`
and `nextCursor`, copying text, ignore_case, limit and context_lines exactly.
Never rerun the original command for another page. Search is literal (ASCII case
folding), with 1–100 matches and 0–5 context lines. A cursor expires after 60 s;
the result TTL is independent. A final empty page is valid. Resource reads follow
manifests and chunks. `ResultFilterFailed` means the operation already completed:
do not retry it. Neither grep nor the gateway runs external grep/ripgrep.

## Embedded JavaScript

Call `cy_tools_execute` with this async function body:

```js
const ids = await tools.call('audio.sources', {});
const source = ids.sources[0];
const p = await tools.call('audio.probe', {source});
const s = await tools.call('audio.measure', {source, stream:p.audio_tracks[0].stream});
return {rms:s.rms, sample_rate:p.audio_tracks[0].sample_rate};
```

Only the selected return value and completed call count reach the agent.
`tools.search`, `tools.describe`, `resources.read` and `resources.grep` are also
available. `tools.call(name,args,{grep:{...}})` filters natively before transfer
into the VM. SDK memory/time/transfer limits are unchanged; one handler worker
per execution is used. Plugin calls are serialized across VMs; independent
ordinary audio calls can run concurrently. A fresh VM has no Node, require,
shell, environment, filesystem or network API. Failure never replays or rolls
back completed native calls.

Cancellation/deadlines propagate through CallContext, decode callbacks,
OperationControl progress and PluginContext. Native cancellation is cooperative;
a plugin ignoring that contract cannot be forcefully interrupted in-process.

## Documentation on demand

```json
{"name":"cy_tools_search","arguments":{"view":"documentation","kind":"ai"}}
{"name":"cy_resources_read","arguments":{"uri":"cyaudiolab://documentation/ai"}}
```

`documentation.enabled:true` requires nonempty entries. Each entry has `id`,
`title`, `uri`, optional `kind` (ai/app), `format`, `mime_type`, `description`,
`language`, `version`. Formats `cydoc`, `markdown`, `html`, `pdf`, `openapi` and
custom labels are preserved as metadata, without parsing or downloading.

Only an explicit `read_file` registers a readable Resource callback. Registration
checks file size (16 MiB host limit); first authorized read/grep loads one bounded
immutable snapshot. Subsequent pages share it. The index never opens content.
`readable` reflects registration and policy. Register text pages alongside the
CyDoc reader link for agent-readable offline documentation: the reader link alone
does not expose the complete bundle. The shared ResourceRegistry also accepts
explicit host callbacks. No links or document bodies enter bootstrap definitions.

## Embedding, CLI connections and traces

Include `<cy_audio_lab_mcp/gateway.hpp>`, create a Registry with the host's policy
and ResourceRegistry with its read policy, register audio operations, then construct
`cy::audio::mcp::Gateway`. Supply both `gateway.tools()` and `gateway.resources()`
to MCP and retain them until transport workers join. Dynamic tools can be passed
to supported API adapters or Codex app-server. Codex exec, Claude Code and ACP
adapters use their native MCP configuration. Unsupported attachment never
silently selects another transport. This executable uses native MCP stdio:
configure the client command with arguments `["--config","/absolute/host.json"]`.
The agent CLI starts the application; JavaScript runs in that application.

Set `CYMCP_ENABLE_INSIGHT=ON` before building the SDK. It uses shared CyInsightLib
0.1.1 at `bc844721f2c1be0d037cc506be4f7d0d921329a4`, reusing the host target or
package. For offline sources set `FETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB` and
`CYMCP_INSIGHT_FETCH=OFF`. An installed SDK exports `CyMCPSDK_INSIGHT_ENABLED`;
keep its setting/ABI consistent. Deploy one shared runtime and its MIT notice.
Only the executable owns a session; `trace_file` explicitly starts it and it
outlives registries/workers. Libraries never start or stop one. All trace names
are static: no arguments, paths, links, queries, scripts, document bodies or
results are sent to tracing. Fixed startup errors go to stderr; stdout is MCP
only. Disabled tracing has no CyInsight dependency or evaluated macro arguments.

CTest covers discovery/categories, schemas, real audio/plugins, native grep
pagination without replay, policy/ownership/cancellation, lazy documentation,
concurrent requests and stdio. ON builds also run plain mode and multi-API scripts.
Instrumented tests capture traces and check private sentinel data is absent.
New tests use separate output folders. Python is a test dependency only. Run
parallel CTest and redacted Gitleaks worktree/history scans before committing.

SDK contracts: [CodeMode](https://github.com/MrMybal/CyMCPSDK/blob/v0.8.0/Docs/CodeMode.md),
[ToolDiscovery](https://github.com/MrMybal/CyMCPSDK/blob/v0.8.0/Docs/ToolDiscovery.md),
[ResultGrep](https://github.com/MrMybal/CyMCPSDK/blob/v0.8.0/Docs/ResultGrep.md),
[DocumentationIndex](https://github.com/MrMybal/CyMCPSDK/blob/v0.8.0/Docs/DocumentationIndex.md),
[Debugging](https://github.com/MrMybal/CyMCPSDK/blob/v0.8.0/Docs/Debugging.md).

Version 0.1.3 distributions include the server and mcp-host.json beside the desktop executable. Code Mode and documentation.enabled are enabled there. Pass --config with that file; adapt relative paths when making a custom copy. An entry file builds an encoded local reader URI, with optional fragment. read_file remains a separate explicit read authorization. The shipped source map is empty.
