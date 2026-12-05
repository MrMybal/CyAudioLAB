#include <cy_audio_lab_mcp/gateway.hpp>
#include <cymcp/insight.hpp>
#include "plugin_json.hpp"
#include <algorithm>

namespace cy::audio::mcp {
namespace {
using cymcp::Json;
using cymcp::CallContext;

Json object(Json properties = Json::object(), Json required = Json::array()) {
    return {{"type", "object"}, {"properties", std::move(properties)},
        {"required", std::move(required)}, {"additionalProperties", false}};
}
Json pair_schema(const char* type) {
    return {{"type", "array"}, {"items", {{"type", type}, {"minimum", 0}}}, {"minItems", 2}, {"maxItems", 2}};
}
Json selection_schema() {
    return object({{"source", {{"type", "string"}, {"minLength", 1}}},
        {"stream", {{"type", "integer"}, {"minimum", 0}, {"maximum", 2147483647}}}, {"frames", pair_schema("integer")},
        {"channel", object({{"mode", {{"type", "string"}, {"enum", {"single", "average", "difference"}}}},
            {"index", {{"type", "integer"}, {"minimum", 0}, {"maximum", 2147483647}}},
            {"other", {{"type", "integer"}, {"minimum", 0}, {"maximum", 2147483647}}}})}}, {"source"});
}
Selection selection(const Json& args) {
    Selection result;
    result.channel.mode = ChannelMode::average;
    if (args.contains("frames")) {
        result.frames = detail::frames_from(args.at("frames"));
        if (result.frames->begin >= result.frames->end)
            throw cymcp::Error("InvalidArgument", "Frame range must be nonempty");
    }
    if (args.contains("channel")) {
        const auto& channel = args.at("channel");
        const auto mode = channel.value("mode", "average");
        result.channel.mode = mode == "single" ? ChannelMode::single :
            mode == "difference" ? ChannelMode::difference : ChannelMode::average;
        result.channel.channel = channel.value("index", 0);
        result.channel.other_channel = channel.value("other", 1);
    }
    return result;
}
struct State {
    Sources sources;
    AudioOptions options;
    // Plugins may carry mutable implementations; serialize their invocations,
    // including across different Code Mode VMs and MCP worker requests.
    std::mutex plugin_mutex;
    const std::filesystem::path& file(const Json& args) const {
        const auto found = sources.find(args.at("source").get<std::string>());
        if (found == sources.end()) throw cymcp::Error("NotFound", "Source is not registered by the host");
        return found->second;
    }
};
struct Input {
    AudioBuffer audio;
    std::uint64_t first_frame{};
    int source_channels{};
    PluginAudio view() const { return {audio.view(), first_frame, source_channels}; }
};
Input read_audio(const State& state, const Json& args, const CallContext& context,
    bool multichannel = false, bool whole_track = false) {
    auto chosen = selection(args);
    if (whole_track) chosen.frames.reset();
    Input result;
    result.first_frame = chosen.frames ? chosen.frames->begin : 0;
    DecodeOptions decode_options;
    if (args.contains("stream")) decode_options.stream_index = args.at("stream").get<int>();
    if (chosen.frames) decode_options.max_frames = chosen.frames->end;
    const auto decoded = decode_blocks(state.file(args), [&](const AudioBlock& block) {
        context.cancellation.check();
        const auto begin = std::max(block.first_frame, result.first_frame);
        const auto end = std::min(block.first_frame + block.audio.frame_count(),
            chosen.frames ? chosen.frames->end : std::numeric_limits<std::uint64_t>::max());
        if (begin >= end) return true;
        const auto channels = multichannel ? block.audio.channels : 1;
        const auto frames = end - begin;
        if (frames > (state.options.max_decoded_samples - result.audio.interleaved.size()) /
                static_cast<std::size_t>(channels))
            throw cymcp::Error("ResourceLimit", "Audio selection exceeds the host sample limit");
        if (multichannel) {
            const auto part = block.audio.interleaved.subspan(
                static_cast<std::size_t>(begin - block.first_frame) * channels,
                static_cast<std::size_t>(frames) * channels);
            result.audio.interleaved.insert(result.audio.interleaved.end(), part.begin(), part.end());
        } else {
            Selection local{{FrameRange{begin - block.first_frame, end - block.first_frame}}, chosen.channel};
            const auto mono = select_audio(block.audio, local);
            result.audio.interleaved.insert(result.audio.interleaved.end(), mono.interleaved.begin(), mono.interleaved.end());
        }
        return true;
    }, decode_options);
    context.cancellation.check();
    result.source_channels = decoded.track.channels;
    result.audio.sample_rate = decoded.track.sample_rate;
    result.audio.channels = multichannel ? decoded.track.channels : 1;
    if (result.audio.interleaved.empty() || (chosen.frames && decoded.frames_decoded < chosen.frames->end))
        throw cymcp::Error("InvalidArgument", "Audio selection is empty or extends past the track");
    return result;
}
class Context final : public PluginContext {
    const CallContext& context_;
public:
    explicit Context(const CallContext& context) : context_(context) {}
    bool cancelled() const override {
        return context_.cancellation.cancelled() || cymcp::Clock::now() >= context_.cancellation.deadline;
    }
    void progress(double) override { context_.cancellation.check(); }
};
using Handler = std::function<Json(const Json&, const CallContext&)>;
void add(cymcp::Registry& registry, std::string name, std::string description, Json schema, Handler handler) {
    cymcp::Operation op;
    op.name = std::move(name);
    op.description = std::move(description);
    op.input_schema = std::move(schema);
    // These operations return data only: processing never writes an evidence file.
    op.read_only = true;
    op.handler = [handler = std::move(handler)](const Json& args, const CallContext& context) {
        CYMCP_INSIGHT_SCOPE("CyAudioLab/Audio/Invoke");
        context.cancellation.check();
        OperationControl control;
        control.progress = [&](const OperationProgress&) { context.cancellation.check(); };
        try {
            auto result = with_operation_control(control, [&] { return handler(args, context); });
            context.cancellation.check();
            return result;
        } catch (const Error& error) {
            context.cancellation.check();
            throw cymcp::Error(error.code() == ErrorCode::cancelled ? "Cancelled" : "AudioError", error.what());
        }
    };
    registry.add(std::move(op));
}
Json plugin_schema(const PluginDescriptor& descriptor) {
    auto schema = selection_schema();
    auto parameters = object();
    for (const auto& p : descriptor.parameters) {
        Json field{{"description", p.label + ": " + p.help + (p.unit.empty() ? "" : " (" + p.unit + ")")}};
        if (p.kind == ParameterKind::choice) {
            field["type"] = "string";
            field["enum"] = Json::array();
            for (const auto& choice : p.choices) field["enum"].push_back(choice.id);
            field["default"] = p.default_choice;
        } else if (p.kind == ParameterKind::boolean) {
            field["type"] = "boolean";
            field["default"] = p.default_number != 0;
        } else {
            field["type"] = p.kind == ParameterKind::integer ? "integer" : "number";
            field["minimum"] = p.minimum;
            field["maximum"] = p.maximum;
            field["default"] = p.default_number;
        }
        parameters["properties"][p.id] = std::move(field);
    }
    schema["properties"]["parameters"] = std::move(parameters);
    if (descriptor.uses_band) schema["properties"]["band"] = pair_schema("number");
    if (descriptor.uses_regions) schema["properties"]["regions"] = {{"type", "array"}, {"minItems", 1},
        {"maxItems", 1024}, {"items", object({{"frames", pair_schema("integer")}, {"band", pair_schema("number")}}, {"frames", "band"})}};
    if (descriptor.reference != PluginReferenceKind::none) schema["properties"]["reference"] = selection_schema();
    if (descriptor.requires_band) schema["required"].push_back("band");
    if (descriptor.requires_regions) schema["required"].push_back("regions");
    if (descriptor.requires_reference) schema["required"].push_back("reference");
    return schema;
}
} // namespace

void register_audio_operations(cymcp::Registry& registry, Sources sources,
    const PluginRegistry& plugins, AudioOptions options) {
    if (!options.max_decoded_samples) throw cymcp::Error("InvalidArgument", "Sample limit must be positive");
    auto state = std::make_shared<State>();
    state->sources = std::move(sources);
    state->options = options;
    add(registry, "audio.sources", "List the host-selected audio source identifiers. Paths are private to the application.", object(),
        [state](const Json&, const CallContext&) {
            Json ids = Json::array();
            for (const auto& [id, file] : state->sources) { (void)file; ids.push_back(id); }
            return Json{{"sources", ids}};
        });
    add(registry, "audio.formats", "List every input container supported by the linked FFmpeg and its version.", object(),
        [](const Json&, const CallContext& context) {
            Json formats = Json::array();
            for (const auto& f : input_formats()) {
                context.cancellation.check();
                formats.push_back({{"names", f.names}, {"description", f.description}, {"extensions", f.extensions}});
            }
            return Json{{"ffmpeg_version", ffmpeg_version()}, {"formats", formats}};
        });
    add(registry, "audio.probe", "Inspect a registered source: container, tags, audio streams, sample rates and channels.",
        object({{"source", {{"type", "string"}}}}, {"source"}), [state](const Json& args, const CallContext&) {
            const auto media = probe(state->file(args));
            Json tracks = Json::array();
            for (const auto& t : media.audio_tracks) tracks.push_back({{"stream", t.stream_index}, {"codec", t.codec},
                {"sample_rate", t.sample_rate}, {"channels", t.channels}, {"channel_layout", t.channel_layout}, {"tags", t.tags}});
            Json result{{"container", media.container}, {"tags", media.tags}, {"audio_tracks", tracks}};
            if (media.duration_seconds) result["duration_seconds"] = *media.duration_seconds;
            if (media.bit_rate) result["bit_rate"] = *media.bit_rate;
            return result;
        });
    add(registry, "audio.measure", "Measure peak, RMS, DC offset and full-scale samples in a registered audio selection.", selection_schema(),
        [state](const Json& args, const CallContext& context) {
            const auto input = read_audio(*state, args, context);
            const auto stats = measure(input.audio.view());
            return Json{{"frames", stats.frames}, {"peak", stats.peak}, {"rms", stats.rms},
                {"dc_offset", stats.dc_offset}, {"full_scale_samples", stats.full_scale_samples}};
        });
    auto wave = selection_schema();
    wave["properties"]["max_points"] = {{"type", "integer"}, {"minimum", 1}, {"maximum", 100000}, {"default", 1200}};
    add(registry, "audio.waveform", "Compute min/max/RMS waveform points for an audio selection; frame offsets are absolute.", wave,
        [state](const Json& args, const CallContext& context) {
            const auto input = read_audio(*state, args, context);
            Json points = Json::array();
            for (const auto& p : waveform(input.audio.view(), args.value("max_points", std::size_t{1200})))
                points.push_back({{"frames", {p.frames.begin + input.first_frame, p.frames.end + input.first_frame}},
                    {"min", p.min}, {"max", p.max}, {"rms", p.rms}});
            return Json{{"points", points}};
        });
    add(registry, "audio.spectrum", "Compute the Hann amplitude spectrum of a registered audio selection (2048-frame window, 512-frame hop).", selection_schema(),
        [state](const Json& args, const CallContext& context) {
            const auto input = read_audio(*state, args, context);
            const auto s = spectrum(input.audio.view());
            return Json{{"bin_width_hz", s.bin_width_hz}, {"scale", "amplitude"}, {"bins", s.bins}};
        });
    add(registry, "audio.scan", "Scan for silence, full-scale samples, level jumps, spectral changes and persistent tones; findings need interpretation.", selection_schema(),
        [state](const Json& args, const CallContext& context) {
            const auto input = read_audio(*state, args, context);
            Json findings = Json::array();
            for (const auto& f : scan(input.audio.view())) {
                Json item{{"kind", static_cast<int>(f.kind)}, {"frames", {f.frames.begin + input.first_frame, f.frames.end + input.first_frame}},
                    {"measurement", f.measurement}, {"unit", f.unit()}};
                if (f.band) item["band"] = detail::band_json(*f.band);
                findings.push_back(std::move(item));
            }
            return Json{{"findings", findings}};
        });
    for (const auto& entry : plugins.entries()) {
        const auto plugin = entry.plugin;
        const auto& d = plugin->descriptor();
        const auto name = std::string(d.kind == PluginKind::analyzer ? "analysis." : "processing.") + d.id;
        std::string description = d.label + ". " + d.summary + " Category: " + d.category + ". Scope: " + detail::scope_name(d.scope) + ".";
        for (const auto& p : d.parameters) description += " " + p.label + ": " + p.help;
        add(registry, name, std::move(description), plugin_schema(d),
            [state, plugin](const Json& args, const CallContext& context) {
                std::unique_lock lock(state->plugin_mutex, std::defer_lock);
                // Cooperative wait; no uninterruptible mutex wait for a queued call.
                while (!lock.try_lock()) {
                    context.cancellation.check();
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                context.cancellation.check();
                const auto& descriptor = plugin->descriptor();
                PluginRequest request;
                request.parameters = resolve_parameters(descriptor,
                    detail::parameters_from(args.value("parameters", Json::object())));
                if (args.contains("band")) request.band = detail::band_from(args.at("band"));
                if (args.contains("regions")) request.regions = detail::regions_from(args.at("regions"));
                Input input;
                if (descriptor.scope == PluginScope::file) request.file = state->file(args);
                else input = read_audio(*state, args, context, descriptor.multichannel, descriptor.scope == PluginScope::whole_track);
                request.input = input.view();
                std::optional<Input> reference;
                if (args.contains("reference")) {
                    if (descriptor.reference == PluginReferenceKind::noise_sample &&
                        args.at("reference").at("source") != args.at("source"))
                        throw cymcp::Error("InvalidArgument", "Noise sample must belong to the same source");
                    reference = read_audio(*state, args.at("reference"), context);
                    request.reference = reference->view();
                }
                Context plugin_context(context);
                if (descriptor.kind == PluginKind::analyzer)
                    return detail::result_json(plugin->analyze(request, plugin_context));
                const auto output = plugin->process(request, plugin_context);
                return Json{{"sample_rate", output.sample_rate}, {"channels", output.channels},
                    {"first_frame", input.first_frame}, {"samples", output.interleaved}};
            });
    }
}
} // namespace cy::audio::mcp
