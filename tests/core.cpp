#include <cy_audio_lab/cy_audio_lab.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>

using namespace cy::audio;

namespace {

void check(bool ok, const char* description) {
    if (!ok) throw std::runtime_error(description);
}

template<class Function>
void fails_with(ErrorCode code, Function&& function) {
    try {
        function();
    } catch (const Error& error) {
        if (error.code() == code) return;
        throw;
    }
    throw std::runtime_error("An expected error was not reported");
}

float sine(double hz, double sample, double rate) {
    return static_cast<float>(std::sin(2 * std::numbers::pi * hz * sample / rate));
}

void write_number(std::ostream& stream, unsigned int value, unsigned int bytes) {
    for (unsigned int i = 0; i < bytes; ++i) stream.put(static_cast<char>((value >> (8 * i)) & 255));
}

void write_wave(const std::filesystem::path& file) {
    constexpr unsigned int frames = 8192;
    std::ofstream output(file, std::ios::binary);
    output << "RIFF";
    write_number(output, 36 + frames * 4, 4);
    output << "WAVEfmt ";
    write_number(output, 16, 4);
    write_number(output, 1, 2);
    write_number(output, 2, 2);
    write_number(output, 48000, 4);
    write_number(output, 48000 * 4, 4);
    write_number(output, 4, 2);
    write_number(output, 16, 2);
    output << "data";
    write_number(output, frames * 4, 4);
    for (unsigned int i = 0; i < frames; ++i) {
        write_number(output, static_cast<unsigned int>(static_cast<int>(12000 * sine(1500, i, 48000))) & 65534U, 2);
        write_number(output, (static_cast<unsigned int>(static_cast<int>(12000 * sine(3000, i, 48000))) & 65534U) | (i & 1U), 2);
    }
    output.close();
    check(static_cast<bool>(output), "write PCM fixture");
}

double peak_hz(AudioView audio, const Selection& selection = {}) {
    const auto peaks = spectral_peaks(spectrum(audio, {}, selection), 1);
    check(peaks.size() == 1, "locate peak");
    return peaks.front().frequency_hz;
}

void check_format(const std::filesystem::path& file, std::string_view codec, int rate) {
    const auto info = probe(file);
    check(info.audio_tracks.size() == 1 && info.audio_tracks.front().codec == codec, "identify codec");
    const auto decoded = decode(file);
    check(decoded.result.end == DecodeEnd::end_of_file, "flush decoder");
    check(decoded.audio.sample_rate == rate && decoded.audio.channels == 1, "retain rate and channels");
    check(decoded.audio.view().frame_count() > static_cast<std::size_t>(rate / 3), "read enough audio frames");
    check(std::abs(peak_hz(decoded.audio.view()) - 1000) < 4, "retain encoded tone");
    std::cout << file.extension().string() << " / " << codec << '\n';
}

void check_tracks(const std::filesystem::path& path) {
    const auto info = probe(path);
    check(info.audio_tracks.size() == 2, "probe both tracks");
    for (std::size_t i = 0; i < 2; ++i) {
        const auto input = decode(path, {info.audio_tracks[i].stream_index, {}});
        check(std::abs(peak_hz(input.audio.view()) - static_cast<double>(1000 * (i + 1))) < 4, "select requested track");
    }
}

void check_dsp() {
    auto tone = AudioBuffer{std::vector<float>(16384), 8192, 1};
    for (std::size_t i = 4096; i < tone.interleaved.size(); ++i) tone.interleaved[i] = 0.4F * sine(1024, static_cast<double>(i), 8192);
    const Selection cut{{{4096, 12288}}, {}};
    const auto spec = spectrum(tone.view(), {1024, 512, Window::hann, SpectralScale::amplitude}, cut);
    check(std::abs(spec.bins[128] - 0.4) < 1e-6, "amplitude-calibrated FFT");
    const auto psd = spectrum(tone.view(), {1024, 512, Window::hann, SpectralScale::power_density}, cut);
    double integrated = 0;
    for (const auto value : psd.bins) integrated += value * psd.bin_width_hz;
    check(std::abs(integrated - 0.08) < 1e-6, "Welch PSD integrates to mean-square");
    const auto stft = spectrogram(tone.view(), {1024, 512}, cut);
    check(stft.window_start_frames.front() == 4096 && stft.window_start_frames.size() == 15
        && stft.bins.size() == 15 * 513, "spectrogram coordinates");
    const auto overview = waveform(tone.view(), 100, cut);
    check(overview.size() <= 100 && overview.front().frames.begin == 4096 && overview.back().frames.end == 12288,
        "waveform overview covers selection");
    const auto findings = scan(tone.view());
    const auto silence = std::ranges::find(findings, FindingKind::silence, &Finding::kind);
    check(silence != findings.end() && silence->frames.begin == 0 && silence->frames.end > 3400, "find initial silence");
    const auto persistent = std::ranges::find(findings, FindingKind::persistent_tone, &Finding::kind);
    check(persistent != findings.end() && persistent->band && persistent->band->low_hz <= 1024
        && persistent->band->high_hz >= 1024, "find persistent tone");
    const auto band = listen_band(tone.view(), {500, 1600}, cut);
    check(measure(band.view()).rms > 0.15, "audition selected tone");
    const auto rejected = listen_band(tone.view(), {20, 100}, cut);
    check(measure(rejected.view()).rms < 0.015, "attenuate out-of-band tone");
    const auto resampled = resample(tone.view(), 16000);
    check(resampled.sample_rate == 16000, "resampling output rate");
    check(std::abs(peak_hz(resampled.view()) - 1024) < 3, "resampling retains tone frequency");

    auto dual = AudioBuffer{std::vector<float>(4800), 8000, 1};
    for (std::size_t i = 800; i < 3200; ++i) {
        dual.interleaved[i] = 0.2F * (sine(770, static_cast<double>(i), 8000) + sine(1336, static_cast<double>(i), 8000));
    }
    const auto events = detect_dtmf(dual.view());
    check(events.size() == 1 && events.front().symbol == '5' && events.front().frames.begin == 800
        && events.front().frames.end == 3200, "decode DTMF with source frame coordinates");

    auto enf = AudioBuffer{std::vector<float>(24000), 4000, 1};
    for (std::size_t i = 0; i < enf.interleaved.size(); ++i) enf.interleaved[i] = 0.01F * sine(50.13, static_cast<double>(i), 4000);
    const auto trace = trace_enf(enf.view());
    check(trace.size() == 2 && trace.front().frequency_hz && std::abs(*trace.front().frequency_hz - 50.13) < 0.025,
        "trace weak mains-band tone");
    const std::array<EnfPoint, 5> observed{{{0, 50.01, 10}, {1, 50.21, 10}, {2, 49.91, 10}, {3, {}, 0}, {4, 50.11, 10}}};
    const std::array<std::optional<double>, 8> reference{50.5, 49.5, 50.0, 50.2, 49.9, 50.0, 50.1, 49.8};
    const auto match = match_enf(observed, reference, 4);
    check(match && match->reference_offset == 2 && match->matched_points == 4 && match->correlation > 0.999,
        "find known ENF reference offset with one unavailable measurement");
}

void check_evidence(const std::filesystem::path& dir) {
    const auto path = dir / u8"stéréo.wav";
    write_wave(path);
    const auto source = register_source(path);
    check(verify_source(source), "verify registered source");
    check(source.media.audio_tracks.size() == 1 && source.media.audio_tracks.front().bits_per_sample == 16,
        "probe PCM bit depth");
    const auto decoded = decode(path);
    check(decoded.audio.channels == 2 && decoded.result.frames_decoded == 8192, "decode all PCM frames");
    check(std::abs(peak_hz(decoded.audio.view()) - 1500) < 2, "inspect left channel");
    check(std::abs(peak_hz(decoded.audio.view(), {{}, {ChannelMode::single, 1, 0}}) - 3000) < 2, "inspect right channel");
    const auto limited = decode(path, {0, 123});
    check(limited.result.end == DecodeEnd::frame_limit && limited.audio.interleaved.size() == 246, "frame limit cuts decode block");
    auto callbacks = 0;
    const auto stopped = decode_blocks(path, [&](const auto& block) {
        ++callbacks;
        check(block.first_frame == 0 && block.source_timestamp_seconds == 0, "decoded block coordinates");
        return false;
    });
    check(callbacks == 1 && stopped.end == DecodeEnd::stopped, "streaming decode honours stop");
    const auto lsb = inspect_wave_lsb(path, FrameRange{5, 105});
    check(lsb.bits_per_sample == 16 && lsb.channels[0].zero_bits == 100 && lsb.channels[1].one_bits == 50
        && lsb.channels[1].transitions == 99, "LSB inspection preserves original sample bits");

    const Annotation annotation{"a-1", source.sha256, 0, {4, 100}, FrequencyBand{1000, 2000}, {}, "<Signal>", "& Evidence", FourierOptions{}};
    const CaseDocument document{"Case", {source}, {annotation}, {{"2026-11-22T12:00:00Z", source.sha256, "FFT", {{"channel", "left"}}}}};
    const auto json = serialize_case(document);
    check(serialize_case(parse_case(json)) == json, "preserve UTF-8 annotation and source path in case round-trip");
    check(render_html_report(document).find("&lt;Signal&gt;") != std::string::npos, "escape HTML report annotations");
    fails_with(ErrorCode::unsupported, [] { static_cast<void>(parse_case(R"({"schema_version":18})")); });
    check(inspect_provenance(path).status == (c2pa_available() ? ProvenanceStatus::missing : ProvenanceStatus::unavailable),
        "distinguish an unsigned WAV from a disabled C2PA backend");
    std::ofstream(path, std::ios::binary | std::ios::app) << "Tail";
    check(inspect_wave(path).trailing_bytes == 4 && !verify_source(source), "report extra data and source alteration");
    check(import_c2pa_validation_report(R"({"validation_state":"Valid","active_manifest":"urn:test","manifests":{"urn:test":{}}})").status
        == ProvenanceStatus::valid_untrusted, "preserve the verifier's C2PA trust result");
}

void check_models(const std::filesystem::path& dir) {
    const auto path = dir / "downloaded.bin";
    std::ofstream(path, std::ios::binary) << "abc";
    const auto digest = sha256(path);
    check(digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 known test vector");
    const ModelStore store(dir / "models");
    const auto& speech = speech_detector_model();
    check(speech.url.find(speech.version) != std::string::npos && speech.license == "MIT", "pin the default speech model artifact");
    const AudioBuffer silent{std::vector<float>(16000, 0.0F), 16000, 1};
    const auto silence = detect_synthetic_speech(store, silent.view());
    check(!silence.result.score && silence.result.assessment == ModelAssessment::inconclusive
        && !store.installed(speech), "skip model download for silence");
    ModelDescriptor model{"test", "1.0", ModelTask::synthetic_speech, {}, digest, "MIT", 3};
    check(!store.installed(model), "initially missing model");
    auto corrupt = model;
    corrupt.sha256[0] = 'f';
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(store.install(corrupt, path)); });
    check(!store.installed(corrupt), "failed verification must not publish weights");
    const auto installed = store.install(model, path);
    check(store.installed(model) == installed && sha256(installed) == digest, "verified external model installation");
    const std::stop_source stop;
    fails_with(ErrorCode::invalid_argument, [&] { static_cast<void>(store.download(corrupt, {}, stop.get_token())); });
    const ModelStore download_store(dir / "downloads");
    model.url = "https://example.test/model.onnx";
    std::uint64_t reported = 0;
    const auto remote = download_store.download(model, [&](auto received, auto total) {
        check(received > reported && total == 3, "transfer progress advances");
        reported = received;
    }, {}, [](auto, const auto& sink, auto) {
        sink(std::as_bytes(std::span("a", 1)));
        sink(std::as_bytes(std::span("bc", 2)));
    });
    check(reported == 3 && download_store.installed(model) == remote, "verify model downloaded by application transporter");

