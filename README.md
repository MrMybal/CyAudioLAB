<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html">Offline manual</a><br>
      <a href="#installation">Installation</a><br>
      <a href="https://github.com/MrMybal/CyAudioLAB/issues">Issues</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center"></td>
    <td width="300" align="right" valign="top">
      <sub>Project license</sub><br><a href="LICENSE"><strong>MIT</strong></a><br>
      <sub>Version</sub><br><a href="VERSION.md"><strong>0.1.0</strong></a><br>
      <strong>IN DEVELOPMENT</strong>
    </td>
  </tr>
</table>

<h1 align="center">CyAudioLab</h1>

CyAudioLab is a C++20 toolkit for local audio investigation. Inspect a recording in the standalone application, embed its CyUI panels in a desktop tool, or link the audio engine directly from your own code.

The standalone Windows x64 build has been tested locally. See the [version notes](VERSION.md) for the validated workflows and current limits.

[![CyAudioLab showing a waveform, spectrogram, spectrum and analysis controls](.CyDocBuild/assets/workbench.png)](.CyDocBuild/assets/workbench.png)

## What you can do

- Inspect waveforms, spectral peaks, spectrograms and Welch power spectral density. Select frames and audition a frequency band or channel mix.
- Examine discontinuities, align recordings, inspect BWF metadata and MP3 encoding traces, and extract LSB statistics, DTMF events or an ENF trace.
- Verify C2PA provenance and run the optional AASIST synthetic speech model. The pinned model weights are downloaded or imported separately.
- Outline a sound on the spectrogram to hear it alone, remove it, measure it or save it isolated. Build a listening chain of restoration and isolation filters: mains hum removal, noise reduction with a noise sample, equalizer, level control, click and clipping repair, channel tools, reference cancellation and harmonic/percussive separation.
- Look for traces of a previous MP3 or AAC encoding, background noise changes, copied passages, echoes and long-term spectrum differences. Measure speech activity, pitch and formants, impulsive events, loudness and true peak, tones and distortion, the stereo field and the file structure.
- Extend the application with plugins: built-in tools written with [CyDSP](https://github.com/MrMybal/CyDSP), and external libraries through a C interface. Plugin results are recorded and replayed like the other analyses.
- Save annotations and measurements in a case. Replay the case and export the expected and observed hashes, measured differences and tolerances in HTML or JSON.

---

## Installation

| Target | Use |
| --- | --- |
| `CyAudioLab::Core` | The C++20 engine and installed CMake package |
| `CyAudioLab::UI` | Embeddable CyUI panels with Core |
| `CyAudioLab::Tools` | Built-in analysis and processing plugins, built with CyDSP |
| `CyAudioLab` | Standalone SDL3 application using the native CyToolsCore SDK for model discovery |

```sh
git clone https://github.com/MrMybal/CyAudioLAB.git
cd CyAudioLAB
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Core requires CMake 3.23+, a C++20 compiler, FFmpeg development libraries and the nlohmann/json header. Enable `CYAUDIOLAB_BUILD_UI` for the panels, `CYAUDIOLAB_BUILD_TOOLS` for the built-in plugins or `CYAUDIOLAB_BUILD_APP` for the standalone target. The plugins need CyDSP: set `CYAUDIOLAB_CYDSP_SOURCE_DIR` to its checkout or make its installed package findable. The desktop installation includes the offline manual. [Desktop build and usage](app/README.md) · [CyUI integration](ui/README.md) · [Detailed API reference in French](docs/reference.fr.md) · [Plugin guide in French](docs/plugins.fr.md)

---

## License

The project's source is licensed under [MIT](LICENSE). Dependencies and model weights retain their own terms.

| Library and source | Terms | Use |
| --- | --- | --- |
| [FFmpeg](https://ffmpeg.org/) | [SDK build terms](https://ffmpeg.org/legal.html) | Core decoding and encoding inspection |
| [nlohmann/json](https://github.com/nlohmann/json) | [MIT](https://github.com/nlohmann/json/blob/develop/LICENSE.MIT) | JSON persistence |
| [CyUI and Dear ImGui](https://github.com/MrMybal/CyUI) | [CyUI MIT](https://github.com/MrMybal/CyUI/blob/main/LICENSE), [Dear ImGui MIT](https://github.com/ocornut/imgui/blob/master/LICENSE.txt) | Optional embeddable panels and desktop interface |
| [SDL3](https://github.com/libsdl-org/SDL) and [CyToolsCore](https://github.com/MrMybal/CyToolsCore) | [zlib](https://github.com/libsdl-org/SDL/blob/main/LICENSE.txt), [MIT](https://github.com/MrMybal/CyToolsCore/blob/main/LICENSE) | Desktop platform and native model discovery client |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) and [c2pa-rs](https://github.com/contentauth/c2pa-rs) | [ONNX Runtime MIT](https://github.com/microsoft/onnxruntime/blob/main/LICENSE), [c2pa-rs notices](https://github.com/contentauth/c2pa-rs#license) | Optional model inference and provenance verification |
| [CyDSP](https://github.com/MrMybal/CyDSP) | [MIT](https://github.com/MrMybal/CyDSP/blob/main/LICENSE) | Built-in analysis and processing plugins |
| [CyDoc](https://github.com/MrMybal/CyDoc) | [MIT](.CyDocBuild/vendor/CyDoc-LICENSE.txt) | Offline manual generator and reader |

Open [Documentation.html](Documentation/Documentation.html) from a local checkout to read the bilingual manual. [Regenerate the manual](.CyDocBuild/README.md)
