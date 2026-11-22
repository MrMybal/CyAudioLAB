#include "session.hpp"

#include <cytools/modelhub.hpp>

namespace cy::audio::desktop {

Catalog inspect_models(const ModelStore& store) {
    Catalog result;
    const auto& model = speech_detector_model();
    result.local = store.installed(model).has_value();
    try {
        cytools::ModelHub hub({{"startService", false}, {"requestTimeoutMs", 1500}});
        const auto lookup = hub.call({{"command", "models_check"}, {"arguments", {
            {"repository", "SpeechAntiSpoofingBenchmarks/AASIST"}, {"revision", model.version},
            {"format", "onnx"}, {"integrity", "hashes"}, {"file", "aasist.onnx"}, {"sha256", model.sha256}
        }}});
        result.detail = lookup.value("status", std::string{});
        result.hub = HubState::available;
        if (result.detail == "ready") {
            std::string text;
            for (const auto* key : {"entry", "path"}) {
                const auto field = lookup.find(key);
                if (field != lookup.end() && field->is_string()) text = field->get<std::string>();
                if (!text.empty()) break;
            }
            const auto path = std::filesystem::path(std::u8string(text.begin(), text.end()));
            if (path.is_absolute() && std::filesystem::is_regular_file(path)) {
                result.shared_file = path;
                result.hub = HubState::ready;
            }
        }
    } catch (const std::exception& error) {
        result.hub = HubState::unavailable;
        result.detail = error.what();
    }
    return result;
}

} // namespace cy::audio::desktop
