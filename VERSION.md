# CyAudioLab 0.1.0

[Français](VERSION.fr.md)

**In development.** The repository contains the C++20 engine, embeddable CyUI panels, and the standalone desktop application. Its Windows x64 build has been tested locally with audio import, analysis, case save and reopen, replay, report export and playback through an SDL test output.

## Current limits

- Codec support depends on the enabled FFmpeg demuxers and decoders.
- C2PA and synthetic speech detection require their respective build options. The AASIST model evaluates a speech selection and reports a score or an inconclusive result.
- The desktop opens with a preview of the first 30 seconds. Analysis of other sections uses their selected decoded frame range.
- Case manifests refer to the original audio files. Keep them at their recorded locations and carry the case assets alongside the manifest when sharing derived files.

[Issues](https://github.com/MrMybal/CyAudioLAB/issues) · [Desktop build guide](app/README.md)
