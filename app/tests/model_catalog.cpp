#include "session.hpp"

#include <cymodelhub/client.hpp>

#include <chrono>
#include <fstream>
#include <iostream>
#include <string_view>

namespace {
namespace fs = std::filesystem;
namespace audio = cy::audio;
namespace app = cy::audio::desktop;
namespace ui = cy::audio::ui;
using namespace std::chrono_literals;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string path_text(const fs::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

cymodelhub::Package package(const fs::path& file, std::string repository, std::string revision) {
    const auto name = path_text(file.filename());
    return {.name = name, .repository = std::move(repository), .revision = std::move(revision),
        .format = "onnx", .entry = name, .files = {{name, fs::file_size(file), audio::sha256(file), "weights"}}};
}

void catalogue(const fs::path& work, const fs::path& model, const fs::path& recording) {
    const audio::ModelStore store(work / "cache");
    const auto absent = app::inspect_models(store);
    require(absent.hub == app::HubState::absent && absent.can_install && !absent.usable(), "Expected an empty catalogue");

    cymodelhub::Client hub({.start_service = false});
    hub.connect(); // The application client started the service for this profile.
    const auto shared = work / "shared";
    const auto fixture = shared / "fixture" / "fixture.onnx";
    const auto weights = shared / "aasist" / "aasist.onnx";
    fs::create_directories(fixture.parent_path());
    fs::create_directories(weights.parent_path());
    std::ofstream(fixture, std::ios::binary) << "CyAudioLab catalogue fixture";
    const auto root = hub.invoke("roots_add", {{"path", path_text(shared)}});
    require(hub.wait_job(root.at("job").get<std::string>(), 10s).at("state") == "done", "Could not register the test root");
    const auto fictional = package(fixture, "fixture/audio-model", "test-r1");
    hub.wait(hub.register_model(fixture.parent_path(), fictional), 10s);
    const auto resolved = hub.resolve("fixture/audio-model");
    require(resolved && fs::equivalent(resolved->path, fixture.parent_path()), "Could not resolve the fictional model");
    require(app::inspect_models(store).hub == app::HubState::absent, "Accepted an unrelated catalogue model");
    std::cout << "Service started, fictional model resolved, AASIST absent\n";

    const auto& descriptor = audio::speech_detector_model();
    fs::copy_file(model, weights);
    require(audio::sha256(weights) == descriptor.sha256, "Wrong AASIST fixture");
    hub.wait(hub.register_model(weights.parent_path(), package(weights, "SpeechAntiSpoofingBenchmarks/AASIST", descriptor.version)), 10s);
    const auto found = app::inspect_models(store);
    require(found.hub == app::HubState::ready && !found.local && fs::equivalent(found.shared_file, weights), "Wrong shared model returned");
    require(app::install_shared_model(store).shared_file == found.shared_file, "Ready model was not reused by install");
    const auto models = found.for_analysis(store);
    require(models.installed(descriptor) == found.shared_file, "Detector did not select the shared file");
    auto session = app::empty_session(work / "session");
    app::open_audio(session, recording);
    ui::AnalysisRequest request;
    request.tool = ui::Tool::synthetic_speech;
    request.stream_index = session.stream;
    app::analyze(session, request, {}, models);
    require(session.document.speech_detections.size() == 1 && session.document.speech_detections.front().result.score.has_value(),
        "The shared AASIST file did not produce a score");
    const auto manifest = work / "case.json";
    app::save_project(session, manifest);
    require(audio::replay_case(manifest, &models).matches_recorded, "Reopened case did not replay with the shared model");
    require(!fs::exists(work / "cache") && audio::sha256(weights) == descriptor.sha256, "Shared model was copied or changed");
    std::cout << "Pinned shared file used for inference and replay with an empty local cache\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view mode = argc > 1 ? argv[1] : "";
        if (mode == "unavailable" && argc == 3) {
            const auto catalog = app::inspect_models(audio::ModelStore(fs::path(argv[2]) / "cache"));
            require(catalog.hub == app::HubState::unavailable && !catalog.usable() && !catalog.detail.empty(),
                "Expected a service-unavailable error");
            std::cout << "Unavailable service reported\n";
        } else if (mode == "catalogue" && argc == 5) {
            catalogue(argv[2], argv[3], argv[4]);
        } else if (mode == "running" || mode == "stop") {
            cymodelhub::Client hub({.start_service = false});
            if (mode == "running") {
                require(hub.available(), "The application stopped the shared service");
                std::cout << "Service still running after client exit\n";
            } else if (hub.available()) {
                hub.invoke("hub_shutdown");
            }
        } else {
            return 2;
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
