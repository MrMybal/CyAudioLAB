---
id: analysis
title: Analyze a recording
description: Select audio, inspect its spectrum and choose an investigation tool.
section: Investigation
order: 10
revision: 1
---

## Select frames, channels and frequencies {#selection}

Drag on the waveform to select a range and click to position the playhead. The waveform and spectrogram share their time view. Frame indices begin at zero and the end of a range is exclusive. Under **Analysis**, select a track and a single channel, mono mix or channel difference. When using spectral tools, choose the FFT window size, hop and window function. Increase the hop or narrow the frame range to reduce the size of a spectrogram.

Choose **Play selection** to listen. Enable a frequency band to audition the band. Use **Filtered excerpt** or **Channel excerpt** when you want a derived WAV in the case.

## Measure the signal {#measurements}

Run **Signal preview** to store waveform, spectrum and spectrogram results. Use **Spectral peaks**, **Welch power spectral density** or **Channel statistics** for frequency and level measurements. **Signal anomalies** locates passages worth listening to, including silence, clipping and changes in level or spectrum.

## Investigate structure and provenance {#forensic-tools}

| Tool | Evidence to examine |
| --- | --- |
| Discontinuities | Compare decoded positions and media timestamps with signal changes. |
| Recording comparison | Select the second audio file and review aligned, missing, added and repeated passages. |
| Container and encoding | Inspect WAV and BWF metadata or compare MP3 encoding traces. A cutoff is a clue to investigate. |
| Least significant bits | Inspect integer PCM WAV for unusual activity in the low bits. |
| DTMF tones and ENF | Locate tone symbols or compare the electrical network frequency trace to a reference at a known cadence. |
| C2PA provenance | Review manifest validation and signer trust. Select a sidecar in Options when supplied. |

In **Options**, choose the auxiliary input needed for a comparison. An ENF reference JSON contains `cadence_seconds` and a `frequencies_hz` array. Use `null` for an absent reference sample.

## Evaluate synthetic speech {#speech}

With ONNX Runtime enabled, open **Options → Models**. Install the pinned AASIST weights by downloading or importing them. Select a range containing speech and run **Synthetic speech**. Review the model revision, score, thresholds and any inconclusive result alongside the audio and the other evidence.
