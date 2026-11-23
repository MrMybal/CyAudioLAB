#pragma once

// Helpers of the plugin regression test. Each group file defines run_<group>_tests().

#include <cy_audio_lab_tools/tools.hpp>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace cy::audio::tools::test {

inline void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

inline const PluginRegistry& registry() {
    static const PluginRegistry instance = [] {
        PluginRegistry result;
        register_builtin_plugins(result);
        return result;
    }();
    return instance;
}

inline const Plugin& plugin(std::string_view id) {
    const auto* entry = registry().find(id);
    require(entry != nullptr, "Plugin not registered: " + std::string(id));
    return *entry->plugin;
}

class Context final : public PluginContext {};

inline std::vector<float> sine(int rate, double seconds, double hz, double amplitude = 0.5, double phase = 0) {
    std::vector<float> result(static_cast<std::size_t>(seconds * rate));
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] = static_cast<float>(amplitude * std::sin(2 * std::numbers::pi * hz * static_cast<double>(i) / rate + phase));
    }
    return result;
}

inline std::vector<float> noise(int rate, double seconds, double deviation, unsigned seed = 1) {
    std::mt19937 generator(seed);
    std::normal_distribution<float> distribution(0.0F, static_cast<float>(deviation));
    std::vector<float> result(static_cast<std::size_t>(seconds * rate));
    for (auto& sample : result) sample = distribution(generator);
    return result;
}

inline void add(std::vector<float>& target, const std::vector<float>& source, std::size_t offset = 0, float gain = 1) {
    for (std::size_t i = 0; i < source.size() && offset + i < target.size(); ++i) target[offset + i] += gain * source[i];
}

inline double rms(std::span<const float> samples) {
    double sum = 0;
    for (const auto sample : samples) sum += static_cast<double>(sample) * sample;
    return samples.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(samples.size()));
}

// Builds a request over mono samples, with the descriptor defaults merged with the given values.
inline PluginRequest request(const Plugin& plugin, const std::vector<float>& samples, int rate,
    const PluginParameters& values = {}, std::uint64_t first_frame = 0) {
    PluginRequest result;
    result.input = {AudioView{samples, rate, 1}, first_frame, 1};
    result.parameters = resolve_parameters(plugin.descriptor(), values);
    return result;
}

inline PluginParameters values(std::initializer_list<std::pair<const std::string, PluginValue>> list) {
    PluginParameters result;
    result.values = list;
    return result;
}

inline const PluginMetric& metric(const PluginResult& result, std::string_view id) {
    for (const auto& item : result.metrics) {
        if (item.id == id) return item;
    }
    throw std::runtime_error("Missing metric: " + std::string(id));
}

} // namespace cy::audio::tools::test
