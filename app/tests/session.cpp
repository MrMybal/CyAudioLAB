#include "session.hpp"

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
        // A detailed view is displayed without being recorded in the case.
        auto view = session;
        load_view(view, {ui::Tool::signal_preview, view.stream, FrameRange{2000, 9000}, {}, {1024, 256}, {}});
        require(view.signal && view.signal->coverage.begin == 2000 && view.signal->coverage.end == 9000
            && view.document.analyses.empty() && view.document.history.empty(), "Detailed view was recorded or misplaced");
        bool rejected = false;
        try { load_view(view, {ui::Tool::signal_preview, view.stream, FrameRange{5000, 5000}, {}, {}, {}}); }
        catch (const Error& error) { rejected = error.code() == ErrorCode::invalid_argument; }
        require(rejected, "An empty view was accepted");
    }
    auto selection = ui::AnalysisRequest{ui::Tool::signal_preview, session.stream,
        FrameRange{400, 8000}, {}, {256, 128}, {}};
    const ModelStore store(work / "models");
    analyze(session, selection, {}, store);
    require(session.document.analyses.size() == 3 && session.signal->coverage.begin == 400, "Preview was not recorded");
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
    delete_annotation(session, session.document.annotations.back().id);
    require(session.document.annotations.size() == 1 && session.document.annotations.front().label == "mark"
        && session.document.history.back().operation == "annotation-delete", "Annotation deletion was not recorded");
    const auto manifest = work / "cases" / "study.json";
    save_project(session, manifest);
    auto restored = empty_session(work);
    open_case(restored, manifest);
    require(!restored.dirty && restored.document.annotations.size() == 1, "Annotation did not survive save");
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
        std::cout << "Session, replay, analysis, playback buffer and export verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
