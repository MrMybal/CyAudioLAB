#include "session.hpp"

#include <cymodelhub/client.hpp>

#include <chrono>

namespace cy::audio::desktop {
namespace {
using namespace std::chrono_literals;
using cymodelhub::Availability;

constexpr auto repository = "SpeechAntiSpoofingBenchmarks/AASIST";
constexpr auto filename = "aasist.onnx";

cymodelhub::Requirement speech_requirement() {
    const auto& model = speech_detector_model();
    return {.repository = repository, .file = filename, .revision = model.version, .format = "onnx",
        .files = {{filename, model.byte_size, model.sha256, "weights"}}, .integrity = "hashes"};
}

void check_stop(const OperationControl& control) {
    if (control.stop.stop_requested()) throw Error(ErrorCode::cancelled, "Model operation cancelled");
}

void wait_for_model(cymodelhub::Client& hub, const cymodelhub::Installation& task, const OperationControl& control) {
    try {
        static_cast<void>(hub.wait(task, 1h, [&](const auto& job) {
            check_stop(control);
            if (control.progress) {
                const auto total = job.value("total", std::uint64_t{});
                control.progress({OperationStage::transferring_model, OperationUnit::bytes,
                    job.value("done", std::uint64_t{}), total ? std::optional{total} : std::nullopt,
                    speech_detector_model().id});
            }
        }));
    } catch (const Error& error) {
        if (error.code() == ErrorCode::cancelled) {
            try { hub.leave(task); } catch (const cymodelhub::Error&) {}
        }
        throw;
    }
}

cymodelhub::Resolution check_model(cymodelhub::Client& hub, const cymodelhub::Requirement& need,
    const OperationControl& control) {
    check_stop(control);
    auto found = hub.check(need);
    if (found.status == Availability::unverified && found.model) {
        check_stop(control);
        wait_for_model(hub, hub.verify(found.model->id), control);
        found = hub.check(need);
    }
    check_stop(control);
    return found;
}

bool installable(Availability status) {
    return status == Availability::absent || status == Availability::installing || status == Availability::incomplete;
}

Catalog describe_model(const cymodelhub::Resolution& found, bool local) {
    Catalog result{.hub = found.status == Availability::absent ? HubState::absent : HubState::not_ready,
        .detail = found.status_name, .local = local, .can_install = installable(found.status)};
    for (const auto& reason : found.reasons) result.detail += "\n" + reason;
    for (const auto& problem : found.problems) {
        result.detail += "\n" + problem.value("path", "") + " — " + problem.value("problem", "");
    }
    if (found.ready()) {
        const auto& path = found.entry.empty() ? found.path : found.entry;
        std::error_code error;
        if (path.is_absolute() && std::filesystem::is_regular_file(path, error)) {
            result.shared_file = path;
            result.detail.clear();
            result.hub = HubState::ready;
        } else {
            result.detail = "CyModelHub returned an inaccessible model file.";
        }
    }
    return result;
}

Catalog model_catalog(const ModelStore& store, const OperationControl& control, bool install) {
    const auto local = store.installed(speech_detector_model()).has_value();
    auto need = speech_requirement();
    cymodelhub::Client hub({.request_timeout = 5s});
    try {
        auto found = check_model(hub, need, control);
        if (install && installable(found.status)) {
            cymodelhub::InstallRequest request{.repository = need.repository, .file = need.file,
                .revision = need.revision, .sha256 = need.files.front().sha256};
            wait_for_model(hub, hub.install(std::move(request)), control);
            found = check_model(hub, need, control);
        }
        return describe_model(found, local);
    } catch (const cymodelhub::Error& error) {
        check_stop(control);
        if (install && error.code != "ServiceUnavailable") throw;
        return {.hub = HubState::unavailable, .detail = error.what(), .local = local};
    }
}
} // namespace

ModelStore Catalog::for_analysis(const ModelStore& store) const {
    return shared_file.empty() ? store : store.with_read_only_model(speech_detector_model(), shared_file);
}

Catalog inspect_models(const ModelStore& store, const OperationControl& control) {
    return model_catalog(store, control, false);
}

Catalog install_shared_model(const ModelStore& store, const OperationControl& control) {
    return model_catalog(store, control, true);
}

} // namespace cy::audio::desktop
