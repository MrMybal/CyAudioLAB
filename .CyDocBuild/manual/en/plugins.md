---
id: plugins
title: Extend with plugins
description: Add analysis and processing tools, and keep cases reproducible.
section: Reference
order: 40
previous: troubleshooting
next: updates
kind: guide
revision: 3
---

## Built-in and external tools {#plugin-kinds}

Every tool of the **Analyze** tab and of the **Processing** chain beyond the classic analyses is a plugin. CyAudioLab ships with built-in plugins written with the CyDSP library, and loads external plugins at start-up. A plugin is either:

- an **analysis**, whose result (measurements, events, curves, tables and notes) is recorded in the case and replayed by the verification;
- a **processing** step, used by the listening chain and by the processed excerpts saved in the case.

External plugins show "external" next to their name in the tool list.

## Install a plugin {#install}

Copy the plugin library (`.dll` on Windows, `.so` on Linux) built for your platform into one of these folders, then restart CyAudioLab:

- the `plugins` folder next to the CyAudioLab executable, for every user of this installation;
- the `plugins` folder of your CyAudioLab data, for your account only.

**Settings > Plugins** lists every loaded tool with its kind, version and origin, opens both folders and shows the libraries that could not be loaded and why. A tool whose identifier is already taken is refused.

If a library is missing from the list, follow [plugin troubleshooting](doc:troubleshooting#plugins). Installing a different revision does not make an old case reproducible: keep the exact library used by that case.

## Reproducibility {#plugin-replay}

A case records, for every plugin result, the plugin identifier, its version and the complete set of parameters. For an external plugin, it also records the SHA-256 of the library file. **Verify the case** replays the result with the installed plugin and compares the measurements:

- the same plugin, version and library replay normally and must match;
- a missing plugin, another version or a modified library marks the result **unavailable**: it is neither confirmed nor contradicted. Install the plugin that produced it to verify it.

Keep a copy of the external plugins used in a case with its files when you hand it over.

## Write a plugin {#develop}

A plugin is a shared library that exports the C function `cyal_plugin_entry`. It describes its tools in JSON (identifier, version, parameters, inputs) and exchanges raw samples and JSON results with CyAudioLab, so it can be written in any language that exports C functions. The developer guide `docs/plugins.fr.md` and the example `examples/plugins/example_plugin.cpp` of the source tree describe the interface, the result format and the rules that keep results replayable: deterministic computation, absolute frame numbers for events, and a new version whenever the algorithm changes.