    AudioBuffer audio{std::vector<float>(64, 0.75F), 16000, 1};
    const Selection region{{{5, 45}}, {}};
    const auto output = analyze_with_model(store, model, audio.view(), [](const auto&, const auto&, AudioView view, auto) {
        check(view.frame_count() == 40, "runner receives selected PCM");
        return ModelResult{ModelAssessment::higher_score, 0.8, {{{2, 12}, 0.8}}, {}};
    }, region);
    check(output.result.segments.front().frames.begin == 7 && output.result.segments.front().frames.end == 17, "anchor scores to source selection");

    if (!onnx_available()) return;
    // ONNX opset 13 ReduceMean on one [1,16] float tensor, with no model weights.
    constexpr std::string_view graph = "08083a4c0a160a0178120573636f7265220a5265647563654d65616e12046d65616e5a130a0178120e0a0c080112080a0208010a02081062170a0573636f7265120e0a0c080112080a0208010a0208014202100d";
    std::ofstream onnx(path, std::ios::binary);
    for (std::size_t i = 0; i < graph.size(); i += 2) {
        onnx.put(static_cast<char>(std::stoi(std::string(graph.substr(i, 2)), nullptr, 16)));
    }
    onnx.close();
    model.sha256 = sha256(path);
    model.byte_size = graph.size() / 2;
    static_cast<void>(store.install(model, path));
    const auto runner = make_onnx_waveform_runner();
    const auto result = analyze_with_model(store, model, audio.view(), runner, region).result;
    check(result.score && std::abs(*result.score - 0.75) < 1e-6 && result.segments.size() == 3
        && result.segments.back().frames.end == 45 && result.assessment == ModelAssessment::higher_score,
        "run real ONNX inference against locally installed standalone graph");
    OnnxWaveformOptions repeat;
    repeat.repeat_short_input = true;
    const auto short_result = analyze_with_model(store, model, audio.view(), make_onnx_waveform_runner(repeat), {{{9, 16}}, {}}).result;
    check(short_result.score && std::abs(*short_result.score - 0.75) < 1e-6 && short_result.segments.size() == 1
        && short_result.segments.front().frames.begin == 9 && short_result.segments.front().frames.end == 16,
        "repeated padding must not add samples to reported coordinates");
}

} // namespace

