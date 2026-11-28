---
id: troubleshooting
title: Solve a problem
description: Check loading, playback, optional models, case verification and the offline reader.
section: Help
order: 30
previous: evidence
next: plugins
kind: guide
revision: 1
---

Start with the symptom below. After each remedy, repeat the action and check the expected result. Use the [Activity log](doc:overview#options) to retain the exact error if the problem persists.

## A file does not open, or navigation is slow {#loading}

```details
{"title":"Opening fails","body":"**Check and remedy:** Check that the file still exists, is readable and is an audio format supported by your build. Read the decoder error in the Activity log. Try a known readable WAV to distinguish a file problem from an installation problem.\n\n**Expected result:** The file appears in Overview with its duration and SHA-256."}
```

```details
{"title":"Opening a long file takes time","body":"**Check and remedy:** The initial overview decodes the whole track. Wait for the progress to finish, or cancel with Esc before opening a different file.\n\n**Expected result:** The task finishes and the whole-track navigator appears."}
```

```details
{"title":"Seeking late in a compressed file takes time","body":"**Check and remedy:** Exact frame positions require decoding from the beginning. Select a shorter range and let loading finish; zoom alone does not load more samples.\n\n**Expected result:** The framed range appears in detail."}
```

```details
{"title":"A zoomed waveform lacks detail","body":"**Check and remedy:** Use **Load the visible range in full detail**. A detail view is limited to about 12 million frames.\n\n**Expected result:** The new detail view covers the requested passage, within the view limit."}
```

## Playback is silent or sounds different {#playback}

1. Check the output device and its volume, then select a passage containing audible signal.
2. In **Selection**, check **Channels** and **Frequency band**. A channel difference can cancel identical channels; a narrow band can exclude the sound you want.
3. Disable the processing steps and listening aids for a comparison. Return speed to 1x; other speeds change pitch too.
4. Play the same passage again, then re-enable only the aids you need.

**Expected result:** the original passage is audible with the chosen channels. If processing alone causes the problem, reduce its strength or replace its noise sample. See [the noise reduction tutorial](doc:tools#noise-walkthrough).

## An analysis cannot run {#analysis}

Read the selected tool’s card in **Analyze**: correct the range or settings and supply its required file with **Choose…**. Recording comparison needs a second recording; ENF comparison needs a reference with a matching cadence. An ENF reference uses `cadence_seconds` and a `frequencies_hz` array, with `null` for missing samples.

An analysis launched during another task waits in the queue. A missing optional capability is different from a queued task: **Synthetic speech** needs an ONNX-enabled build and its model; C2PA verification needs C2PA support. Installing weights does not add ONNX Runtime to a build that lacks it.

**Expected result:** **Run analysis** starts the tool and creates a result in **Results**. For unavailable optional capabilities, use a build that includes them or continue with the other tools.

## The synthetic speech model is unavailable {#models}

Open **Settings → Synthetic speech model** and read the local and shared model statuses.

- **Catalog inaccessible:** use **Get CyModelHub** to reach its official setup, or check the service installation. A custom service location can be supplied with `CYMODELHUB_SERVICE` before launching CyAudioLab.
- **Shared model absent:** choose **Install shared model** and wait for its download and verification, then **Refresh models**.
- **Working offline:** use **Import model file** with the exact pinned ONNX file. The application verifies its expected size and SHA-256; an arbitrary AASIST conversion or revision is not interchangeable.
- **Model still rejected:** keep the integrity error and obtain the matching file again. Do not rename another model to bypass a failed check.

**Expected result:** Settings reports a verified local or shared model and **Synthetic speech** can run on a speech range. Read its score with the [interpretation limits](doc:analysis#speech).

## Case verification reports a problem {#replay}

```details
{"title":"Missing source","body":"**Check and remedy:** Restore the original file to its recorded path. The manifest references it; it does not embed it.\n\n**Expected result:** Verification can read the source and compare its SHA-256."}
```

```details
{"title":"Different source hash","body":"**Check and remedy:** Check whether the file was replaced, edited or re-encoded. Restore the exact original from your retained copy.\n\n**Expected result:** The observed hash matches the recorded hash. Do not treat a new encoding as the same bytes."}
```

```details
{"title":"Missing derived file","body":"**Check and remedy:** Restore **cyaudiolab-assets/** beside the saved manifest, preserving its contents.\n\n**Expected result:** Derived excerpts and sidecars are found."}
```

```details
{"title":"Analysis unavailable or blocked","body":"**Check and remedy:** Restore the required analyzer, pinned model or exact external plugin version and library. Read the diagnostic.\n\n**Expected result:** The analysis runs again; its measurements can then be compared."}
```

```details
{"title":"Measurement mismatch","body":"**Check and remedy:** Read the expected value, observed value and effective tolerance. Check the inputs, analyzer version and parameters before drawing a conclusion.\n\n**Expected result:** A restored environment reproduces the result, or the remaining difference is documented in the report."}
```

Repeat **F5** after correction. A report export does not repair a case; keep the [case manifest and dependencies](doc:evidence#case-files) to reopen and verify it.

## An external plugin does not appear {#plugins}

In **Settings → Plugins**, open the plugin folders and read any loading diagnostic. Check that the library is in one of those folders, matches the platform and architecture, has its runtime dependencies and does not reuse an existing tool identifier. Restart CyAudioLab after installing it.

**Expected result:** the tool appears with its version and origin in Settings and in Analyze or Processing. For an old case, use [the exact recorded plugin](doc:plugins#plugin-replay).

## The manual opens blank, or an illustration is missing {#reader}

Open **Documentation/Documentation.html** from the extracted installation or checkout. Keep the complete **DocData/** folder beside it, including its scripts, styles and assets; copying only the HTML is insufficient. If necessary, restore the complete Documentation folder from the same distribution and reopen it. No web server is needed.

**Expected result:** the page tree, English/French selector, screenshot and investigation graph work locally. **Ctrl+K** searches the manual; a graph’s text view gives access to its nodes without panning. If the application cannot find the manual with F1, check that the Documentation folder is beside its executable.

## Keep enough information for support {#support}

Record the application version, operating system, exact error, selected tool, range and action that failed. Include the relevant Activity log excerpt. For a reader problem, also note the page link and browser version. Review paths, case details and screenshots before sharing them through the project’s issue tracker.
