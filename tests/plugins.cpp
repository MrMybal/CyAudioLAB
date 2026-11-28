// Plugin contract: descriptors, parameters, case recording, schema 17 round trip, replay, processed excerpts
// and an external library loaded through the C ABI.

#include <cy_audio_lab/evidence.hpp>
#include <cy_audio_lab/plugin.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {

using namespace cy::audio;
namespace fs = std::filesystem;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Function>
void require_error(ErrorCode code, Function&& function, const std::string& message) {
    try {
        function();
    } catch (const Error& error) {
        if (error.code() == code) return;
        throw std::runtime_error(message + ": wrong error " + error.what());
    }
    throw std::runtime_error(message + ": no error");
}

// Peak level and the frames above half of it, as events.
class LevelPlugin final : public Plugin {
public:
    explicit LevelPlugin(std::string version = "1.0.0") {
        descriptor_.id = "test.level";
        descriptor_.version = std::move(version);
        descriptor_.label = "Level";
        descriptor_.category = "Measurement";
        descriptor_.uses_band = true;
        PluginParameter threshold;
        threshold.id = "threshold";
        threshold.label = "Threshold";
        threshold.minimum = 0;
        threshold.maximum = 1;
        threshold.default_number = 0.5;
        PluginParameter mode;
        mode.id = "mode";
        mode.label = "Mode";
        mode.kind = ParameterKind::choice;
        mode.choices = {{"peak", "Peak"}, {"rms", "RMS"}};
        mode.default_choice = "peak";
        descriptor_.parameters = {threshold, mode};
    }
    [[nodiscard]] const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }
    PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        context.check();
        PluginResult result;
        double peak = 0;
        double energy = 0;
        for (const auto sample : request.input.audio.interleaved) {
            peak = std::max(peak, static_cast<double>(std::abs(sample)));
            energy += static_cast<double>(sample) * sample;
        }
        const auto rms = std::sqrt(energy / static_cast<double>(std::max<std::size_t>(request.input.audio.interleaved.size(), 1)));
        const auto value = request.parameters.choice("mode") == "rms" ? rms : peak;
        result.summary = "Level measured.";
        result.metrics.push_back({"level", "Level", "FS", value, 0});
        // Blocks of 160 frames whose RMS exceeds the threshold, merged into passages.
        const auto threshold = request.parameters.number("threshold") * peak / std::sqrt(2.0);
        const auto samples = request.input.audio.interleaved;
        std::optional<std::uint64_t> start;
        for (std::size_t block = 0; block * 160 <= samples.size(); ++block) {
            double sum = 0;
            const auto first = block * 160;
            const auto last = std::min(first + 160, samples.size());
            for (auto i = first; i < last; ++i) sum += static_cast<double>(samples[i]) * samples[i];
            const bool loud = last > first && std::sqrt(sum / static_cast<double>(last - first)) >= threshold;
            if (loud && !start) start = first;
            if (!loud && start) {
                result.events.push_back({"loud", "Loud passage", {request.input.first_frame + *start, request.input.first_frame + first},
                    request.band, std::nullopt, value, EventSeverity::notice, {}});
                start.reset();
            }
        }
        result.series.push_back({"envelope", "Envelope", "s", "FS", SeriesDisplay::line, {0, 1}, {peak, rms}, 0});
        return result;
    }

private:
    PluginDescriptor descriptor_;
};

class HalfGain final : public Plugin {
public:
    HalfGain() {
        descriptor_.id = "test.half";
        descriptor_.version = "1.0.0";
        descriptor_.kind = PluginKind::processor;
        descriptor_.label = "Half gain";
    }
    [[nodiscard]] const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }
    AudioBuffer process(const PluginRequest& request, PluginContext&) const override {
        AudioBuffer output{{request.input.audio.interleaved.begin(), request.input.audio.interleaved.end()}, request.input.audio.sample_rate, 1};
        for (auto& sample : output.interleaved) sample *= 0.5F;
        return output;
    }

private:
    PluginDescriptor descriptor_;
};

