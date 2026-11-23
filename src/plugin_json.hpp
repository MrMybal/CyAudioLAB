#pragma once

// JSON form of the plugin types, shared by case manifests and the external plugin ABI.

#include <cy_audio_lab/plugin.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <limits>

namespace cy::audio::detail {

using PluginJson = nlohmann::json;

inline const char* plugin_kind_name(PluginKind kind) { return kind == PluginKind::processor ? "processor" : "analyzer"; }
inline const char* scope_name(PluginScope scope) {
    switch (scope) {
    case PluginScope::whole_track: return "whole_track";
    case PluginScope::file: return "file";
    case PluginScope::selection: break;
    }
    return "selection";
}
inline const char* parameter_kind_name(ParameterKind kind) {
    switch (kind) {
    case ParameterKind::integer: return "integer";
    case ParameterKind::boolean: return "boolean";
    case ParameterKind::choice: return "choice";
    case ParameterKind::number: break;
    }
    return "number";
}
inline const char* reference_kind_name(PluginReferenceKind kind) {
    switch (kind) {
    case PluginReferenceKind::recording: return "recording";
    case PluginReferenceKind::noise_sample: return "noise_sample";
    case PluginReferenceKind::none: break;
    }
    return "none";
}
inline const char* severity_name(EventSeverity severity) {
    switch (severity) {
    case EventSeverity::info: return "info";
    case EventSeverity::warning: return "warning";
    case EventSeverity::notice: break;
    }
    return "notice";
}
inline const char* display_name(SeriesDisplay display) {
    switch (display) {
    case SeriesDisplay::bars: return "bars";
    case SeriesDisplay::track: return "track";
    case SeriesDisplay::line: break;
    }
    return "line";
}

template<typename Enum>
Enum plugin_enum(const PluginJson& value, std::initializer_list<std::pair<const char*, Enum>> names) {
    const auto& text = value.get_ref<const std::string&>();
    for (const auto& [name, item] : names) {
        if (text == name) return item;
    }
    throw Error(ErrorCode::format, "Unknown plugin value: " + text);
}

inline std::string plugin_text(const PluginJson& object, const char* key) {
    const auto entry = object.find(key);
    if (entry == object.end() || entry->is_null()) return {};
    return entry->get<std::string>();
}

inline double plugin_number(const PluginJson& value) {
    if (value.is_null()) return std::numeric_limits<double>::quiet_NaN();
    if (!value.is_number()) throw Error(ErrorCode::format, "Expected a number in plugin data");
    return value.get<double>();
}

inline PluginJson plugin_number_json(double value) {
    return std::isfinite(value) ? PluginJson(value) : PluginJson(nullptr);
}

inline std::uint64_t plugin_natural(const PluginJson& value) {
    if (value.is_number_unsigned()) return value.get<std::uint64_t>();
    if (value.is_number_integer() && value.get<std::int64_t>() >= 0) return value.get<std::uint64_t>();
    throw Error(ErrorCode::format, "Expected a nonnegative integer in plugin data");
}

inline PluginJson frames_json(const FrameRange& frames) { return {frames.begin, frames.end}; }
inline FrameRange frames_from(const PluginJson& value) {
    if (!value.is_array() || value.size() != 2) throw Error(ErrorCode::format, "Invalid frame range in plugin data");
    return {plugin_natural(value[0]), plugin_natural(value[1])};
}
inline PluginJson band_json(const FrequencyBand& band) { return {band.low_hz, band.high_hz}; }
inline FrequencyBand band_from(const PluginJson& value) {
    if (!value.is_array() || value.size() != 2) throw Error(ErrorCode::format, "Invalid band in plugin data");
    return {plugin_number(value[0]), plugin_number(value[1])};
}

inline PluginJson descriptor_json(const PluginDescriptor& descriptor) {
    PluginJson parameters = PluginJson::array();
    for (const auto& parameter : descriptor.parameters) {
        PluginJson item{{"id", parameter.id}, {"label", parameter.label}, {"unit", parameter.unit}, {"help", parameter.help},
            {"kind", parameter_kind_name(parameter.kind)}};
        if (parameter.kind == ParameterKind::choice) {
            PluginJson choices = PluginJson::array();
            for (const auto& option : parameter.choices) choices.push_back({{"id", option.id}, {"label", option.label}});
            item["choices"] = std::move(choices);
            item["default"] = parameter.default_choice;
        } else {
            item["minimum"] = parameter.minimum;
            item["maximum"] = parameter.maximum;
            item["default"] = parameter.default_number;
        }
        parameters.push_back(std::move(item));
    }
    return {{"id", descriptor.id}, {"version", descriptor.version}, {"kind", plugin_kind_name(descriptor.kind)},
        {"label", descriptor.label}, {"category", descriptor.category}, {"summary", descriptor.summary},
        {"icon", descriptor.icon}, {"publisher", descriptor.publisher}, {"scope", scope_name(descriptor.scope)},
        {"multichannel", descriptor.multichannel}, {"uses_band", descriptor.uses_band},
        {"requires_band", descriptor.requires_band}, {"uses_regions", descriptor.uses_regions},
        {"requires_regions", descriptor.requires_regions}, {"reference", reference_kind_name(descriptor.reference)},
        {"requires_reference", descriptor.requires_reference}, {"reference_label", descriptor.reference_label},
        {"parameters", std::move(parameters)}};
}

inline bool plugin_flag(const PluginJson& object, const char* key) {
    const auto entry = object.find(key);
    return entry != object.end() && entry->is_boolean() && entry->get<bool>();
}

inline PluginDescriptor descriptor_from(const PluginJson& json) {
    PluginDescriptor descriptor;
    descriptor.id = json.at("id").get<std::string>();
    descriptor.version = json.at("version").get<std::string>();
    descriptor.kind = plugin_enum<PluginKind>(json.at("kind"), {{"analyzer", PluginKind::analyzer}, {"processor", PluginKind::processor}});
    descriptor.label = plugin_text(json, "label");
    descriptor.category = plugin_text(json, "category");
    descriptor.summary = plugin_text(json, "summary");
    descriptor.icon = plugin_text(json, "icon");
    descriptor.publisher = plugin_text(json, "publisher");
    if (json.contains("scope")) {
        descriptor.scope = plugin_enum<PluginScope>(json.at("scope"), {{"selection", PluginScope::selection},
            {"whole_track", PluginScope::whole_track}, {"file", PluginScope::file}});
    }
    descriptor.multichannel = plugin_flag(json, "multichannel");
    descriptor.uses_band = plugin_flag(json, "uses_band");
    descriptor.requires_band = plugin_flag(json, "requires_band");
    descriptor.uses_regions = plugin_flag(json, "uses_regions");
    descriptor.requires_regions = plugin_flag(json, "requires_regions");
    if (json.contains("reference")) {
        descriptor.reference = plugin_enum<PluginReferenceKind>(json.at("reference"), {{"none", PluginReferenceKind::none},
            {"recording", PluginReferenceKind::recording}, {"noise_sample", PluginReferenceKind::noise_sample}});
    }
    descriptor.requires_reference = plugin_flag(json, "requires_reference");
    descriptor.reference_label = plugin_text(json, "reference_label");
    if (const auto parameters = json.find("parameters"); parameters != json.end()) {
        for (const auto& item : *parameters) {
            PluginParameter parameter;
            parameter.id = item.at("id").get<std::string>();
            parameter.label = plugin_text(item, "label");
            parameter.unit = plugin_text(item, "unit");
            parameter.help = plugin_text(item, "help");
            parameter.kind = plugin_enum<ParameterKind>(item.at("kind"), {{"number", ParameterKind::number},
                {"integer", ParameterKind::integer}, {"boolean", ParameterKind::boolean}, {"choice", ParameterKind::choice}});
            if (parameter.kind == ParameterKind::choice) {
                for (const auto& option : item.at("choices")) {
                    parameter.choices.push_back({option.at("id").get<std::string>(), plugin_text(option, "label")});
                }
                parameter.default_choice = item.at("default").get<std::string>();
            } else {
                parameter.minimum = plugin_number(item.at("minimum"));
                parameter.maximum = plugin_number(item.at("maximum"));
                const auto& value = item.at("default");
                parameter.default_number = value.is_boolean() ? (value.get<bool>() ? 1.0 : 0.0) : plugin_number(value);
            }
            descriptor.parameters.push_back(std::move(parameter));
        }
    }
    return descriptor;
}

inline PluginJson parameters_json(const PluginParameters& parameters) {
    PluginJson object = PluginJson::object();
    for (const auto& [id, value] : parameters.values) {
        std::visit([&](const auto& item) { object[id] = item; }, value);
    }
    return object;
}

inline PluginParameters parameters_from(const PluginJson& json) {
    if (!json.is_object()) throw Error(ErrorCode::format, "Plugin parameters must be an object");
    PluginParameters parameters;
    for (const auto& [id, value] : json.items()) {
        if (value.is_boolean()) parameters.values.emplace(id, value.get<bool>());
        else if (value.is_string()) parameters.values.emplace(id, value.get<std::string>());
        else if (value.is_number()) parameters.values.emplace(id, value.get<double>());
        else throw Error(ErrorCode::format, "Invalid plugin parameter value");
    }
    return parameters;
}

inline PluginJson regions_json(std::span<const TimeFrequencyRegion> regions) {
    PluginJson array = PluginJson::array();
    for (const auto& region : regions) array.push_back({{"frames", frames_json(region.frames)}, {"band", band_json(region.band)}});
    return array;
}

inline std::vector<TimeFrequencyRegion> regions_from(const PluginJson& json) {
    std::vector<TimeFrequencyRegion> regions;
    for (const auto& item : json) regions.push_back({frames_from(item.at("frames")), band_from(item.at("band"))});
    return regions;
}

inline PluginJson result_json(const PluginResult& result) {
    PluginJson metrics = PluginJson::array();
    for (const auto& metric : result.metrics) {
        metrics.push_back({{"id", metric.id}, {"label", metric.label}, {"unit", metric.unit},
            {"value", plugin_number_json(metric.value)}, {"tolerance", metric.tolerance}});
    }
    PluginJson events = PluginJson::array();
    for (const auto& event : result.events) {
        PluginJson item{{"kind", event.kind}, {"label", event.label}, {"frames", frames_json(event.frames)},
            {"score", plugin_number_json(event.score)}, {"severity", severity_name(event.severity)}, {"detail", event.detail}};
        if (event.band) item["band"] = band_json(*event.band);
        if (event.related) item["related"] = frames_json(*event.related);
        events.push_back(std::move(item));
    }
    PluginJson series = PluginJson::array();
    for (const auto& item : result.series) {
        PluginJson x = PluginJson::array();
        PluginJson y = PluginJson::array();
        for (const auto value : item.x) x.push_back(plugin_number_json(value));
        for (const auto value : item.y) y.push_back(plugin_number_json(value));
        series.push_back({{"id", item.id}, {"label", item.label}, {"x_unit", item.x_unit}, {"y_unit", item.y_unit},
            {"display", display_name(item.display)}, {"x", std::move(x)}, {"y", std::move(y)}, {"tolerance", item.tolerance}});
    }
    PluginJson tables = PluginJson::array();
    for (const auto& table : result.tables) {
        tables.push_back({{"id", table.id}, {"label", table.label}, {"columns", table.columns}, {"rows", table.rows}});
    }
    return {{"summary", result.summary}, {"metrics", std::move(metrics)}, {"events", std::move(events)},
        {"series", std::move(series)}, {"tables", std::move(tables)}, {"notes", result.notes},
        {"event_frame_tolerance", result.event_frame_tolerance}};
}

inline PluginResult result_from(const PluginJson& json) {
    PluginResult result;
    result.summary = plugin_text(json, "summary");
    if (const auto entry = json.find("metrics"); entry != json.end()) {
        for (const auto& item : *entry) {
            result.metrics.push_back({item.at("id").get<std::string>(), plugin_text(item, "label"), plugin_text(item, "unit"),
                plugin_number(item.at("value")), item.contains("tolerance") ? plugin_number(item.at("tolerance")) : 0.0});
        }
    }
    if (const auto entry = json.find("events"); entry != json.end()) {
        for (const auto& item : *entry) {
            PluginEvent event;
            event.kind = item.at("kind").get<std::string>();
            event.label = plugin_text(item, "label");
            event.frames = frames_from(item.at("frames"));
            if (item.contains("band") && !item.at("band").is_null()) event.band = band_from(item.at("band"));
            if (item.contains("related") && !item.at("related").is_null()) event.related = frames_from(item.at("related"));
            event.score = item.contains("score") ? plugin_number(item.at("score")) : 0.0;
            if (item.contains("severity")) {
                event.severity = plugin_enum<EventSeverity>(item.at("severity"), {{"info", EventSeverity::info},
                    {"notice", EventSeverity::notice}, {"warning", EventSeverity::warning}});
            }
            event.detail = plugin_text(item, "detail");
            result.events.push_back(std::move(event));
        }
    }
    if (const auto entry = json.find("series"); entry != json.end()) {
        for (const auto& item : *entry) {
            PluginSeries series;
            series.id = item.at("id").get<std::string>();
            series.label = plugin_text(item, "label");
            series.x_unit = plugin_text(item, "x_unit");
            series.y_unit = plugin_text(item, "y_unit");
            if (item.contains("display")) {
                series.display = plugin_enum<SeriesDisplay>(item.at("display"), {{"line", SeriesDisplay::line},
                    {"bars", SeriesDisplay::bars}, {"track", SeriesDisplay::track}});
            }
            for (const auto& value : item.at("x")) series.x.push_back(plugin_number(value));
            for (const auto& value : item.at("y")) series.y.push_back(plugin_number(value));
            if (series.x.size() != series.y.size()) throw Error(ErrorCode::format, "Plugin series axes differ in length");
            series.tolerance = item.contains("tolerance") ? plugin_number(item.at("tolerance")) : 0.0;
            result.series.push_back(std::move(series));
        }
    }
    if (const auto entry = json.find("tables"); entry != json.end()) {
        for (const auto& item : *entry) {
            PluginTable table;
            table.id = item.at("id").get<std::string>();
            table.label = plugin_text(item, "label");
            table.columns = item.at("columns").get<std::vector<std::string>>();
            table.rows = item.at("rows").get<std::vector<std::vector<std::string>>>();
            result.tables.push_back(std::move(table));
        }
    }
    if (const auto entry = json.find("notes"); entry != json.end()) result.notes = entry->get<std::vector<std::string>>();
    if (const auto entry = json.find("event_frame_tolerance"); entry != json.end()) result.event_frame_tolerance = plugin_natural(*entry);
    return result;
}

} // namespace cy::audio::detail
