---
id: analysis
title: Analyze a recording
description: Select audio, inspect its spectrum and choose an investigation tool.
section: Investigation
order: 10
revision: 4
---

## Navigate the recording {#navigation}

The **Signal** page shows the whole track in the navigator at the top. The framed area is the part loaded in detail below it. Click the navigator to centre the detailed view there, or drag to choose the range to load. Annotations and findings appear as coloured marks.

The detailed views share one time axis: the marker lane, the waveform with its time ruler, the spectrogram and the average spectrum. Use the wheel to zoom, Shift+wheel to scroll and the middle button to pan. When you zoom far into a long range, choose **Load the visible range in full detail** in the toolbar. The toolbar also hides or shows the marks, the spectrogram and the spectrum, and its **Floor** setting hides the background noise of the spectrogram. Loading a view records nothing in the case. Uncompressed PCM files (WAV, W64, AIFF) are read directly at the requested position, so the end of a long recording loads as fast as its start. Compressed formats are decoded from their start to keep exact frame numbers. A detailed view covers at most about 12 million frames, about 4 minutes at 48 kHz.

## Measure on the spectrogram {#measure}

Hover the spectrogram to read the time, frequency and level under the pointer. Right click a point to set a measurement reference: the tooltip then also shows the time difference (with the matching repetition rate), the frequency difference and the level difference. Use it to measure the spacing of harmonics, the duration of a tone or the rate of a periodic noise. The ruler button of the toolbar clears the reference. The scale button switches the frequency axis to a logarithmic scale, which spreads out the low frequencies where hum and speech fundamentals lie; Ctrl+wheel zooms in frequency.

## Select time, channels and frequencies {#selection}

Drag on the waveform to select a passage. A click places the cursor and clears the selection; a double click also clears it. The **Selection** tab of the inspector shows the range as times or frames: frames start at zero and the end of a range is exclusive. Choose **Whole track** to analyse everything.

Under **Channels**, choose a single channel, the mono mix or the difference of two channels. Under **Frequency band**, enable a band or pick a preset such as telephone speech or mains hum.

Press **Space** or choose **Play selection** to listen. With a band enabled, playback is filtered to that band. Without a selection, playback starts at the cursor.

The **Listen** section offers listening aids for difficult recordings: **Loop** repeats the passage (also **L** or the loop button of the command bar), **Speed** slows down or speeds up playback from 0.25x to 2x (the pitch changes too), **Normalize** raises the passage to a -1 dBFS peak, **Gain** adds up to 30 dB, and **Noise reduction** subtracts the steady noise estimated on the quietest parts of the passage. Band presets such as telephone speech, rumble removal (high-pass) or hiss removal (low-pass) filter what you hear. These aids change only what you hear: they never modify the evidence or the recorded results, and noise reduction can create artefacts, so never judge the evidence from processed audio. The **Processing** list below these aids adds restoration and isolation filters, and the **Spectrogram regions** section isolates a sound drawn on the spectrogram: see [Isolate and analyse sounds](doc:tools).

## Run an analysis {#measurements}

Open the **Analyze** tab. Tools are grouped by purpose and can be searched by name or description. The card of the selected tool explains what it measures, which part of the track it reads, the channels and band it uses and the files it needs. Spectral tools show the FFT size, the overlap and the window, together with the resulting frequency and time resolution.

Choose **Run analysis** or press **Ctrl+Enter**. A message explains what to correct when a setting is invalid. Each result is recorded in the case with its analyzer version, range and settings.

Run **Signal preview** to record the waveform, spectrum and spectrogram of a range. Use **Spectral peaks**, **Welch power spectral density** or **Channel statistics** for frequency and level measurements. **Signal anomalies** locates passages worth listening to, including silence, clipping and changes in level or spectrum.

## Investigate structure and provenance {#forensic-tools}

| Tool | Evidence to examine |
| --- | --- |
| Discontinuities | Compare decoded positions and media timestamps with signal changes. The tool always reads from the start of the track. |
| Recording comparison | Choose the second recording and review aligned, missing, added and repeated passages. |
| Container and encoding | Inspect WAV and BWF metadata or MP3 encoding traces. With a second recording, compare two MP3 encodings. A cutoff is a clue to investigate. |
| Least significant bits | Inspect integer PCM for unusual activity in the low bits. |
| DTMF tones and ENF | Locate tone symbols or compare the electrical network frequency trace with a reference at a known cadence. |
| C2PA provenance | Review manifest validation and signer trust, optionally with a sidecar manifest. |

Tools that need another file show a **Choose…** button in their card; you can also set these files in **Settings**. An ENF reference JSON contains `cadence_seconds` and a `frequencies_hz` array. Use `null` for an absent reference sample.

## Read the results {#results}

The **Results** page lists every recorded result with its range and a short summary. Filter the list by text or kind. Select a result to read its details: charts for spectra, spectrograms, waveforms and ENF traces, and tables for findings, discontinuities, comparison changes, DTMF symbols and speech segments. **Show in signal** and the arrow buttons of a table select the passage and display it on the Signal page. A recording comparison also draws both recordings one above the other, with the aligned passages joined and the missing, added and repeated passages highlighted. **Include in the report** chooses whether the result appears in the HTML report.

## Evaluate synthetic speech {#speech}

With ONNX Runtime enabled, open **Settings** and install the pinned AASIST weights by downloading or importing them. Select a range containing speech and run **Synthetic speech**. Review the model revision, score, thresholds and any inconclusive result alongside the audio and the other evidence: the score is an indication, not a proof.
