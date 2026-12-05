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
      <sub>Version</sub><br><a href="VERSION.md"><strong>0.1.3</strong></a><br>
      <strong>IN DEVELOPMENT</strong>
    </td>
  </tr>
</table>

<h1 align="center">CyAudioLab</h1>

CyAudioLab is a C++20 toolkit for local audio investigation. Inspect a recording in the standalone application, embed its CyUI panels in a desktop tool, or link the audio engine directly from your own code.

The desktop application targets Windows x64 and Ubuntu 24.04 x86_64. See the [version notes](VERSION.md) for the validated workflows and current limits. The optional [CyMCPSDK 0.8.0 integration](docs/mcp.md) adds on-demand discovery, categories, native paginated grep, documentation links and embedded Code Mode.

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

[Downloads 0.1.3](https://github.com/MrMybal/CyAudioLAB/releases/tag/v0.1.3): [Windows setup](https://github.com/MrMybal/CyAudioLAB/releases/download/v0.1.3/CyAudioLab-0.1.3-win-x64-setup.exe) · [Windows portable](https://github.com/MrMybal/CyAudioLAB/releases/download/v0.1.3/CyAudioLab-0.1.3-win-x64-portable.zip) · [Linux .run](https://github.com/MrMybal/CyAudioLAB/releases/download/v0.1.3/CyAudioLab-0.1.3-linux-x64-setup.run) · [Linux .deb](https://github.com/MrMybal/CyAudioLAB/releases/download/v0.1.3/CyAudioLab-0.1.3-linux-x64.deb) · [Linux portable](https://github.com/MrMybal/CyAudioLAB/releases/download/v0.1.3/CyAudioLab-0.1.3-linux-x64-portable.zip)

Distribution uses explicit CyInstaller **GitHub mode**: HTTPS and SHA-256, with no cryptographic release signature. The release files are public and readable without signing in. Online update checks/downloads need assets readable without authentication; no token is embedded. Existing Ed25519 installations require the [manual migration](Documentation/Documentation.html#/en/updates/migration).

Windows setup and Linux `.run` propose a folder named **CyAudioLab**, under the existing per-user program directory. You can choose another writable destination in the installer; Program Files is not required. Existing installations keep their location. The `.deb` retains its native APT-managed location. See [installation locations and relocation](Documentation/Documentation.html#/en/updates/location).

The desktop distributions include an offline installer and a portable ZIP for each platform. Extract the entire portable ZIP to a writable folder, then launch `CyAudioLab.exe` on Windows or `./CyAudioLab` on Linux. The portable edition keeps its settings, local models, plugins and logs under `UserData/` beside the executable. Cases and original recordings stay at the locations you choose. On Ubuntu 24.04, install `libavformat60` if the FFmpeg 6 runtime is missing; the portable edition still uses the system's runtime libraries.

| Target | Use |
| --- | --- |
| `CyAudioLab::Core` | The C++20 engine and installed CMake package |
| `CyAudioLab::UI` | Embeddable CyUI panels with Core |
| `CyAudioLab::Tools` | Built-in analysis and processing plugins, built with CyDSP |
| `CyAudioLab::MCP` | Optional discovery gateway with native grep and embedded Code Mode |
| `CyAudioLabMCP` | Optional native MCP stdio server for host-selected audio sources |
| `CyAudioLab` | Standalone SDL3 application with the CyModelHub client for shared models |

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
| [SDL3](https://github.com/libsdl-org/SDL) and [CyModelHub Client](https://github.com/MrMybal/CyModelHub) | [zlib](https://github.com/libsdl-org/SDL/blob/main/LICENSE.txt), [MIT](https://github.com/MrMybal/CyModelHub/blob/main/LICENSE-MIT) | Desktop platform and shared model client |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) and [c2pa-rs](https://github.com/contentauth/c2pa-rs) | [ONNX Runtime MIT](https://github.com/microsoft/onnxruntime/blob/main/LICENSE), [c2pa-rs notices](https://github.com/contentauth/c2pa-rs#license) | Optional model inference and provenance verification |
| [CyDSP](https://github.com/MrMybal/CyDSP) | [MIT](https://github.com/MrMybal/CyDSP/blob/main/LICENSE) | Built-in analysis and processing plugins |
| [CyDoc](https://github.com/MrMybal/CyDoc) | [MIT](.CyDocBuild/vendor/CyDoc-LICENSE.txt) | Offline manual generator and reader |

Open [Documentation.html](Documentation/Documentation.html) from a local checkout to read the complete English and French manual with the **CyDoc 0.2.0** reader. Start with [your first investigation](Documentation/Documentation.html#/en/quickstart), follow [signal analysis](Documentation/Documentation.html#/en/analysis) or use [troubleshooting](Documentation/Documentation.html#/en/troubleshooting). The manual includes a linked investigation graph, a case-file diagram and a noise reduction tutorial. Keep the entire `Documentation/` folder together for offline reading. [Regenerate the manual](.CyDocBuild/README.md)