// FFmpeg passes WAV INFO and Vorbis comment bytes through unchanged: a Latin-1 tag must not prevent saving a case.
void check_raw_tags() {
    CaseDocument document;
    SourceFile source;
    source.path = "interview.wav";
    source.sha256 = std::string(64, 'a');
    source.byte_size = 44;
    source.media.container = "wav";
    source.media.tags = {{"artist", "Caf\xE9"}};
    source.media.audio_tracks.push_back({.stream_index = 0, .codec = "pcm_s16le", .sample_rate = 8000, .channels = 1,
        .tags = {{"comment", "\xFFprise"}}});
    document.sources.push_back(source);
    document.annotations.push_back({.id = "mark", .source_sha256 = source.sha256, .frames = {0, 1}, .label = "Mark"});
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 7") != std::string::npos && json.find("bytes_hex") != std::string::npos,
        "Serialize non-UTF-8 media tags with the byte-preserving schema");
    const auto restored = parse_case(json);
    check(restored.sources.size() == 1 && restored.sources.front().media.tags.at("artist") == "Caf\xE9"
        && restored.sources.front().media.audio_tracks.front().tags.at("comment") == "\xFFprise",
        "Restore non-UTF-8 media tag bytes exactly");
    check(serialize_case(restored) == json, "Round-trip non-UTF-8 media tags");
}