void write_wave(const fs::path& path, int rate, double seconds) {
    const auto frames = static_cast<std::uint32_t>(rate * seconds);
    std::ofstream file(path, std::ios::binary);
    const auto le = [&](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) file.put(static_cast<char>((value >> (8 * i)) & 0xff));
    };
    file.write("RIFF", 4);
    le(36 + frames * 2, 4);
    file.write("WAVEfmt ", 8);
    le(16, 4);
    le(1, 2);
    le(1, 2);
    le(static_cast<std::uint32_t>(rate), 4);
    le(static_cast<std::uint32_t>(rate * 2), 4);
    le(2, 2);
    le(16, 2);
    file.write("data", 4);
    le(frames * 2, 4);
    for (std::uint32_t i = 0; i < frames; ++i) {
        const auto t = static_cast<double>(i) / rate;
        const auto envelope = t > 1.0 && t < 2.0 ? 0.8 : 0.1;
        const auto value = envelope * std::sin(2 * std::numbers::pi * 440 * t);
        le(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(value * 32767))), 2);
    }
}

void check_parameters() {
    const LevelPlugin plugin;
    validate_descriptor(plugin.descriptor());
    const auto defaults = resolve_parameters(plugin.descriptor());
    require(defaults.number("threshold") == 0.5 && defaults.choice("mode") == "peak", "Defaults were not filled");
    PluginParameters given;
    given.values["mode"] = std::string("rms");
    require(resolve_parameters(plugin.descriptor(), given).choice("mode") == "rms", "Choice was not kept");
    given.values["mode"] = std::string("median");
    require_error(ErrorCode::invalid_argument, [&] { static_cast<void>(resolve_parameters(plugin.descriptor(), given)); }, "Unknown choice");
    given.values = {{"threshold", 2.0}};
    require_error(ErrorCode::invalid_argument, [&] { static_cast<void>(resolve_parameters(plugin.descriptor(), given)); }, "Out of range");
    given.values = {{"other", 1.0}};
    require_error(ErrorCode::invalid_argument, [&] { static_cast<void>(resolve_parameters(plugin.descriptor(), given)); }, "Unknown id");
    PluginRegistry registry;
    registry.add(std::make_shared<LevelPlugin>());
    require_error(ErrorCode::invalid_argument, [&] { registry.add(std::make_shared<LevelPlugin>()); }, "Duplicate plugin");
    auto broken = std::make_shared<LevelPlugin>();
    PluginDescriptor invalid = broken->descriptor();
    invalid.id = "Bad Id";
    require_error(ErrorCode::invalid_argument, [&] { validate_descriptor(invalid); }, "Invalid id");
}

