#include "session.hpp"
#include "listening.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>

namespace cy::audio::desktop {
namespace {

namespace fs = std::filesystem;
using ui::Tool;

std::string path_text(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

bool same_file(const fs::path& a, const fs::path& b) {
    std::error_code error;
    return a.lexically_normal() == b.lexically_normal() || fs::equivalent(a, b, error);
}

void protect_output(const Session& session, const fs::path& file, bool manifest = false) {
    const auto check = [&](const fs::path& input) {
        if (same_file(file, session.directory / input)) throw Error(ErrorCode::integrity, "Output would overwrite evidence");
    };
    for (const auto& source : session.document.sources) check(source.path);
    for (const auto& excerpt : session.document.excerpts) check(excerpt.relative_path);
    for (const auto& excerpt : session.document.filtered_excerpts) check(excerpt.relative_path);
    for (const auto& excerpt : session.document.processed_excerpts) check(excerpt.relative_path);
    for (const auto& verification : session.document.c2pa_verifications) {
        if (verification.sidecar) check(verification.sidecar->relative_path);
    }
    if (!manifest && !session.manifest.empty()) check(session.manifest);
}

std::size_t add_source(Session& session, const fs::path& path) {
    auto source = register_source(fs::absolute(path));
    if (source.media.audio_tracks.empty()) throw Error(ErrorCode::unsupported, "The input has no audio stream");
    const auto existing = std::ranges::find(session.document.sources, source.sha256, &SourceFile::sha256);
    if (existing != session.document.sources.end()) return static_cast<std::size_t>(existing - session.document.sources.begin());
    if (session.document.title.empty()) session.document.title = path_text(source.path.stem());
    session.document.sources.push_back(std::move(source));
    session.replay.reset();
    session.dirty = true;
    return session.document.sources.size() - 1;
}

const AudioTrack* detail_track(const SourceFile& source, int stream) {
    const auto& tracks = source.media.audio_tracks;
    const auto found = std::ranges::find(tracks, stream, &AudioTrack::stream_index);
    return found == tracks.end() ? nullptr : &*found;
}

const SourceFile& current_source(const Session& session) {
    if (const auto* source = session.source()) return *source;
    throw Error(ErrorCode::invalid_argument, "Open an audio source first");
}

struct MonoAudio {
    AudioBuffer buffer;
    DecodeResult decode;
};

// Reads frames [first, limit) of a track: the selected channel or mix, or every channel when all_channels is set.
MonoAudio read_mono(const fs::path& path, int stream, ChannelSelection channel,
    std::uint64_t first, std::optional<std::uint64_t> limit, bool all_channels = false) {
    AudioBuffer audio{{}, 0, 1};
    const auto collect = [&](const AudioBlock& block) {
        const auto end = block.first_frame + block.audio.frame_count();
        if (end <= first) return true;
        const auto offset = static_cast<std::size_t>(std::max(first, block.first_frame) - block.first_frame);
        const auto samples = block.audio.interleaved.subspan(offset * static_cast<std::size_t>(block.audio.channels));
        if (all_channels) {
            audio.channels = block.audio.channels;
            audio.interleaved.insert(audio.interleaved.end(), samples.begin(), samples.end());
            return true;
        }
        const auto mono = select_audio({samples, block.audio.sample_rate, block.audio.channels}, {{}, channel});
        audio.interleaved.insert(audio.interleaved.end(), mono.interleaved.begin(), mono.interleaved.end());
        return true;
    };
    // Uncompressed PCM is positioned directly; other formats are decoded from their start to keep exact frame numbers.
    auto result = first ? decode_blocks_at(path, first, collect, {stream, limit}) : std::nullopt;
    if (!result) result = decode_blocks(path, collect, {stream, limit});
    audio.sample_rate = result->track.sample_rate;
    return {std::move(audio), *result};
}

std::shared_ptr<const ui::SignalDisplay> make_preview(AudioBuffer audio, std::uint64_t begin,
    const FourierOptions& fft) {
    const auto samples = audio.view().frame_count();
    if (samples == 0) return {};
    const auto windows = samples < fft.window_size ? 1 : 1 + (samples - fft.window_size) / fft.hop_size;
    if (windows > 8'000'000 / (fft.window_size / 2 + 1)) {
        throw Error(ErrorCode::invalid_argument, "Spectrogram is too large. Select a shorter range or increase the FFT hop.");
    }
    constexpr auto width = 4000;
    auto points = waveform(audio.view(), width);
    auto matrix = spectrogram(audio.view(), fft);
    auto bins = spectrum(audio.view(), fft);
    for (auto& point : points) {
        point.frames.begin += begin;
        point.frames.end += begin;
    }
    for (auto& frame : matrix.window_start_frames) frame += begin;
    auto display = ui::prepare_signal_display(audio.sample_rate, {begin, begin + samples}, points, &bins, &matrix);
    ui::set_waveform_samples(display, std::move(audio.interleaved));
    return std::make_shared<ui::SignalDisplay>(std::move(display));
}

std::optional<std::uint64_t> count_frames(Session& session) {
    if (session.frames) return session.frames;
    const auto& source = current_source(session);
    const auto result = decode_blocks(session.directory / source.path, [](const AudioBlock&) { return true; }, {session.stream, {}});
    session.frames = result.frames_decoded;
    return session.frames;
}

std::string timestamp() {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm date{};
#ifdef _WIN32
    gmtime_s(&date, &now);
#else
    gmtime_r(&now, &date);
#endif
    std::ostringstream output;
    output << std::put_time(&date, "%Y-%m-%dT%H:%M:%SZ");
    return output.str();
}

void record(Session& session, std::string hash, std::string operation, Tags parameters = {}) {
    session.document.history.push_back({timestamp(), std::move(hash), std::move(operation), std::move(parameters)});
    session.dirty = true;
    session.replay.reset();
}

fs::path asset_path(const fs::path& directory, const fs::path& relative) {
    const auto root = fs::weakly_canonical(directory);
    const auto target = fs::weakly_canonical(root / relative);
    const auto location = target.lexically_relative(root);
    if (location.empty() || *location.begin() == "..") throw Error(ErrorCode::integrity, "Case asset path leaves the workspace");
    return target;
}

std::filesystem::path new_asset(const Session& session, const char* kind, const char* extension) {
    const auto relative = fs::path("cyaudiolab-assets") / kind / (unique_id() + extension);
    fs::create_directories(asset_path(session.directory, relative).parent_path());
    return relative;
}

void copy_asset(const fs::path& from, const fs::path& to, std::string_view digest = {}) {
    if (fs::exists(to)) throw Error(ErrorCode::integrity, "Case asset already exists");
    try {
        fs::copy_file(from, to, fs::copy_options::none);
        if (!digest.empty() && sha256(to) != digest) throw Error(ErrorCode::integrity, "Copied evidence failed SHA-256 verification");
    } catch (...) {
        std::error_code error;
        fs::remove(to, error);
        throw;
    }
}

EnfReference read_reference(const fs::path& filename) {
    if (filename.empty()) throw Error(ErrorCode::invalid_argument, "Choose an ENF reference JSON file");
    std::ifstream input(filename, std::ios::binary);
    if (!input) throw Error(ErrorCode::io, "Cannot open the ENF reference");
    try {
        const auto json = nlohmann::json::parse(input);
        EnfReference result;
        result.cadence_seconds = json.at("cadence_seconds").get<double>();
        const auto& points = json.at("frequencies_hz").get_ref<const nlohmann::json::array_t&>();
        for (const auto& point : points) {
            result.frequencies_hz.push_back(point.is_null() ? std::nullopt : std::optional{point.get<double>()});
        }
        return result;
    } catch (const nlohmann::json::exception& error) {
        throw Error(ErrorCode::format, std::string("Invalid ENF reference: ") + error.what());
    }
}

} // namespace

const SourceFile* Session::source() const noexcept {
    return active && *active < document.sources.size() ? &document.sources[*active] : nullptr;
}

std::string unique_id() {
    std::random_device random;
    std::ostringstream output;
    output << std::hex << std::setfill('0') << std::setw(8) << random() << std::setw(8) << random();
    return output.str();
}

Session empty_session(const fs::path& data) {
    Session session;
    session.directory = fs::absolute(data / "jobs" / unique_id());
    return session;
}

void open_audio(Session& session, const fs::path& path) {
    const auto index = add_source(session, path);
    select_source(session, index);
}

void open_case(Session& session, const fs::path& manifest) {
    auto document = load_case(manifest);
    session.document = std::move(document);
    session.manifest = fs::absolute(manifest);
    session.directory = session.manifest.parent_path();
    session.signal.reset();
    session.overview.reset();
    session.replay.reset();
    session.frames.reset();
    session.active.reset();
    session.dirty = false;
    ++session.revision;
    if (session.document.sources.empty() || session.document.sources.front().media.audio_tracks.empty()) return;
    // A missing or altered source must not prevent reopening the case and running an integrity replay.
    const auto& first = session.document.sources.front();
    session.active = 0;
    session.stream = first.media.audio_tracks.front().stream_index;
    try {
        select_source(session, 0);
    } catch (const Error& error) {
        if (error.code() == ErrorCode::cancelled) throw;
    }
}

void select_source(Session& session, std::size_t index, std::optional<int> stream) {
    const auto& source = session.document.sources.at(index);
    const auto& tracks = source.media.audio_tracks;
    if (tracks.empty()) throw Error(ErrorCode::unsupported, "The source has no audio stream");
    const auto wanted = stream.value_or(tracks.front().stream_index);
    const auto track = std::ranges::find(tracks, wanted, &AudioTrack::stream_index);
    if (track == tracks.end()) throw Error(ErrorCode::invalid_argument, "Unknown audio stream");
    const auto rate = std::clamp(track->sample_rate, 8000, 192000);
    const auto max_frames = static_cast<std::uint64_t>(rate) * 30;
    auto registered = source;
    registered.path = session.directory / source.path;
    if (!verify_source(registered)) throw Error(ErrorCode::integrity, "Audio source failed SHA-256 verification");
    // One pass over the whole track: the navigator envelope of the mono mix, and the first 30 s of channel 1 in detail.
    ui::OverviewBuilder overview(track->sample_rate);
    AudioBuffer preview{{}, 0, 1};
    const auto decoded = decode_blocks(registered.path, [&](const AudioBlock& block) {
        const auto mix = select_audio(block.audio, {{}, {ChannelMode::average}});
        overview.add(mix.interleaved);
        const auto stored = preview.interleaved.size();
        if (stored < max_frames) {
            const auto take = std::min<std::uint64_t>(block.audio.frame_count(), max_frames - stored);
            const auto first = select_audio(block.audio, {FrameRange{0, take}, {}});
            preview.interleaved.insert(preview.interleaved.end(), first.interleaved.begin(), first.interleaved.end());
        }
        return true;
    }, {wanted, {}});
    preview.sample_rate = decoded.track.sample_rate;
    session.signal = make_preview(std::move(preview), 0, {1024, 512});
    session.overview = std::make_shared<ui::SignalOverview>(overview.finish());
    session.active = index;
    session.stream = wanted;
    session.frames = decoded.end == DecodeEnd::end_of_file ? std::optional{decoded.frames_decoded} : std::nullopt;
    ++session.revision;
}

void save_project(Session& session, const fs::path& manifest) {
    const auto path = fs::absolute(manifest);
    protect_output(session, path, true);
    const auto destination = path.parent_path();
    if (destination == session.directory) {
        save_case(path, session.document);
    } else {
        auto document = session.document;
        for (auto& source : document.sources) source.path = fs::absolute(session.directory / source.path).lexically_normal();
        const auto asset_name = fs::path("cyaudiolab-assets") / unique_id();
        std::vector<fs::path> copied;
        const auto move_asset = [&](fs::path& relative, std::string_view digest) {
            const auto target = asset_name / (unique_id() + path_text(relative.extension()));
            const auto output = asset_path(destination, target);
            fs::create_directories(output.parent_path());
            copy_asset(asset_path(session.directory, relative), output, digest);
            relative = target;
            copied.push_back(output);
        };
        try {
            for (auto& excerpt : document.excerpts) move_asset(excerpt.relative_path, excerpt.sha256);
            for (auto& excerpt : document.filtered_excerpts) move_asset(excerpt.relative_path, excerpt.sha256);
            for (auto& excerpt : document.processed_excerpts) move_asset(excerpt.relative_path, excerpt.sha256);
            for (auto& verification : document.c2pa_verifications) {
                if (verification.sidecar) move_asset(verification.sidecar->relative_path, verification.sidecar->sha256);
            }
            save_case(path, document);
        } catch (...) {
            std::error_code error;
            for (const auto& file : copied) fs::remove(file, error);
            fs::remove(destination / asset_name, error);
            throw;
        }
        session.document = std::move(document);
        session.directory = destination;
        session.replay.reset();
    }
    session.manifest = path;
    session.dirty = false;
}

void export_html(const Session& session, const fs::path& path) {
    protect_output(session, path);
    const auto report = session.replay ? render_html_report(session.document, *session.replay) : render_html_report(session.document);
    const auto temporary = path.parent_path() / ("." + unique_id() + ".tmp");
    try {
        std::ofstream output(temporary, std::ios::binary);
        output << report;
        output.close();
        if (!output) throw Error(ErrorCode::io, "Cannot write HTML report");
        fs::rename(temporary, path);
    } catch (...) {
        std::error_code error;
        fs::remove(temporary, error);
        throw;
    }
}

void export_json(const Session& session, const fs::path& path) {
    protect_output(session, path);
    if (!session.replay) throw Error(ErrorCode::invalid_argument, "Replay the case before exporting the JSON report");
    save_case_replay(path, *session.replay);
}

void save_annotation(Session& session, Annotation annotation) {
    if (annotation.id.empty()) annotation.id = "annotation-" + unique_id();
    auto& annotations = session.document.annotations;
    const auto existing = std::ranges::find(annotations, annotation.id, &Annotation::id);
    const auto hash = annotation.source_sha256;
    if (existing == annotations.end()) annotations.push_back(std::move(annotation));
    else *existing = std::move(annotation);
    record(session, hash, "annotation");
}

void delete_annotation(Session& session, std::string_view id) {
    auto& annotations = session.document.annotations;
    const auto existing = std::ranges::find(annotations, id, &Annotation::id);
    if (existing == annotations.end()) throw Error(ErrorCode::invalid_argument, "Unknown annotation");
    const auto hash = existing->source_sha256;
    const std::string removed_id(id);
    annotations.erase(existing);
    record(session, hash, "annotation-delete", {{"id", removed_id}});
}

void load_view(Session& session, const ui::AnalysisRequest& request) {
    auto source = current_source(session);
    if (request.stream_index != session.stream) throw Error(ErrorCode::invalid_argument, "The active audio stream changed");
    const auto total = count_frames(session).value_or(0);
    auto frames = request.frames.value_or(FrameRange{0, total});
    if (total) frames.end = std::min(frames.end, total);
    if (frames.begin >= frames.end) throw Error(ErrorCode::invalid_argument, "The range to display is empty");
    FourierOptions fft{2048, 512};
    if (std::has_single_bit(request.fourier.window_size) && request.fourier.window_size >= 256 && request.fourier.window_size <= 8192) {
        fft.window_size = request.fourier.window_size;
        fft.hop_size = fft.window_size / 4;
    }
    // Keep the spectrogram matrix near 6 million values: a longer range uses a coarser hop.
    constexpr std::uint64_t budget = 6'000'000;
    const auto bins = fft.window_size / 2 + 1;
    // Even with a hop of one window the matrix grows with the range: a longer request is shortened from its start.
    const auto longest = static_cast<std::uint64_t>(budget / bins) * fft.window_size;
    frames.end = std::min(frames.end, frames.begin + longest);
    const auto length = frames.end - frames.begin;
    const auto needed = (length * bins + budget - 1) / budget;
    if (needed > fft.hop_size) fft.hop_size = static_cast<std::size_t>(std::min<std::uint64_t>(needed, fft.window_size));
    source.path = session.directory / source.path;
    auto audio = read_mono(source.path, request.stream_index, request.channel, frames.begin, frames.end);
    session.signal = make_preview(std::move(audio.buffer), frames.begin, fft);
}

void analyze(Session& session, ui::AnalysisRequest request, const AnalysisInputs& inputs, const ModelStore& models) {
    const auto source = current_source(session);
    if (request.stream_index != session.stream) throw Error(ErrorCode::invalid_argument, "The active audio stream changed");
    const auto id = unique_id();
    const auto& document = session.document;
    const auto& directory = session.directory;
    const auto& hash = source.sha256;
    const auto slice = [&] {
        const auto frames = request.frames ? *request.frames : FrameRange{0, count_frames(session).value()};
        return AnalysisSlice{hash, request.stream_index, frames, request.channel};
    };
    const auto basic = [&](const ReplaySettings& settings) {
        session.document.analyses.push_back(record_case_analysis(document, directory, slice(), id, settings));
    };
    const auto from_start = [&] {
        if (request.frames && request.frames->begin) {
            throw Error(ErrorCode::unsupported, "This tool accepts the entire track or a range starting at frame zero");
        }
        return DecodeOptions{request.stream_index, request.frames ? std::optional{request.frames->end} : std::nullopt};
    };
    switch (request.tool) {
    case Tool::signal_preview: {
        const auto selected = slice();
        if (selected.frames.begin >= selected.frames.end) throw Error(ErrorCode::invalid_argument, "Invalid preview range");
        const auto size = selected.frames.end - selected.frames.begin;
        const auto& fft = request.fourier;
        if (!std::has_single_bit(fft.window_size) || fft.window_size < 8 || fft.window_size > (1U << 20)
            || !fft.hop_size || fft.hop_size > fft.window_size) {
            throw Error(ErrorCode::invalid_argument, "Invalid preview FFT parameters");
        }
        const auto windows = size < fft.window_size ? 1 : 1 + (size - fft.window_size) / fft.hop_size;
        if (windows > 8'000'000 / (fft.window_size / 2 + 1)) {
            throw Error(ErrorCode::invalid_argument, "Spectrogram is too large. Select a shorter range or increase the FFT hop.");
        }
        auto wave = record_case_analysis(document, directory, selected, "waveform-" + id, WaveformSettings{1400});
        auto freq = record_case_analysis(document, directory, selected, "spectrum-" + id, fft);
        auto matrix = record_case_analysis(document, directory, selected, "spectrogram-" + id, SpectrogramSettings{fft});
        const auto& spec = std::get<Spectrum>(freq.measurements);
        const auto rate = static_cast<int>(std::lround(spec.bin_width_hz * fft.window_size));
        auto display = ui::prepare_signal_display(rate, selected.frames, std::get<std::vector<WaveformPoint>>(wave.measurements),
            &spec, &std::get<Spectrogram>(matrix.measurements));
        auto pcm = read_mono(directory / source.path, selected.stream_index, selected.channel, selected.frames.begin, selected.frames.end);
        ui::set_waveform_samples(display, std::move(pcm.buffer.interleaved));
        session.signal = std::make_shared<ui::SignalDisplay>(std::move(display));
        session.document.analyses.push_back(std::move(wave));
        session.document.analyses.push_back(std::move(freq));
        session.document.analyses.push_back(std::move(matrix));
        break;
    }
    case Tool::spectral_peaks: basic(SpectralPeaksSettings{request.fourier, request.band}); break;
    case Tool::welch: basic(request.fourier); break;
    case Tool::anomalies: basic(ScanOptions{}); break;
    case Tool::channel_stats:
        session.document.channel_stats.push_back(record_case_channel_stats(document, directory, hash, request.stream_index, slice().frames, id));
        break;
    case Tool::discontinuities: {
        DiscontinuityOptions options;
        options.decode = from_start();
        session.document.discontinuity_inspections.push_back(record_case_discontinuities(document, directory, hash, id, options));
        break;
    }
    case Tool::comparison: {
        if (inputs.comparison.empty()) throw Error(ErrorCode::invalid_argument, "Choose a second recording");
        const auto other = add_source(session, inputs.comparison);
        ComparisonOptions options;
        options.reference_channel = request.channel;
        session.document.comparisons.push_back(record_case_comparison(document, directory,
            hash, document.sources[other].sha256, id, options, from_start()));
        break;
    }
    case Tool::container_encoding:
        if (source.media.container == "mp3") {
            if (inputs.comparison.empty()) {
                session.document.encoding_inspections.push_back(record_case_mp3_inspection(document, directory, hash, id));
            } else {
                const auto reference = add_source(session, inputs.comparison);
                session.document.encoding_inspections.push_back(record_case_mp3_comparison(document, directory,
                    document.sources[reference].sha256, hash, id));
            }
        } else {
            session.document.encoding_inspections.push_back(record_case_wave_inspection(document, directory, hash, id));
        }
        break;
    case Tool::lsb:
        session.document.lsb_inspections.push_back(record_case_lsb_inspection(document, directory, hash, id, request.frames));
        break;
    case Tool::enf: {
        const auto reference = read_reference(inputs.enf_reference);
        CaseEnfOptions options;
        options.trace.hop_seconds = reference.cadence_seconds;
        session.document.enf_analyses.push_back(record_case_enf(document, directory, slice(), id, reference, options));
        break;
    }
    case Tool::dtmf:
        session.document.dtmf_analyses.push_back(record_case_dtmf(document, directory, slice(), id));
        break;
    case Tool::c2pa: {
        C2paVerificationOptions options;
        if (!inputs.c2pa_sidecar.empty()) {
            options.sidecar = new_asset(session, "manifests", ".c2pa");
            copy_asset(inputs.c2pa_sidecar, directory / *options.sidecar);
        }
        try {
            session.document.c2pa_verifications.push_back(record_case_c2pa(document, directory, hash, id, options));
        } catch (...) {
            std::error_code error;
            if (options.sidecar) fs::remove(directory / *options.sidecar, error);
            throw;
        }
        break;
    }
    case Tool::synthetic_speech:
        session.document.speech_detections.push_back(record_case_speech_detection(document, directory, models,
            slice(), id, {.allow_download = false}));
        break;
    case Tool::filtered_excerpt:
        if (!request.band) throw Error(ErrorCode::invalid_argument, "Choose a listening band");
        session.document.filtered_excerpts.push_back(record_case_filtered_excerpt(document, directory, slice(), id, *request.band,
            new_asset(session, "excerpts", ".wav")));
        break;
    case Tool::channel_excerpt:
        session.document.excerpts.push_back(export_case_excerpt(document, directory, slice(), id, new_asset(session, "excerpts", ".wav")));
        break;
    }
    record(session, hash, "analysis", {{"id", id}, {"tool", std::to_string(static_cast<int>(request.tool))},
        {"tool_name", ui::tool_info(request.tool).label}, {"stream", std::to_string(request.stream_index)}});
}

void update_case(Session& session, std::string title, CaseInformation information, ReportSettings report) {
    auto changed = session.document;
    changed.title = std::move(title);
    changed.information = std::move(information);
    changed.report = std::move(report);
    static_cast<void>(serialize_case(changed)); // Rejects invalid report settings before they reach the case.
    const bool details = changed.title != session.document.title || changed.information != session.document.information;
    const bool report_changed = changed.report != session.document.report;
    if (!details && !report_changed) return;
    session.document = std::move(changed);
    // Unlike an analysis, these changes leave the measurements untouched: the last verification stays valid.
    if (details) session.document.history.push_back({timestamp(), {}, "case-information", {}});
    if (report_changed) session.document.history.push_back({timestamp(), {}, "report-settings", {}});
    session.dirty = true;
}

Playback audition(const Session& session, const ui::AnalysisRequest& selection, std::optional<std::uint64_t> from,
    const ui::ListeningOptions& listening, const PluginRegistry* plugins, const fs::path& reference_recording) {
    static constexpr std::string_view recording_reference = "reference-recording";
    auto source = current_source(session);
    source.path = session.directory / source.path;
    if (!verify_source(source)) throw Error(ErrorCode::integrity, "Audio source failed SHA-256 verification");
    const auto start = selection.frames ? selection.frames->begin : from.value_or(0);
    // Without a selection, playback from the cursor is limited to ten minutes to bound memory.
    const auto* track = detail_track(source, selection.stream_index);
    const auto ten_minutes = static_cast<std::uint64_t>(track ? std::max(track->sample_rate, 1) : 48000) * 600;
    auto result = read_mono(source.path, selection.stream_index, selection.channel, start,
        selection.frames ? selection.frames->end : start + ten_minutes);
    const auto end = selection.frames ? selection.frames->end : start + ten_minutes;
    std::vector<PluginRun> chain;
    for (const auto& step : listening.chain) {
        if (step.enabled) chain.push_back(step.run);
    }
    if (plugins && !chain.empty()) {
        const auto* first = plugins->find(chain.front().plugin_id);
        if (first && first->plugin->descriptor().multichannel) {
            result = read_mono(source.path, selection.stream_index, selection.channel, start, end, true);
        }
        for (auto& run : chain) {
            const auto* entry = plugins->find(run.plugin_id);
            if (entry && entry->plugin->descriptor().reference == PluginReferenceKind::recording && !run.reference
                && !reference_recording.empty()) {
                run.reference = PluginReference{std::string(recording_reference), 0, {}, {ChannelMode::average}};
            }
        }
        std::vector<AudioBuffer> references;
        references.reserve(chain.size());
        const auto reader = [&](const PluginReference& reference) -> std::optional<PluginAudio> {
            if (reference.source_sha256 == recording_reference) {
                // Thirty minutes at most: enough to align a listening passage with a broadcast or a song.
                auto decoded = decode(reference_recording, {{}, static_cast<std::uint64_t>(30 * 60 * 192000)});
                references.push_back(select_audio(decoded.audio.view(), {{}, {ChannelMode::average}}));
                return PluginAudio{references.back().view(), 0, decoded.audio.channels};
            }
            const auto other = std::ranges::find(session.document.sources, reference.source_sha256, &SourceFile::sha256);
            if (other == session.document.sources.end()) return std::nullopt;
            const auto path = session.directory / other->path;
            const auto frames = reference.frames.value_or(FrameRange{0, std::numeric_limits<std::uint64_t>::max()});
            auto audio = read_mono(path, reference.stream_index, reference.channel, frames.begin,
                reference.frames ? std::optional{frames.end} : std::nullopt);
            references.push_back(std::move(audio.buffer));
            return PluginAudio{references.back().view(), frames.begin, audio.decode.track.channels};
        };
        PluginContext context;
        result.buffer = apply_processing(*plugins, {result.buffer.view(), start, result.decode.track.channels}, chain, context, reader);
    } else if (result.buffer.channels > 1) {
        result.buffer = select_audio(result.buffer.view(), {{}, selection.channel});
    }
    if (selection.band) result.buffer = listen_band(result.buffer.view(), *selection.band);
    enhance(result.buffer, listening);
    return {std::move(result.buffer), start};
}

namespace {

// Registers the reference recording of the plugin inputs as a case source.
std::optional<PluginReference> recording_reference_of(Session& session, const AnalysisInputs& inputs, bool required) {
    if (inputs.plugin_reference.empty()) {
        if (required) throw Error(ErrorCode::invalid_argument, "Choose the reference recording");
        return std::nullopt;
    }
    const auto index = add_source(session, inputs.plugin_reference);
    const auto& source = session.document.sources[index];
    return PluginReference{source.sha256, source.media.audio_tracks.front().stream_index, std::nullopt, {ChannelMode::average}};
}

} // namespace

void analyze_plugin(Session& session, const ui::PluginAnalysis& request, const AnalysisInputs& inputs, const PluginRegistry& plugins) {
    const auto source = current_source(session);
    const auto& selection = request.selection;
    if (selection.stream_index != session.stream) throw Error(ErrorCode::invalid_argument, "The active audio stream changed");
    const auto* entry = plugins.find(request.run.plugin_id);
    if (!entry) throw Error(ErrorCode::unsupported, "The plugin is not installed: " + request.run.plugin_id);
    const auto& descriptor = entry->plugin->descriptor();
    auto run = request.run;
    if (request.reference_recording) run.reference = recording_reference_of(session, inputs, descriptor.requires_reference);
    FrameRange frames{0, 0};
    if (descriptor.scope != PluginScope::file) frames = selection.frames ? *selection.frames : FrameRange{0, count_frames(session).value()};
    const AnalysisSlice slice{source.sha256, selection.stream_index, frames, selection.channel};
    const auto id = unique_id();
    session.document.plugin_analyses.push_back(record_case_plugin_analysis(session.document, session.directory, plugins, slice, run, id));
    record(session, source.sha256, "plugin-analysis", {{"id", id}, {"plugin", descriptor.id}, {"plugin_version", descriptor.version},
        {"tool_name", descriptor.label}, {"stream", std::to_string(selection.stream_index)}});
}

void export_processed(Session& session, const ui::ExportProcessed& request, const AnalysisInputs& inputs,
    const PluginRegistry& plugins) {
    const auto source = current_source(session);
    const auto& selection = request.selection;
    if (selection.stream_index != session.stream) throw Error(ErrorCode::invalid_argument, "The active audio stream changed");
    if (!selection.frames || selection.frames->begin >= selection.frames->end) {
        throw Error(ErrorCode::invalid_argument, "Select the passage to process");
    }
    auto chain = request.chain;
    std::optional<PluginReference> recording;
    std::string names;
    for (auto& run : chain) {
        const auto* entry = plugins.find(run.plugin_id);
        if (!entry) throw Error(ErrorCode::unsupported, "The plugin is not installed: " + run.plugin_id);
        const auto& descriptor = entry->plugin->descriptor();
        if (descriptor.reference == PluginReferenceKind::recording && !run.reference) {
            if (!recording) recording = recording_reference_of(session, inputs, descriptor.requires_reference);
            run.reference = recording;
        }
        names += (names.empty() ? "" : ", ") + descriptor.label;
    }
    const AnalysisSlice slice{source.sha256, selection.stream_index, *selection.frames, selection.channel};
    const auto id = unique_id();
    session.document.processed_excerpts.push_back(record_case_processed_excerpt(session.document, session.directory, plugins, slice,
        chain, new_asset(session, "processed", ".wav"), id));
    record(session, source.sha256, "processed-excerpt", {{"id", id}, {"chain", names}, {"stream", std::to_string(selection.stream_index)}});
}

} // namespace cy::audio::desktop
