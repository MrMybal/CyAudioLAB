#include <cy_audio_lab/evidence.hpp>
#include <cy_audio_lab/plugin.hpp>
#include <cy_audio_lab/plugin_abi.h>

#include "plugin_json.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace cy::audio {
namespace {

using Json = detail::PluginJson;

bool valid_identifier(std::string_view id) {
    if (id.empty() || id.size() > 96) return false;
    return std::ranges::all_of(id, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    });
}

const PluginParameter* find_parameter(const PluginDescriptor& descriptor, std::string_view id) {
    const auto parameter = std::ranges::find(descriptor.parameters, id, &PluginParameter::id);
    return parameter == descriptor.parameters.end() ? nullptr : &*parameter;
}

class Library {
public:
    explicit Library(const std::filesystem::path& file) {
#ifdef _WIN32
        // LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR resolves the plugin's own dependencies next to it; it needs an absolute path.
        const auto absolute = std::filesystem::absolute(file).lexically_normal();
        handle_ = LoadLibraryExW(absolute.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!handle_) throw Error(ErrorCode::io, "Cannot load plugin library (error " + std::to_string(GetLastError()) + ")");
#else
        handle_ = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle_) throw Error(ErrorCode::io, std::string("Cannot load plugin library: ") + dlerror());
#endif
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    ~Library() {
#ifdef _WIN32
        if (handle_) FreeLibrary(static_cast<HMODULE>(handle_));
#else
        if (handle_) dlclose(handle_);
#endif
    }
    [[nodiscard]] void* symbol(const char* name) const {
#ifdef _WIN32
        return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle_), name));
#else
        return dlsym(handle_, name);
#endif
    }

private:
#ifdef _WIN32
    void* handle_{};
#else
    void* handle_{};
#endif
};

struct HostBridge {
    PluginContext* context;
    static int cancelled(void* self) { return static_cast<HostBridge*>(self)->context->cancelled() ? 1 : 0; }
    static void progress(void* self, double fraction) { static_cast<HostBridge*>(self)->context->progress(fraction); }
};

class ExternalPlugin final : public Plugin {
public:
    ExternalPlugin(std::shared_ptr<Library> library, const cyal_plugin* plugin, PluginDescriptor descriptor)
        : library_(std::move(library)), plugin_(plugin), descriptor_(std::move(descriptor)) {}

    [[nodiscard]] const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }

    PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        if (!plugin_->analyze) throw Error(ErrorCode::unsupported, "The plugin does not analyse audio");
        const auto text = request_json(request);
        const auto input = audio(request.input);
        const auto reference = request.reference ? std::optional{audio(*request.reference)} : std::nullopt;
        HostBridge bridge{&context};
        const cyal_host host{&bridge, &HostBridge::cancelled, &HostBridge::progress};
        const auto output = take(plugin_->analyze(text.c_str(), &input, reference ? &*reference : nullptr, &host));
        context.check();
        try {
            const auto json = Json::parse(output);
            if (json.contains("error")) throw Error(ErrorCode::format, "Plugin error: " + json.at("error").get<std::string>());
            return detail::result_from(json);
        } catch (const Json::exception& error) {
            throw Error(ErrorCode::format, std::string("Invalid plugin result: ") + error.what());
        }
    }

    AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        if (!plugin_->process) throw Error(ErrorCode::unsupported, "The plugin does not process audio");
        const auto text = request_json(request);
        const auto input = audio(request.input);
        const auto reference = request.reference ? std::optional{audio(*request.reference)} : std::nullopt;
        AudioBuffer result{std::vector<float>(request.input.audio.frame_count()), request.input.audio.sample_rate, 1};
        HostBridge bridge{&context};
        const cyal_host host{&bridge, &HostBridge::cancelled, &HostBridge::progress};
        auto* error = plugin_->process(text.c_str(), &input, reference ? &*reference : nullptr, result.interleaved.data(), &host);
        if (error) throw Error(ErrorCode::format, "Plugin error: " + take(error));
        context.check();
        return result;
    }

