#include "listening.hpp"
#include "session.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace cy::audio;
using namespace cy::audio::desktop;
namespace fs = std::filesystem;

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void wave(const fs::path& path) {
    constexpr int frames = 16000;
    std::ofstream out(path, std::ios::binary);
    const auto le = [&](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) out.put(static_cast<char>(value >> (i * 8)));
    };
    out.write("RIFF", 4); le(36 + frames * 2, 4); out.write("WAVEfmt ", 8);
    le(16, 4); le(1, 2); le(1, 2); le(8000, 4); le(16000, 4); le(2, 2); le(16, 2);
    out.write("data", 4); le(frames * 2, 4);
    for (int i = 0; i < frames; ++i) {
        const auto tone = 12000 * std::sin(2 * std::numbers::pi * 500 * i / 8000);
        le(static_cast<std::uint16_t>(static_cast<std::int16_t>(tone)), 2);
    }
    require(out.good(), "Cannot create test WAV");
}

// Halves the level; with a reference, subtracts it instead.
class Halve final : public Plugin {
public:
    explicit Halve(bool reference) {
        descriptor_.id = reference ? "test.subtract" : "test.halve";
        descriptor_.version = "1.0.0";
        descriptor_.kind = PluginKind::processor;
        descriptor_.label = reference ? "Subtract" : "Halve";
        if (reference) {
            descriptor_.reference = PluginReferenceKind::recording;
            descriptor_.requires_reference = true;
        }
    }
    [[nodiscard]] const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }
    AudioBuffer process(const PluginRequest& request, PluginContext&) const override {
        AudioBuffer output{{request.input.audio.interleaved.begin(), request.input.audio.interleaved.end()}, request.input.audio.sample_rate, 1};
        for (std::size_t i = 0; i < output.interleaved.size(); ++i) {
            if (request.reference) {
                const auto& other = request.reference->audio.interleaved;
                const auto index = request.input.first_frame + i;
                output.interleaved[i] -= index < other.size() ? other[index] : 0.0F;
            } else {
                output.interleaved[i] *= 0.5F;
            }
        }
        return output;
    }

private:
    PluginDescriptor descriptor_;
};

class Peak final : public Plugin {
public:
    Peak() {
        descriptor_.id = "test.peak";
        descriptor_.version = "1.0.0";
        descriptor_.label = "Peak";
        descriptor_.scope = PluginScope::whole_track;
    }
    [[nodiscard]] const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }
    PluginResult analyze(const PluginRequest& request, PluginContext&) const override {
        double peak = 0;
        for (const auto sample : request.input.audio.interleaved) peak = std::max(peak, static_cast<double>(std::abs(sample)));
        PluginResult result;
        result.metrics.push_back({"peak", "Peak", "FS", peak, 0});
        result.events.push_back({"start", "Start", {request.input.first_frame, request.input.first_frame + 10}, {}, {}, peak,
            EventSeverity::notice, {}});
        return result;
    }

private:
    PluginDescriptor descriptor_;
};

