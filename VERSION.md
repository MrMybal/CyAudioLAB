# CyAudioLab 0.1.3

[Français](VERSION.fr.md)

**In development.** The repository contains the C++20 engine, embeddable CyUI panels, and the standalone desktop application. Windows x64 and Ubuntu 24.04 x86_64 builds have been tested locally, with Linux compiled under WSL. Checks cover audio import, analysis, case save and reopen, replay, report export and playback through an SDL test output. Installer and portable distributions are tested in isolated profiles; Linux rendering is exercised under Xvfb.

## Changes in 0.1.3

- Embedded JavaScript Code Mode enabled in the shipped MCP server, without Node.js or a shell.
- On-demand documentation index enabled; explicit readable AI/MCP guides and installation-relative CyDoc links.
- Function/category discovery, native paginated grep, host policies, schemas, cancellation and private result ownership retained.
- `CyAudioLabMCP` and `mcp-host.json` included in locally rebuilt Windows/Linux packages.
- Existing 0.1.2 desktop features, models, plugins and case workflows remain available. CyInstaller updates retain GitHub mode.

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
