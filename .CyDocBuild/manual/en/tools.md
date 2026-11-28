---
id: tools
title: Isolate and analyse sounds
description: Spectrogram regions, processing chain and the built-in analysis tools.
section: Investigation
order: 15
parent: analysis
previous: analysis
next: evidence
kind: guide
revision: 2
---

Choose a task first: [isolate a sound](doc:tools#regions), [reduce steady noise](doc:tools#noise-walkthrough), [look for editing traces](doc:tools#authenticity), or [measure levels and tones](doc:tools#measurement-tools). The following catalog explains what each tool measures and where its interpretation can fail.

## Outline a sound on the spectrogram {#regions}

Hold **Shift** and drag on the spectrogram to outline a sound in time and frequency: a voice behind music, a tone, an engine, a click. You can also enable **Region tool** in the **Spectrogram regions** section of the **Selection** tab and drag without Shift. Each region appears as a numbered frame; draw several to isolate several sounds together.

The section lists the regions and offers:

- **Listen to the regions only** and **Listen without the regions**: the passage is played with everything outside (or inside) the regions attenuated, with soft edges in time and frequency;
- **Measure the regions**: records the energy, peak and centre frequency, bandwidth, duration and signal-to-noise ratio of each region;
- **Save the isolated sound in the case**: writes the isolated sound as a WAV file next to the case and records how it was produced;
- **Annotate the first region**: prepares an annotation with its time range and frequency band;
- **Use the first region as the noise sample**, for the tools that learn the background noise.

Regions are a working aid: they are not saved in the case, except through the results and excerpts that use them.

## Process what you hear {#processing}

The **Processing** list under **Listen** builds a chain of filters applied in order to what you hear. Choose **Add processing…**, enable or disable each step with its switch, open it to adjust its settings, and reorder it with the arrows. The chain applies to every playback, including the region auditions, before the gain and normalization.

The chain changes only what you hear. **Save the processed passage in the case** runs it on the selected passage and records the resulting mono WAV with the plugins, versions and settings used: the verification recomputes it and compares it with the saved file. A processed excerpt is a listening aid derived from the evidence, never evidence itself.

## Restoration and isolation filters {#filters}

Add these steps to the **Processing** chain. Each step shows its settings when you open it.

- **Mains hum removal** removes the 50 or 60 Hz hum and its harmonics with narrow notch filters. In **Automatic** mode it detects 50 or 60 Hz and refines the exact frequency on the first 30 seconds, even when the grid frequency drifts slightly.
- **Noise reduction** subtracts a steady background noise. Give it a **noise sample** (a passage of background noise only: **Use the selection** in its settings, or the first spectrogram region) for the best result; otherwise it estimates the noise on the quietest tenth of the passage. Stronger settings remove more noise and create more artefacts.
- **Equalizer** combines high-pass and low-pass filters with three adjustable bells, and presets: telephone band (300–3400 Hz), speech presence, rumble removal and hiss removal.
- **Level control** offers a leveller that raises faint passages toward a target level without pumping the background, a compressor and a downward expander that lowers what stays below the threshold. Every mode ends with a limiter at -1 dBFS.
- **Click removal** replaces very short clicks (a few samples) by interpolation.
- **Clipping repair** rebuilds the clipped peaks of short saturated runs with a smooth curve and lowers the level so that the restored peaks fit.
- **Channel tools** keeps the left or right channel, the mid (L+R) or side (L−R) signal, or the mid of the two channels after aligning their delay. Put it first in the chain: it replaces the channel choice of the selection.
- **Reference cancellation** removes a known sound — a song, a radio or TV broadcast — from the evidence, given the reference recording (**Reference recording** in the settings or in **Settings > Analysis inputs**). It finds where the evidence sits in the reference, then an adaptive filter subtracts the reference as it reached the microphone. Steady tones of the evidence can lose about 1 dB.
- **Spectral selection** keeps only, or removes, the regions drawn on the spectrogram. The region buttons use it.
- **Harmonic and percussive separation** keeps the sustained sounds (voice, tones) or the short sounds (clicks, impacts, footsteps).

## Tutorial: reduce a steady background noise {#noise-walkthrough}

**Goal:** make a passage easier to hear while retaining the original and the processing method. Start with an open recording that contains both the sound of interest and a short passage of the same background noise alone. If no such sample exists, the filter can estimate one, but check its artefacts carefully.

```steps
{"items":[{"title":"Learn the noise","body":"Select the noise-only passage on the waveform. Add **Noise reduction** to **Processing**, open its settings and choose **Use the selection** for the noise sample.","result":"The step has a noise sample drawn from this recording.","troubleshooting":"Choose a sample without speech or the sound you want to preserve; otherwise those components may also be attenuated."},{"title":"Compare the listening result","body":"Select the passage of interest. Play it with the step enabled, then disable the step and listen again. Adjust the strength conservatively.","result":"You can compare processed and original listening at the same passage. Stop increasing strength when speech or transients become distorted."},{"title":"Keep the derivation","body":"Use **Save the processed passage in the case**, then save the case. Add an annotation explaining why the excerpt was made.","result":"A derived mono WAV and its processing settings are recorded. Case verification can recompute it; the original stays unchanged.","troubleshooting":"Keep the derived file with the manifest’s **cyaudiolab-assets/** folder. See [case files](doc:evidence#case-files)."}]}
```

For a sound localized in time and frequency, use [spectrogram regions](doc:tools#regions) instead. Neither method establishes authenticity; base conclusions on the original and the recorded measurements.

## Authenticity tools {#authenticity}

These analyses look for traces of editing or of a previous encoding. Each result explains its limits in its notes; a negative result never proves that a recording is original.

- **Compression history** measures the effective bandwidth (where the spectrum drops) and compares it with typical encoder low-pass frequencies. It then searches the frame grid that MP3 (576 samples) and, optionally, AAC (1024 samples) leave in decoded audio: a sharp score at one offset indicates that the audio went through that encoder, even if the file is now a WAV. High bitrates (320 kbit/s), resampling and added noise can hide these traces.
- **Background noise consistency** follows the noise floor and the spectral shape of the background in segments of about a second. A sudden change of floor or of shape, compared on several segments before and after, often reveals a splice even when the cut itself is clean. Continuous speech or music without pauses raises the measured floor.
- **Repeated passages** finds parts of the recording copied elsewhere in the same recording (copy-move editing). It indexes landmarks of prominent spectral peaks, ignores steady tones such as mains hum, and confirms each candidate by correlation of the waveforms. Each repetition gives the copy, the original and their similarity. Copies that were time-stretched or mixed with other sounds may escape it.

## Acoustic tools {#acoustics}

- **Echo and reverberation** computes the cepstrum to find a delayed copy of the signal (an echo) and its strength, then repeats the measure on segments. A segment whose dominant echo differs suggests a change of room or a splice. Voice pitch, mains hum and periodic sounds also create cepstral peaks.
- **Long-term spectrum** averages the spectrum of the selection in third-octave, sixth-octave or fine bands. It reports the spectral centroid, the 95 % roll-off and the low and high cut-off frequencies. With a reference recording from the presumed device, it plots both spectra and their difference, and reports the RMS difference, the correlation and the largest deviation.

## Speech and events {#speech-events}

- **Speech activity** marks the passages that contain speech-like sound, using the energy of the telephone band (300–3400 Hz) above a running noise floor and the spectral flatness. It reports the total speech time and the segments. It detects energy, not words: continuous speech for several seconds raises its floor estimate.
- **Pitch and formants** follows the fundamental frequency of the voice every 10 ms (YIN method) and estimates the first three formants by linear prediction on voiced frames. **Show the curves on the spectrogram** draws these tracks over the spectrogram. The formants are indicative and assume one speaker; they are not a speaker identification.
- **Impulsive events** finds shots, impacts, door slams and clicks: sudden rises of level within a few milliseconds above the preceding background. Each event gives its peak level, rise time, decay time, duration and crest factor, and the table lists the intervals between events with their regularity.

## Measurements {#measurement-tools}

- **Region measurement** measures a band over the selection, or each region drawn on the spectrogram: band energy (a full-scale sine reads -3 dBFS), peak and centre frequency, bandwidth at -10 dB, duration and signal-to-noise ratio against the same band in the rest of the passage. It also draws the dominant frequency as a track.
- **Loudness and true peak** measures the integrated loudness (LUFS), the loudness range, the maximum momentary and short-term loudness, the true peak (4x oversampling) and the sample peak, following ITU-R BS.1770 and EBU R128. It is not a certified meter; beyond two channels it uses unit weights.
- **Tone and distortion** measures the dominant tone of the selection, or of the band: its precise frequency, level, harmonic distortion (THD and THD+N), stability and drift over 100 ms segments.
- **Stereo field** compares the first two channels in segments: correlation, delay between channels (GCC-PHAT within ±5 ms) and level balance. It flags identical channels (dual mono presented as stereo), inverted polarity and abrupt changes of delay or correlation, which can reveal an edit or a different device.

## File structure {#structure}

**File structure** reads the container itself without decoding the audio: RIFF/RF64/BW64 WAVE chunks with their INFO and BWF text, AIFF, MP4/M4A/MOV atoms with their dates and encoder tags, FLAC blocks and Vorbis comments, Ogg pages with their checksums, and MP3 tags with the Xing/LAME header. The table lists every element with its offset and size. The notes highlight what deserves attention: an encoder tag such as Lavf (the file was written by FFmpeg) or LAME, editing software, creation and modification dates that differ or are zero, data after the last element, truncation. It complements **Container and encoding**, which checks the WAV and MP3 structure in detail.
