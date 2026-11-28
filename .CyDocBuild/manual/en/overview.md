---
id: overview
title: CyAudioLab manual
description: Open a recording and choose an investigation workflow.
section: Getting started
order: 0
previous:
next: quickstart
kind: guide
revision: 5
---

CyAudioLab examines local recordings and keeps the measurements and evidence needed to replay them. The standalone interface presents the same analysis engine available to C++ applications.

Start with [your first investigation](doc:quickstart). You need a local audio file; the basic workflow does not require a model or an online service. A **case** is a JSON manifest of source files, annotations and recorded analyses, accompanied by any derived files. Opening a recording alone does not save a case.

```image
{"id":"desktop","src":"assets/workbench.png","alt":"CyAudioLab Signal page with the track navigator, waveform, spectrogram, spectrum and the Analyze inspector","controls":"minimal"}
```

## The workspace {#workspace}

The window keeps the same layout on every page:

- The **menu bar** gathers the file, case, analysis, view and help commands with their keyboard shortcuts.
- The **command bar** opens audio or a case, saves the case, plays or stops audio and shows the cursor position, the selection and the task in progress. Hover a button to read its action and shortcut.
- The **sidebar** switches between the investigation pages: **Overview**, **Signal**, **Results**, **Annotations** and **Integrity**. A badge counts the results and annotations or shows the last verification.
- The **status bar** summarises the active file, its format, its SHA-256 and whether the case is saved.

Long tasks run in the background. The command bar shows their progress and a cancel button; press **Esc** to cancel. An analysis started while another task runs waits in a queue.

## Open a recording {#open-recording}

Choose **Open audio file** on the **Overview** page, press **Ctrl+O** or drop a file on the window. CyAudioLab computes the SHA-256 of the file, decodes the whole track to draw its overview and loads the first 30 seconds in detail. It never modifies the original.

The **Overview** page then lists the evidence files of the case with their format, duration and hash, followed by the container, stream and metadata details of the active file. Use **Examine** to switch to another file of the case.

## Choose a workflow {#workflows}

- [First investigation](doc:quickstart): open a file, measure a passage and save a verifiable case.
- **Quick triage** on the Overview page runs the container inspection, channel statistics, anomaly scan, discontinuity search and provenance check on the whole track.
- [Inspect and listen to the signal](doc:analysis#selection) with a time, channel or frequency selection.
- [Compare recordings and check provenance](doc:analysis#forensic-tools).
- [Isolate a sound or reduce steady noise](doc:tools#noise-walkthrough).
- [Save, reopen and verify a case](doc:evidence#replay).
- [Solve a problem](doc:troubleshooting) with loading, playback, models or verification.

The **Next steps** card on the Overview page tracks the usual sequence: describe the case, open, analyse, annotate, save, verify, write the conclusions and export.

### Investigation map {#workflow-map}

Follow the connections to understand how the tasks fit together. Each node links to its guide. Use **Explore graph** to pan and zoom, or open the text view to read the same connections without using the canvas.

```graph
{"id":"investigation-map","nodes":[{"id":"open","title":"Open and describe","description":"Identify the original and describe the case.","x":0,"y":0,"outputs":[{"id":"next","label":"Continue","type":"exec"}],"link":"doc:quickstart#first-case"},{"id":"measure","title":"Select and measure","description":"Listen to the original, select a range and record an analysis.","x":340,"y":0,"inputs":[{"id":"in","label":"Original","type":"exec"}],"outputs":[{"id":"next","label":"Annotate","type":"exec"},{"id":"listen","label":"Listen","type":"exec"}],"link":"doc:analysis#selection"},{"id":"isolate","title":"Isolate a sound","description":"Create a derived listening aid while keeping the original.","x":340,"y":300,"inputs":[{"id":"in","label":"Selection","type":"exec"}],"outputs":[{"id":"next","label":"Keep method","type":"exec"}],"link":"doc:tools#regions"},{"id":"save","title":"Annotate and save","description":"Keep the manifest and its derived assets together.","x":700,"y":0,"inputs":[{"id":"in","label":"Notes","type":"exec"}],"outputs":[{"id":"next","label":"Verify","type":"exec"}],"link":"doc:evidence#save"},{"id":"verify","title":"Replay and export","description":"Check hashes and measurements before exporting conclusions.","x":1040,"y":0,"inputs":[{"id":"in","label":"Case","type":"exec"}],"link":"doc:evidence#replay"}],"links":[{"from":["open","next"],"to":["measure","in"]},{"from":["measure","next"],"to":["save","in"]},{"from":["measure","listen"],"to":["isolate","in"]},{"from":["isolate","next"],"to":["save","in"]},{"from":["save","next"],"to":["verify","in"]}],"title":"Investigation workflow"}
```

## Read this manual {#reading}

Expand a topic in the tree to see its subpages. **Previous** and **Next** follow the introductory path; the table of contents jumps to a section of the current page. Search with **Ctrl+K**, then narrow by content type or code language if needed. Switching between English and French keeps the same topic and explicit section. **My space** holds personal reader bookmarks and notes; these are separate from case annotations in CyAudioLab.

## Describe the case {#case-details}

Choose **Add details** in the **Case details** card of the Overview page, or **Case → Case details…**. Enter the case reference, the examiner, the organization, who requested the examination, when the evidence was received and how it was obtained (seals, media, chain of custody), then your conclusions. These details open the HTML report. Editing them does not invalidate a verification: they do not change any measurement.

## Points of interest {#points-of-interest}

The **Points of interest** card groups the indications of every tool that fall within one second of each other. Moments where several different tools agree, for example a level jump found by the discontinuity search together with clipping found by the anomaly scan, come first. Click a time to display that moment on the Signal page.

## Settings and activity log {#options}

**Settings** changes the language, theme, density and text size, selects the auxiliary files used by some analyses and manages the optional synthetic speech model. It also shows the data folder that holds the models, preferences and log. The **Activity log** lists recent operations and errors and can be copied.

[Installation and updates](doc:updates) · [Migration from Ed25519](doc:updates#migration)

## Keyboard shortcuts {#shortcuts}

| Shortcut | Action |
| --- | --- |
| Ctrl+O / Ctrl+Shift+O | Open an audio file / a case |
| Ctrl+S / Ctrl+Shift+S | Save the case / save it under a new name |
| Space | Play or stop |
| L | Repeat the passage |
| Home | Cursor to the start of the selection |
| Ctrl+Enter | Run the selected analysis |
| F5 | Verify the case |
| Esc | Cancel the running task |
| Ctrl+1 … Ctrl+5 | Go to a page |
| F1 | Open this manual |