void check_case(const fs::path& directory, const fs::path& library) {
    fs::create_directories(directory);
    for (const auto* name : {"evidence.wav", "isolated.wav", "isolated-external.wav"}) fs::remove(directory / name);
    write_wave(directory / "evidence.wav", 16000, 3);
    auto source = register_source(directory / "evidence.wav");
    source.path = "evidence.wav";
    CaseDocument document;
    document.title = "Plugins";
    document.sources.push_back(source);
    PluginRegistry registry;
    registry.add(std::make_shared<LevelPlugin>());
    registry.add(std::make_shared<HalfGain>());
    const AnalysisSlice slice{source.sha256, source.media.audio_tracks.at(0).stream_index, {8000, 40000}, {}};
    PluginRun run{"test.level", {}, FrequencyBand{100, 2000}, {}, {}};
    run.parameters.values["mode"] = std::string("peak");
    const auto record = record_case_plugin_analysis(document, directory, registry, slice, run, "level-1");
    require(record.plugin_version == "1.0.0" && !record.plugin_sha256 && record.parameters.values.size() == 2, "Plugin record incomplete");
    require(record.result.events.size() == 1 && record.result.events[0].frames.begin >= 15900
        && record.result.events[0].frames.begin <= 16100, "Event frames are not absolute");
    document.plugin_analyses.push_back(record);

    const std::vector<PluginRun> chain{{"test.half", {}, {}, {}, {}}};
    document.processed_excerpts.push_back(record_case_processed_excerpt(document, directory, registry, slice, chain, "isolated.wav", "iso-1"));
    require(fs::exists(directory / "isolated.wav"), "Processed excerpt not written");
    require_error(ErrorCode::integrity, [&] {
        static_cast<void>(record_case_processed_excerpt(document, directory, registry, slice, chain, "isolated.wav", "iso-2"));
    }, "Existing excerpt overwritten");

    const auto text = serialize_case(document);
    require(text.find("\"schema_version\": 17") != std::string::npos, "Schema 17 not selected");
    const auto parsed = parse_case(text);
    require(parsed.plugin_analyses.size() == 1 && parsed.plugin_analyses[0].result == record.result
        && parsed.plugin_analyses[0].parameters == record.parameters && parsed.processed_excerpts.size() == 1
        && parsed.processed_excerpts[0].chain.size() == 1, "Schema 17 round trip changed the records");
    const auto html = render_html_report(parsed);
    require(html.find("Plugin analyses") != std::string::npos && html.find("Processed excerpts") != std::string::npos
        && html.find("Loud passage") != std::string::npos, "Report misses plugin sections");

    auto replay = replay_case(parsed, directory, nullptr, &registry);
    require(replay.matches_recorded, "Plugin replay did not match");
    const auto unavailable = replay_case(parsed, directory, nullptr, nullptr);
    require(!unavailable.matches_recorded && std::ranges::any_of(unavailable.analyses, [](const CaseAnalysisReplay& item) {
        return item.id == "level-1" && item.status == CaseReplayStatus::unavailable;
    }), "Replay without plugins must be unavailable");
    PluginRegistry upgraded;
    upgraded.add(std::make_shared<LevelPlugin>("2.0.0"));
    upgraded.add(std::make_shared<HalfGain>());
    const auto other = replay_case(parsed, directory, nullptr, &upgraded);
    require(std::ranges::any_of(other.analyses, [](const CaseAnalysisReplay& item) {
        return item.id == "level-1" && item.status == CaseReplayStatus::unavailable;
    }), "A different plugin version must not replay");
    auto tampered = parsed;
    tampered.plugin_analyses[0].result.metrics[0].value *= 1.01;
    const auto mismatch = replay_case(tampered, directory, nullptr, &registry);
    require(std::ranges::any_of(mismatch.analyses, [](const CaseAnalysisReplay& item) {
        return item.id == "level-1" && item.status == CaseReplayStatus::mismatch && !item.differences.empty();
    }), "A changed measurement must be reported");

    // External plugins through the C ABI.
    PluginRegistry external;
    external.load_library(library);
    require(external.entries().size() == 2 && !external.entries()[0].origin.builtin && external.entries()[0].origin.sha256.size() == 64,
        "External library not loaded");
    require_error(ErrorCode::invalid_argument, [&] { external.load_library(library); }, "Duplicate external plugins");
    PluginRun zero{"example.zero_crossings", {}, {}, {}, {}};
    zero.parameters.values["window_ms"] = 100.0;
    auto zero_record = record_case_plugin_analysis(document, directory, external, slice, zero, "zcr-1");
    const auto& rate = zero_record.result.metrics.at(0);
    require(rate.id == "mean_rate" && std::abs(rate.value - 880) < 20 && zero_record.plugin_sha256, "External analysis failed");
    require(!zero_record.result.series.empty() && std::abs(zero_record.result.series[0].x[0] - 0.5) < 1e-9, "External series lost");
    document.plugin_analyses.push_back(zero_record);
    PluginRun gain{"example.gain", {}, {}, {}, {}};
    gain.parameters.values["gain_db"] = -6.0;
    const std::vector<PluginRun> external_chain{gain};
    document.processed_excerpts.push_back(record_case_processed_excerpt(document, directory, external, slice, external_chain,
        "isolated-external.wav", "iso-ext"));
    PluginRegistry combined;
    combined.add(std::make_shared<LevelPlugin>());
    combined.add(std::make_shared<HalfGain>());
    combined.load_library(library);
    const auto all = replay_case(parse_case(serialize_case(document)), directory, nullptr, &combined);
    for (const auto& item : all.analyses) {
        require(item.status == CaseReplayStatus::matched, "Replay of " + item.id + " did not match: " + item.detail);
    }
    require(all.matches_recorded, "Combined replay did not match");
    const auto problems = PluginRegistry{}.load_directory(directory);
    require(problems.empty(), "A folder without libraries must load nothing");

    // Listening chain in memory.
    std::vector<float> samples(1000, 0.4F);
    PluginAudio input{{samples, 16000, 1}, 0, 1};
    PluginContext context;
    const std::vector<PluginRun> listening{{"test.half", {}, {}, {}, {}}, gain};
    const auto played = apply_processing(combined, input, listening, context);
    require(played.interleaved.size() == 1000 && std::abs(played.interleaved[10] - 0.2F * std::pow(10.0F, -0.3F)) < 1e-4F,
        "Processing chain result is wrong");
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 3) throw std::runtime_error("usage: cy_audio_lab_plugin_test <directory> <example plugin library>");
        check_parameters();
        check_case(argv[1], argv[2]);
        std::cout << "Plugin contract, case records, replay and external libraries verified\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
