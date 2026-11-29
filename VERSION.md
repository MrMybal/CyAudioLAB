# CyAudioLab 0.1.2

[Français](VERSION.fr.md)

**In development.** The repository contains the C++20 engine, embeddable CyUI panels, and the standalone desktop application. Windows x64 and Ubuntu 24.04 x86_64 builds have been tested locally, with Linux compiled under WSL. Checks cover audio import, analysis, case save and reopen, replay, report export and playback through an SDL test output. Installer and portable distributions are tested in isolated profiles; Linux rendering is exercised under Xvfb.

Packaging correction (2026-11-29): the application binaries and version remain unchanged. The installers explicitly allow a custom directory and retain the normal CyAudioLab default folder and parent.

## Changes in 0.1.2

- Official CyInstaller engines verified by SHA-256; explicit GitHub mode without signing keys.
- Windows setup, Linux .run/.deb and portable editions; no publisher APT repository.
- Ed25519 installations must be reinstalled while retaining data; the release assets are now readable anonymously for online updates.

The following capabilities were prepared with 0.1.1 and are included in this release:


- Native Ubuntu 24.04 x86_64 build and Linux installer packaging.
- Fixed annotation deletion retaining a borrowed identifier after its storage was erased, which could corrupt the case history.
- Windows and Linux portable editions keep settings, local models, plugins and logs in `UserData/` beside the application. Extract the whole archive to a writable folder before launching the executable.
- Shared model access through the CyModelHub C++ client, with local import for offline work.
- CyDoc 0.2.0 bilingual manual: guided tutorials, symptom-based troubleshooting, linked investigation graph and case-file diagram.

## Current limits

- Codec support depends on the enabled FFmpeg demuxers and decoders.
- C2PA and synthetic speech detection require their respective build options. The AASIST model evaluates a speech selection and reports a score or an inconclusive result.
- The desktop loads the first 30 seconds in detail and draws a navigator for the whole track. A detailed view covers at most about 12 million frames (about 4 minutes at 48 kHz); choose another range in the navigator to examine the rest. Uncompressed PCM (WAV, W64, AIFF) is read directly at the requested position; compressed formats are decoded from their start.
- Noise reduction, normalization, gain and speed are listening aids only. The speed also changes the pitch.
- The processing chain and the spectrogram regions are listening aids. Processed excerpts saved in a case are derived files, verified by recomputation; they are not evidence.
- Plugin results replay only with the same plugin and version (and the same library file for external plugins); otherwise they are reported as unavailable. Plugin summaries, details and notes are in English.
- Compression history detects MP3 and AAC frame grids on typical bitrates; 320 kbit/s, resampling or added noise can hide them. Formants, speech activity and loudness are indicative measurements, not certified ones.
- Case manifests refer to the original audio files. Keep them at their recorded locations and carry the case assets alongside the manifest when sharing derived files.

[Issues](https://github.com/MrMybal/CyAudioLAB/issues) · [Desktop build guide](app/README.md)
