---
id: quickstart
title: Your first investigation
description: Open a recording, measure a passage and save a case you can verify.
section: Getting started
parent: overview
order: 1
previous: overview
next: analysis
kind: guide
revision: 1
---

This tutorial takes one local recording from opening to a saved case and a readable report. Have CyAudioLab installed, a supported audio file such as a WAV, and a writable folder for the case. The tools used here require neither AASIST weights nor an external plugin.

## Open, measure and annotate {#first-case}

```steps
{"items":[{"title":"Open the recording","body":"Press **Ctrl+O** and choose the audio file. Wait for loading to finish, then open **Signal**.","result":"The Overview page lists the file and its SHA-256. Signal shows the whole-track navigator and the first 30 seconds in detail.","troubleshooting":"If loading fails or takes a long time, check [opening and navigation](doc:troubleshooting#loading)."},{"title":"Select and listen","body":"Drag over a short passage on the waveform. In **Selection**, check the time range and channels. Press **Space** to listen, then stop playback.","result":"The inspector shows the selected range. Playback lets you hear the passage before processing.","troubleshooting":"If nothing is audible, check [playback](doc:troubleshooting#playback)."},{"title":"Record a measurement","body":"In **Analyze**, choose **Channel statistics** and press **Ctrl+Enter**. Open **Results** and select the new result.","result":"A recorded result lists the measured range, settings and channel levels. Merely viewing the waveform would not create this record.","troubleshooting":"Read the selected tool’s range and input requirements if the run is blocked. See [analysis settings](doc:analysis#measurements)."},{"title":"Explain the observation","body":"Return to the passage in **Signal**. In **Annotate**, choose **New annotation**, give it a label and write what you heard or measured. Add case details from **Overview**.","result":"A mark appears on the passage and the annotation is listed in **Annotations**. Keep an observation distinct from an interpretation."}]}
```

## Save, reopen and verify {#save-and-verify}

```steps
{"items":[{"title":"Save the case","body":"Press **Ctrl+S** and choose a JSON filename in your case folder. Keep the original audio at its recorded location, and keep any **cyaudiolab-assets/** folder beside the JSON.","result":"The case no longer shows unsaved changes. The JSON is the file to reopen, rather than the exported report."},{"title":"Reopen the saved case","body":"Press **Ctrl+Shift+O** and choose that JSON manifest.","result":"The source file, annotation and recorded measurement are available again.","troubleshooting":"If a source is missing, restore its recorded path; see [source files and replay](doc:troubleshooting#replay)."},{"title":"Verify and export","body":"Press **F5** or choose **Verify the case** in **Integrity**. Read the source and analysis statuses, then choose **Export HTML report**.","result":"With the same source and analyzer, hashes and measurements agree. The report contains the selected results and case details.","troubleshooting":"A mismatch and an unavailable analysis need different remedies: see [verification](doc:troubleshooting#replay)."}]}
```

Continue with [signal navigation and analysis](doc:analysis), or follow [the noise reduction tutorial](doc:tools#noise-walkthrough). For handing a case to someone else, read [what to keep together](doc:evidence#case-files).