private:
    static cyal_audio audio(const PluginAudio& value) {
        return {value.audio.interleaved.data(), value.audio.frame_count(), value.audio.channels, value.audio.sample_rate};
    }

    static std::string request_json(const PluginRequest& request) {
        Json json{{"parameters", detail::parameters_json(request.parameters)}, {"regions", detail::regions_json(request.regions)},
            {"first_frame", request.input.first_frame}, {"source_channels", request.input.source_channels},
            {"file", std::string(reinterpret_cast<const char*>(request.file.u8string().c_str()))}};
        json["band"] = request.band ? detail::band_json(*request.band) : Json(nullptr);
        json["reference_first_frame"] = request.reference ? Json(request.reference->first_frame) : Json(nullptr);
        return json.dump();
    }

    std::string take(char* text) const {
        if (!text) return "{}";
        std::string value(text);
        if (plugin_->release) plugin_->release(text);
        return value;
    }

    std::shared_ptr<Library> library_;
    const cyal_plugin* plugin_;
    PluginDescriptor descriptor_;
};

bool is_library(const std::filesystem::path& path) {
    auto extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#ifdef _WIN32
    return extension == ".dll";
#elif defined(__APPLE__)
    return extension == ".dylib" || extension == ".so";
#else
    return extension == ".so";
#endif
}

} // namespace

double PluginParameters::number(std::string_view id) const {
    const auto value = values.find(std::string(id));
    if (value == values.end()) throw Error(ErrorCode::invalid_argument, "Missing plugin parameter: " + std::string(id));
    if (const auto* number = std::get_if<double>(&value->second)) return *number;
    if (const auto* flag = std::get_if<bool>(&value->second)) return *flag ? 1.0 : 0.0;
    throw Error(ErrorCode::invalid_argument, "Plugin parameter is not a number: " + std::string(id));
}

bool PluginParameters::flag(std::string_view id) const {
    const auto value = values.find(std::string(id));
    if (value == values.end()) throw Error(ErrorCode::invalid_argument, "Missing plugin parameter: " + std::string(id));
    if (const auto* flag = std::get_if<bool>(&value->second)) return *flag;
    if (const auto* number = std::get_if<double>(&value->second)) return *number != 0;
    throw Error(ErrorCode::invalid_argument, "Plugin parameter is not a switch: " + std::string(id));
}

const std::string& PluginParameters::choice(std::string_view id) const {
    const auto value = values.find(std::string(id));
    if (value == values.end()) throw Error(ErrorCode::invalid_argument, "Missing plugin parameter: " + std::string(id));
    if (const auto* text = std::get_if<std::string>(&value->second)) return *text;
    throw Error(ErrorCode::invalid_argument, "Plugin parameter is not a choice: " + std::string(id));
}

void PluginContext::check() const {
    if (cancelled()) throw Error(ErrorCode::cancelled, "Operation cancelled");
}

PluginResult Plugin::analyze(const PluginRequest&, PluginContext&) const {
    throw Error(ErrorCode::unsupported, "This plugin does not analyse audio");
}

AudioBuffer Plugin::process(const PluginRequest&, PluginContext&) const {
    throw Error(ErrorCode::unsupported, "This plugin does not process audio");
}

void validate_descriptor(const PluginDescriptor& descriptor) {
    const auto invalid = [&](const std::string& message) {
        throw Error(ErrorCode::invalid_argument, "Invalid plugin descriptor " + descriptor.id + ": " + message);
    };
    if (!valid_identifier(descriptor.id)) invalid("identifier must use lowercase letters, digits, '.', '_' or '-'");
    if (descriptor.version.empty()) invalid("missing version");
    if (descriptor.label.empty()) invalid("missing label");
    if (descriptor.requires_band && !descriptor.uses_band) invalid("requires a band it does not use");
    if (descriptor.requires_regions && !descriptor.uses_regions) invalid("requires regions it does not use");
    if (descriptor.requires_reference && descriptor.reference == PluginReferenceKind::none) invalid("requires a missing reference");
    if (descriptor.kind == PluginKind::processor && descriptor.scope != PluginScope::selection) invalid("processors read the selection");
    std::set<std::string_view> ids;
    for (const auto& parameter : descriptor.parameters) {
        if (!valid_identifier(parameter.id) || !ids.insert(parameter.id).second) invalid("invalid or duplicate parameter " + parameter.id);
        if (parameter.label.empty()) invalid("parameter without label " + parameter.id);
        if (parameter.kind == ParameterKind::choice) {
            std::set<std::string_view> choices;
            for (const auto& option : parameter.choices) {
                if (!valid_identifier(option.id) || !choices.insert(option.id).second) invalid("invalid choice in " + parameter.id);
            }
            if (!choices.contains(parameter.default_choice)) invalid("default choice missing in " + parameter.id);
            continue;
        }
        if (!std::isfinite(parameter.minimum) || !std::isfinite(parameter.maximum) || parameter.minimum > parameter.maximum
            || !(parameter.default_number >= parameter.minimum && parameter.default_number <= parameter.maximum)) {
            invalid("invalid range or default in " + parameter.id);
        }
        if (parameter.kind == ParameterKind::integer && std::floor(parameter.default_number) != parameter.default_number) {
            invalid("integer default in " + parameter.id);
        }
    }
}