void plugins(const fs::path& work) {
    fs::create_directories(work);
    const auto input = work / "plugin-source.wav";
    wave(input);
    auto session = empty_session(work);
    open_audio(session, input);
    PluginRegistry registry;
    registry.add(std::make_shared<Halve>(false));
    registry.add(std::make_shared<Halve>(true));
    registry.add(std::make_shared<Peak>());
    const ui::AnalysisRequest range{ui::Tool::signal_preview, session.stream, FrameRange{2000, 9000}, {}, {}, {}};

    // Listening chain: nothing is recorded.
    ui::ListeningOptions listening;
    listening.chain.push_back({{"test.halve", {}, {}, {}, {}}, true});
    const auto plain = audition(session, range);
    const auto halved = audition(session, range, {}, listening, &registry);
    require(halved.audio.interleaved.size() == plain.audio.interleaved.size()
        && std::abs(halved.audio.interleaved[100] - plain.audio.interleaved[100] * 0.5F) < 1e-6F, "Listening chain not applied");
    listening.chain.front().enabled = false;
    const auto bypassed = audition(session, range, {}, listening, &registry);
    require(bypassed.audio.interleaved == plain.audio.interleaved, "A disabled step was applied");
    ui::ListeningOptions cancel;
    cancel.chain.push_back({{"test.subtract", {}, {}, {}, {}}, true});
    const auto cancelled = audition(session, range, {}, cancel, &registry, input);
    require(std::ranges::all_of(cancelled.audio.interleaved, [](float sample) { return std::abs(sample) < 1e-6F; }),
        "The reference recording was not supplied to the chain");
    require(session.document.plugin_analyses.empty() && session.document.processed_excerpts.empty(), "Listening recorded a result");

    // Recorded analysis over the whole track, and a processed excerpt.
    AnalysisInputs inputs;
    ui::PluginAnalysis analysis{range, {"test.peak", {}, {}, {}, {}}, false};
    analyze_plugin(session, analysis, inputs, registry);
    const auto& record = session.document.plugin_analyses.at(0);
    require(record.slice.frames.begin == 0 && record.slice.frames.end == 16000 && record.result.metrics.at(0).value > 0.3,
        "Whole-track plugin analysis was not recorded");
    ui::ExportProcessed processed{range, {{"test.halve", {}, {}, {}, {}}}, false};
    export_processed(session, processed, inputs, registry);
    ui::ExportProcessed missing{range, {{"test.subtract", {}, {}, {}, {}}}, true};
    try {
        export_processed(session, missing, inputs, registry);
        throw std::runtime_error("A missing reference recording was accepted");
    } catch (const Error& error) {
        require(error.code() == ErrorCode::invalid_argument, "Wrong error for a missing reference recording");
    }
    inputs.plugin_reference = input;
    export_processed(session, missing, inputs, registry);
    require(session.document.processed_excerpts.size() == 2 && session.document.processed_excerpts[1].chain.at(0).reference,
        "Processed excerpts were not recorded");
    save_project(session, work / "plugins.json");
    auto restored = empty_session(work);
    open_case(restored, work / "plugins.json");
    const auto replay = replay_case(restored.document, restored.directory, nullptr, &registry);
    for (const auto& file : replay.files) {
        if (file.status != CaseFileStatus::verified) std::cerr << "file " << file.id << ": " << file.detail << std::endl;
    }
    for (const auto& item : replay.analyses) {
        if (item.status != CaseReplayStatus::matched) std::cerr << item.id << " (" << item.analyzer << "): " << item.detail << std::endl;
    }
    require(replay.matches_recorded, "Plugin results of the session did not replay");
}

