---
id: overview
title: CyAudioLab manual
description: Open a recording and choose an investigation workflow.
section: Getting started
order: 0
revision: 1
---

CyAudioLab examines local recordings and keeps the measurements and evidence needed to replay them. The standalone interface presents the same analysis engine available to C++ applications.

```image
{"id":"desktop","src":"assets/workbench.png","alt":"CyAudioLab displaying the waveform, spectrogram and spectrum of a generated test recording","controls":"minimal"}
```

## Open a recording {#open-recording}

Start the standalone application and select **Open audio**. The application displays the first 30 seconds and lists the audio streams reported by the decoder. Use **Source** to read the container, codec, track metadata and SHA-256. When a case contains several files, use **Case actions → Select source** to switch between them.

## Choose a workflow {#workflows}

- [Inspect and listen to the signal](doc:analysis#selection) with a frame or frequency selection.
- [Compare recordings and check provenance](doc:analysis#forensic-tools).
- [Save, reopen and replay a case](doc:evidence#replay).

## Preferences and diagnostics {#options}

Use **Options** to change the language, theme or text size. In the same tab select auxiliary files and manage the optional speech model. **Diagnostics** shows recent operations and errors and provides a copyable log.