PluginParameters resolve_parameters(const PluginDescriptor& descriptor, const PluginParameters& given) {
    for (const auto& [id, value] : given.values) {
        static_cast<void>(value);
        if (!find_parameter(descriptor, id)) throw Error(ErrorCode::invalid_argument, "Unknown parameter " + id + " for " + descriptor.id);
    }
    PluginParameters result;
    for (const auto& parameter : descriptor.parameters) {
        const auto entry = given.values.find(parameter.id);
        const auto wrong = [&] { throw Error(ErrorCode::invalid_argument, "Invalid value for " + parameter.id + " of " + descriptor.id); };
        switch (parameter.kind) {
        case ParameterKind::choice: {
            auto value = parameter.default_choice;
            if (entry != given.values.end()) {
                const auto* text = std::get_if<std::string>(&entry->second);
                if (!text || std::ranges::find(parameter.choices, *text, &PluginChoice::id) == parameter.choices.end()) wrong();
                value = *text;
            }
            result.values.emplace(parameter.id, value);
            break;
        }
        case ParameterKind::boolean: {
            bool value = parameter.default_number != 0;
            if (entry != given.values.end()) {
                if (const auto* flag = std::get_if<bool>(&entry->second)) value = *flag;
                else if (const auto* number = std::get_if<double>(&entry->second); number && (*number == 0 || *number == 1)) value = *number != 0;
                else wrong();
            }
            result.values.emplace(parameter.id, value);
            break;
        }
        case ParameterKind::number:
        case ParameterKind::integer: {
            double value = parameter.default_number;
            if (entry != given.values.end()) {
                const auto* number = std::get_if<double>(&entry->second);
                if (!number || !std::isfinite(*number) || *number < parameter.minimum || *number > parameter.maximum) wrong();
                if (parameter.kind == ParameterKind::integer && std::floor(*number) != *number) wrong();
                value = *number;
            }
            result.values.emplace(parameter.id, value);
            break;
        }
        }
    }
    return result;
}

struct PluginRegistry::State {
    std::vector<PluginEntry> entries;
    std::vector<std::shared_ptr<Library>> libraries;
};

PluginRegistry::PluginRegistry() : state_(std::make_shared<State>()) {}

void PluginRegistry::add(std::shared_ptr<const Plugin> plugin, PluginOrigin origin) {
    if (!plugin) throw Error(ErrorCode::invalid_argument, "Null plugin");
    const auto& descriptor = plugin->descriptor();
    validate_descriptor(descriptor);
    if (find(descriptor.id)) throw Error(ErrorCode::invalid_argument, "Plugin already registered: " + descriptor.id);
    state_->entries.push_back({std::move(plugin), std::move(origin)});
}

const PluginEntry* PluginRegistry::find(std::string_view id) const noexcept {
    const auto entry = std::ranges::find_if(state_->entries, [&](const PluginEntry& item) { return item.plugin->descriptor().id == id; });
    return entry == state_->entries.end() ? nullptr : &*entry;
}

std::span<const PluginEntry> PluginRegistry::entries() const noexcept {
    return state_->entries;
}

