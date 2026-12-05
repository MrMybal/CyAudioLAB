---
id: mcp
title: Connect an agent through MCP
description: Discover audio tools and documentation, then run controlled local API chains.
section: Reference
order: 44
previous: plugins
next: updates
kind: guide
revision: 1
---

## Connect the installed server {#connect}

CyAudioLab 0.1.3 includes `CyAudioLabMCP.exe` on Windows and `CyAudioLabMCP` on Linux, beside the desktop executable. In a client that supports MCP stdio, select this executable and pass `--config` followed by the absolute path to the supplied `mcp-host.json`.

The supplied configuration enables embedded Code Mode and the on-demand documentation index. It does not expose a recording automatically. Copy the configuration to a location you control when customizing it; keep documentation paths relative to that configuration or use absolute paths.

Add only the recordings you want to make available to the `sources` map, for example `"recording":"/path/to/recording.wav"`. On Windows use forward slashes or escaped backslashes. `allow` controls callable categories: `audio.*`, `analysis.*` and `resources.read` are included. Add `processing.*` explicitly if processing is needed. The desktop application does not open a server connection automatically.

## Discover before calling {#discover}

Ask the agent to list categories with `cy_tools_search({view:"categories"})`, then search the relevant category and describe a selected function. Categories include their function counts. All installed analysis and processing plugins remain discoverable, including operations the policy does not permit to execute.

`audio.sources` returns the configured identifiers. Probe a source to choose an audio stream. A frame interval is half-open: `[0,8000]` selects the first 8000 frames. Measurements and findings still require interpretation; processing returns derived audio data without changing originals or adding evidence to a case.

## Return only useful results {#execute}

Code Mode runs JavaScript inside the MCP application, without Node.js, a shell or an extra JavaScript service. The agent can call `cy_tools_execute` with this async function body:

```js
const ids = await tools.call('audio.sources', {});
const source = ids.sources[0];
const info = await tools.call('audio.probe', {source});
const stats = await tools.call('audio.measure', {source, stream:info.audio_tracks[0].stream});
return {rms:stats.rms, sample_rate:info.audio_tracks[0].sample_rate};
```

Only the selected return value and the completed native call count are transmitted. For a large result, use native `grep` with `text`, `ignore_case`, `limit` and `context_lines`. Continue through `cy_resources_grep` with the returned resource URI, cursor and the same options. Never repeat an operation just to obtain the next page. Retained results are private, bounded and temporary.

Set `code_mode:false` to use separate discovery and call tools. A script failure never replays or rolls back completed operations. Cancellation remains cooperative for native plugins.

## Read documentation on demand {#documentation}

`cy_tools_search({view:"documentation"})` lists the AI guide, MCP reference and complete CyDoc reader link. This loads metadata only. Read entries marked `readable:true` using `cy_resources_read`. The CyDoc reader link is resolved from the actual installation folder; use a client reader to open it. A reader link alone does not make every page available as an MCP resource.

The configuration's `read_file` explicitly registers a readable snapshot. `file` and optional `fragment` instead define a local reader link without loading its content. Other link formats remain available through their declared URI. No document is downloaded or read merely because its link appears in the index.