// Positioned PCM decoding must return exactly the samples of a decode from the start.
void check_positioned_decode(const std::filesystem::path& dir) {
    const auto file = dir / "positioned.wav";
    write_wave(file);
    const auto whole = decode(file);
    for (const std::uint64_t first : {1ULL, 4095ULL, 5000ULL, 8191ULL}) {
        std::vector<float> samples;
        std::uint64_t next = first;
        const auto result = decode_blocks_at(file, first, [&](const AudioBlock& block) {
            check(block.first_frame == next, "Positioned blocks follow each other");
            next += block.audio.frame_count();
            samples.insert(samples.end(), block.audio.interleaved.begin(), block.audio.interleaved.end());
            return true;
        }, {std::nullopt, 7000});
        check(result.has_value(), "Position a PCM WAV exactly");
        constexpr std::uint64_t end = 7000;
        const auto expected_frames = first < end ? end - first : 0;
        check(samples.size() == expected_frames * 2 && result->frames_decoded == std::max(end, first),
            "Positioned decode stops at the absolute frame limit");
        check(std::equal(samples.begin(), samples.end(), whole.audio.interleaved.begin() + static_cast<std::ptrdiff_t>(first * 2)),
            "Positioned samples equal a decode from the start");
    }
}

void check_case_information() {
    CaseDocument document;
    document.title = "Case 42";
    SourceFile source;
    source.path = "call.wav";
    source.sha256 = std::string(64, 'b');
    source.byte_size = 44;
    source.media.container = "wav";
    source.media.audio_tracks.push_back({.stream_index = 0, .codec = "pcm_s16le", .sample_rate = 8000, .channels = 1});
    document.sources.push_back(source);
    document.history.push_back({"2026-11-23T10:00:00Z", source.sha256, "analysis", {}});
    document.information = {"PV-2026/118", "A. Examiner", "Lab <North>", "Court", "2026-11-20", "USB key, sealed bag 7",
        "No sign of editing was found."};
    document.report.include_history = false;
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 16") != std::string::npos, "Case information selects schema 16");
    const auto restored = parse_case(json);
    check(restored.information == document.information && restored.report == document.report,
        "Round-trip case information and report settings");
    const auto html = render_html_report(restored);
    check(html.find("<h2>Case information</h2>") != std::string::npos && html.find("Lab &lt;North&gt;") != std::string::npos
        && html.find("<h2>Conclusions</h2>") != std::string::npos && html.find("omits the analysis history") != std::string::npos
        && html.find("Analysis history") == std::string::npos, "Report shows the case information and honours its settings");
    auto unknown = document;
    unknown.report.excluded_results.push_back("missing");
    fails_with(ErrorCode::format, [&] { static_cast<void>(serialize_case(unknown)); });
}

int main(int argc, char** argv) {
    try {
        if (argc == 5 && std::string_view(argv[1]) == "--decode") {
            check_format(argv[2], argv[3], std::stoi(argv[4]));
        } else if (argc == 3 && std::string_view(argv[1]) == "--multi") {
            check_tracks(argv[2]);
        } else if (argc == 2) {
            const auto dir = std::filesystem::path(argv[1])
                / ("core-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::filesystem::create_directories(dir);
            check(!input_formats().empty() && !ffmpeg_version().empty(), "report linked FFmpeg capabilities");
            check_dsp();
            check_raw_tags();
            check_case_information();
            check_positioned_decode(dir);
            check_evidence(dir);
            check_models(dir);
        } else {
            throw std::runtime_error("Missing test directory or fixture arguments");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