void roundtrip(const fs::path& work) {
    fs::create_directories(work / "cases");
    const auto input = work / "original.wav";
    wave(input);
    auto session = empty_session(work);
    open_audio(session, input);
    require(session.signal && session.frames == 16000 && session.source(), "Opening audio did not prepare a signal");
    require(session.overview && session.overview->frames == 16000 && !session.overview->peaks.empty()
        && session.overview->peaks.size() * session.overview->frames_per_point >= 16000, "Overview does not cover the track");
    const auto initial_sha = session.source()->sha256;
    {
        // Positioned PCM reading returns exactly the decoded samples; listening aids change only the playback.
        const ui::AnalysisRequest range{ui::Tool::signal_preview, session.stream, FrameRange{2000, 9000}, {}, {}, {}};
        const auto positioned = audition(session, range);
        const auto whole = decode(input);
        require(positioned.begin == 2000 && positioned.audio.interleaved.size() == 7000
            && std::equal(positioned.audio.interleaved.begin(), positioned.audio.interleaved.end(), whole.audio.interleaved.begin() + 2000),
            "Positioned playback differs from a decode from the start");
        ui::ListeningOptions loud;
        loud.normalize = true;
        const auto normalized = audition(session, range, {}, loud);
        float peak = 0;
        for (const auto sample : normalized.audio.interleaved) peak = std::max(peak, std::abs(sample));
        require(std::abs(peak - std::pow(10.0F, -1.0F / 20)) < 1e-3F && session.document.analyses.empty(),
            "Normalization did not reach -1 dBFS or was recorded");
    }
    {
        // Steady noise everywhere and a tone in the second half: the noise-only half must become much quieter.
        std::vector<float> samples(32000);
        std::uint32_t seed = 12345;
        for (std::size_t i = 0; i < samples.size(); ++i) {
            seed = seed * 1664525U + 1013904223U;
            const auto noise = (static_cast<float>(seed >> 8) / 16777216.0F - 0.5F) * 0.1F;
            const auto tone = i >= 16000 ? 0.5F * static_cast<float>(std::sin(2 * std::numbers::pi * 1000 * static_cast<double>(i) / 8000)) : 0.0F;
            samples[i] = noise + tone;
        }
        const auto rms = [](const std::vector<float>& values, std::size_t begin, std::size_t end) {
            double sum = 0;
            for (auto i = begin; i < end; ++i) sum += values[i] * values[i];
            return std::sqrt(sum / static_cast<double>(end - begin));
        };
        const auto noise_before = rms(samples, 2000, 14000);
        const auto tone_before = rms(samples, 18000, 30000);
        reduce_noise(samples, 1.0F);
        require(rms(samples, 2000, 14000) < noise_before * 0.4 && rms(samples, 18000, 30000) > tone_before * 0.85,
            "Noise reduction did not lower the noise while keeping the tone");
    }
    {
        // A detailed view is displayed without being recorded in the case.
        auto view = session;
        load_view(view, {ui::Tool::signal_preview, view.stream, FrameRange{2000, 9000}, {}, {1024, 256}, {}});
        require(view.signal && view.signal->coverage.begin == 2000 && view.signal->coverage.end == 9000
            && view.document.analyses.empty() && view.document.history.empty(), "Detailed view was recorded or misplaced");
        require(view.signal->samples.size() == 7000 && view.signal->samples.at(4) == 12000.0F / 32768,
            "Zoom did not retain the original PCM samples at the selected offset");
        const auto detail = ui::refine_spectrogram(*view.signal, {{8900, 9000}, 4});
        require(detail.spectrogram_hop == 4 && detail.spectrogram_starts.size() == 25
            && detail.spectrogram_starts.front() == 8900 && detail.spectrogram_starts.back() == 8996
            && detail.spectrogram_bin_hz == view.signal->spectrogram_bin_hz,
            "Spectrogram zoom lost its time positions or changed the frequency grid near the end of the view");
        bool rejected = false;
        try { load_view(view, {ui::Tool::signal_preview, view.stream, FrameRange{5000, 5000}, {}, {}, {}}); }
        catch (const Error& error) { rejected = error.code() == ErrorCode::invalid_argument; }
        require(rejected, "An empty view was accepted");
    }
    auto selection = ui::AnalysisRequest{ui::Tool::signal_preview, session.stream,
        FrameRange{400, 8000}, {}, {256, 128}, {}};
    const ModelStore store(work / "models");
    analyze(session, selection, {}, store);
    require(session.document.analyses.size() == 3 && session.signal->coverage.begin == 400 && session.signal->samples.size() == 7600,
        "Recorded preview did not retain its decoded samples");
    selection.tool = ui::Tool::channel_stats;
    analyze(session, selection, {}, store);
    selection.tool = ui::Tool::filtered_excerpt;
    selection.band = FrequencyBand{200, 900};
    analyze(session, selection, {}, store);
    const auto playing = audition(session, selection);
    require(playing.begin == 400 && playing.audio.view().frame_count() == 7600, "Playback range is wrong");
    save_annotation(session, {{}, initial_sha, session.stream, {500, 550}, selection.band, {}, "mark", "notes", {}});
    save_annotation(session, {{}, initial_sha, session.stream, {700, 700}, {}, {}, "point", {}, {}});
    require(session.document.annotations.size() == 2, "Annotations were not added");
    const auto deleted_id = session.document.annotations.back().id;
    delete_annotation(session, session.document.annotations.back().id);
    require(session.document.annotations.size() == 1 && session.document.annotations.front().label == "mark"
        && session.document.history.back().operation == "annotation-delete"
        && session.document.history.back().parameters == Tags{{"id", deleted_id}}, "Annotation deletion was not recorded");
    {
        // Case details and report settings are saved without invalidating a verification.
        auto edited = session;
        edited.replay = std::make_shared<CaseReplayReport>();
        const auto excluded = edited.document.analyses.front().id;
        update_case(edited, "Study", {"REF-1", "Examiner", {}, {}, {}, {}, "Conclusion"}, {{excluded}, true, false});
        require(edited.document.title == "Study" && edited.document.information.reference == "REF-1"
            && edited.document.report.excluded_results.size() == 1 && edited.replay && edited.dirty
            && edited.document.history.back().operation == "report-settings", "Case details were not applied");
        bool rejected = false;
        try { update_case(edited, "Study", {}, {{"unknown"}, true, true}); }
        catch (const Error& error) { rejected = error.code() == ErrorCode::format; }
        require(rejected && edited.document.information.reference == "REF-1", "An unknown excluded result was accepted");
        session = std::move(edited);
        session.replay.reset();
    }
    const auto manifest = work / "cases" / "study.json";
    save_project(session, manifest);
    auto restored = empty_session(work);
    open_case(restored, manifest);
    require(!restored.dirty && restored.document.annotations.size() == 1 && restored.document.information.reference == "REF-1"
        && restored.document.report.excluded_results.size() == 1, "Annotation or case details did not survive save");
    require(restored.document.filtered_excerpts.size() == 1 &&
        verify_case_filtered_excerpt(restored.directory, restored.document.filtered_excerpts.front()),
        "Derived WAV was not carried into the saved case");
    restored.replay = std::make_shared<CaseReplayReport>(replay_case(restored.document, restored.directory, &store));
    require(restored.replay->matches_recorded && restored.replay->analyses.size() == 5, "Case replay did not match");
    export_html(restored, work / "case.html");
    export_json(restored, work / "replay.json");
    require(load_case_replay(work / "replay.json").matches_recorded && sha256(input) == initial_sha, "Export or source integrity failed");
    try {
        export_html(restored, input);
        throw std::runtime_error("HTML export overwrote an input");
    } catch (const Error& error) {
        require(error.code() == ErrorCode::integrity, "Wrong error when protecting evidence");
    }
    std::stop_source stop;
    try {
        with_operation_control({stop.get_token(), [&](const OperationProgress& event) {
            if (event.stage == OperationStage::verifying_files) stop.request_stop();
        }}, [&] { static_cast<void>(replay_case(restored.document, restored.directory, &store)); });
        throw std::runtime_error("Replay did not cancel");
    } catch (const Error& error) {
        require(error.code() == ErrorCode::cancelled, "Wrong replay cancellation");
    }
    {
        std::ofstream altered(input, std::ios::app | std::ios::binary);
        altered.put('x');
    }
    open_case(restored, manifest);
    require(!restored.signal && !replay_case(restored.document, restored.directory, &store).matches_recorded,
        "Altered evidence did not remain reopenable and mismatched");
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--make-wave") {
            wave(fs::path(argv[2]));
            return 0;
        }
        require(argc == 2, "Expected a test directory");
        const auto work = fs::absolute(fs::path(argv[1]) / unique_id());
        roundtrip(work);
        plugins(work / "plugins");
        std::cout << "Session, replay, analysis, playback buffer and export verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