void PluginRegistry::load_library(const std::filesystem::path& file) {
    const auto digest = sha256(file);
    auto library = std::make_shared<Library>(file);
    const auto entry = reinterpret_cast<cyal_plugin_entry_fn>(library->symbol("cyal_plugin_entry"));
    if (!entry) throw Error(ErrorCode::unsupported, "The library does not export cyal_plugin_entry");
    std::vector<std::shared_ptr<const Plugin>> plugins;
    for (std::uint32_t index = 0; index < 256; ++index) {
        const auto* plugin = entry(index);
        if (!plugin) break;
        if (plugin->abi_version != CYAL_PLUGIN_ABI_VERSION) throw Error(ErrorCode::unsupported, "Unsupported plugin ABI version");
        if (!plugin->descriptor_json) throw Error(ErrorCode::format, "Plugin without descriptor");
        PluginDescriptor descriptor;
        try {
            descriptor = detail::descriptor_from(Json::parse(plugin->descriptor_json));
        } catch (const Json::exception& error) {
            throw Error(ErrorCode::format, std::string("Invalid plugin descriptor: ") + error.what());
        }
        validate_descriptor(descriptor);
        if (find(descriptor.id)) throw Error(ErrorCode::invalid_argument, "Plugin already registered: " + descriptor.id);
        plugins.push_back(std::make_shared<ExternalPlugin>(library, plugin, std::move(descriptor)));
    }
    if (plugins.empty()) throw Error(ErrorCode::format, "The library declares no plugin");
    for (auto& plugin : plugins) state_->entries.push_back({std::move(plugin), {false, file, digest}});
    state_->libraries.push_back(std::move(library));
}

std::vector<PluginLoadProblem> PluginRegistry::load_directory(const std::filesystem::path& directory) {
    std::vector<PluginLoadProblem> problems;
    std::error_code error;
    if (!std::filesystem::is_directory(directory, error)) return problems;
    std::vector<std::filesystem::path> files;
    for (const auto& item : std::filesystem::directory_iterator(directory, error)) {
        if (item.is_regular_file(error) && is_library(item.path())) files.push_back(item.path());
    }
    std::ranges::sort(files);
    for (const auto& file : files) {
        try {
            load_library(file);
        } catch (const std::exception& problem) {
            problems.push_back({file, problem.what()});
        }
    }
    return problems;
}

AudioBuffer apply_processing(const PluginRegistry& registry, const PluginAudio& input, std::span<const PluginRun> chain,
    PluginContext& context, const ReferenceReader& reference_audio) {
    AudioBuffer current{{input.audio.interleaved.begin(), input.audio.interleaved.end()}, input.audio.sample_rate, input.audio.channels};
    for (std::size_t index = 0; index < chain.size(); ++index) {
        const auto& step = chain[index];
        const auto* entry = registry.find(step.plugin_id);
        if (!entry) throw Error(ErrorCode::unsupported, "Plugin not installed: " + step.plugin_id);
        const auto& descriptor = entry->plugin->descriptor();
        if (descriptor.kind != PluginKind::processor) throw Error(ErrorCode::invalid_argument, descriptor.id + " is not a processor");
        if (descriptor.multichannel && index != 0) throw Error(ErrorCode::invalid_argument, descriptor.label + " must come first");
        if (descriptor.requires_band && !step.band) throw Error(ErrorCode::invalid_argument, descriptor.label + " needs a frequency band");
        if (descriptor.requires_regions && step.regions.empty()) {
            throw Error(ErrorCode::invalid_argument, descriptor.label + " needs a region drawn on the spectrogram");
        }
        if (!descriptor.multichannel && current.channels > 1) {
            current = select_audio(current.view(), {{}, {ChannelMode::average}});
        }
        PluginRequest request;
        request.input = {current.view(), input.first_frame, input.source_channels};
        request.band = descriptor.uses_band ? step.band : std::nullopt;
        if (descriptor.uses_regions) request.regions = step.regions;
        request.parameters = resolve_parameters(descriptor, step.parameters);
        std::optional<PluginAudio> reference;
        if (step.reference && reference_audio) reference = reference_audio(*step.reference);
        if (descriptor.requires_reference && !reference) {
            throw Error(ErrorCode::invalid_argument, descriptor.label + " needs " + (descriptor.reference_label.empty()
                ? std::string("a reference") : descriptor.reference_label));
        }
        request.reference = reference;
        auto output = entry->plugin->process(request, context);
        if (output.channels != 1 || output.sample_rate != current.sample_rate
            || output.interleaved.size() != current.view().frame_count()) {
            throw Error(ErrorCode::format, descriptor.label + " returned audio of a different length or format");
        }
        for (auto& sample : output.interleaved) {
            if (!std::isfinite(sample)) sample = 0;
        }
        current = std::move(output);
    }
    if (current.channels > 1) current = select_audio(current.view(), {{}, {ChannelMode::average}});
    return current;
}

} // namespace cy::audio
