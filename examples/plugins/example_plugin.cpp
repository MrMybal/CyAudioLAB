// Example external plugin library for CyAudioLab.
//
// Build it as a shared library and copy it into the "plugins" folder next to CyAudioLab.exe (or the user
// plugin folder shown in Settings). It exposes two plugins through the C ABI of <cy_audio_lab/plugin_abi.h>:
// - an analyzer that measures the zero-crossing rate over time;
// - a processor that applies a gain.
// The library only depends on the C ABI header: it can be written in any language that exports C functions.

#include <cy_audio_lab/plugin_abi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

const char* const analyzer_descriptor = R"json({
  "id": "example.zero_crossings",
  "version": "1.0.0",
  "kind": "analyzer",
  "label": "Zero-crossing rate",
  "category": "Examples",
  "summary": "Counts sign changes per second, a rough indicator of noisiness and brightness.",
  "publisher": "CyAudioLab examples",
  "scope": "selection",
  "parameters": [
    {"id": "window_ms", "label": "Window", "unit": "ms", "help": "Length of each measurement window.",
     "kind": "number", "minimum": 5, "maximum": 1000, "default": 50}
  ]
})json";

const char* const processor_descriptor = R"json({
  "id": "example.gain",
  "version": "1.0.0",
  "kind": "processor",
  "label": "Gain (example)",
  "category": "Examples",
  "summary": "Changes the level of the audio.",
  "publisher": "CyAudioLab examples",
  "parameters": [
    {"id": "gain_db", "label": "Gain", "unit": "dB", "help": "Level change.",
     "kind": "number", "minimum": -40, "maximum": 40, "default": 0}
  ]
})json";

// Minimal lookup of "name": number inside the "parameters" object of the request.
double parameter(const char* request, const char* name, double fallback) {
    const auto* parameters = std::strstr(request, "\"parameters\"");
    if (!parameters) return fallback;
    const std::string key = std::string("\"") + name + "\"";
    const auto* position = std::strstr(parameters, key.c_str());
    if (!position) return fallback;
    position = std::strchr(position + key.size(), ':');
    return position ? std::strtod(position + 1, nullptr) : fallback;
}

unsigned long long first_frame(const char* request) {
    const auto* position = std::strstr(request, "\"first_frame\"");
    if (!position) return 0;
    position = std::strchr(position, ':');
    return position ? std::strtoull(position + 1, nullptr, 10) : 0;
}

char* duplicate(const std::string& text) {
    auto* copy = static_cast<char*>(std::malloc(text.size() + 1));
    if (copy) std::memcpy(copy, text.c_str(), text.size() + 1);
    return copy;
}

char* analyze(const char* request, const cyal_audio* input, const cyal_audio*, const cyal_host* host) {
    if (!input || input->channels != 1 || input->sample_rate <= 0) return duplicate(R"({"error": "Mono input expected"})");
    const auto window = static_cast<unsigned long long>(std::max(1.0, parameter(request, "window_ms", 50) * input->sample_rate / 1000));
    const auto start = first_frame(request);
    std::string x;
    std::string y;
    unsigned long long total = 0;
    for (unsigned long long begin = 0; begin + 1 < input->frames; begin += window) {
        if (host && host->cancelled && host->cancelled(host->context)) return duplicate(R"({"error": "Cancelled"})");
        const auto end = std::min<unsigned long long>(begin + window, input->frames);
        unsigned long long crossings = 0;
        for (auto i = begin + 1; i < end; ++i) {
            if ((input->samples[i - 1] < 0) != (input->samples[i] < 0)) ++crossings;
        }
        total += crossings;
        const auto rate = static_cast<double>(crossings) * input->sample_rate / static_cast<double>(end - begin);
        char text[96];
        std::snprintf(text, sizeof text, "%s%.6f", x.empty() ? "" : ",", static_cast<double>(start + begin) / input->sample_rate);
        x += text;
        std::snprintf(text, sizeof text, "%s%.6f", y.empty() ? "" : ",", rate);
        y += text;
    }
    const auto mean = input->frames ? static_cast<double>(total) * input->sample_rate / static_cast<double>(input->frames) : 0.0;
    char metric[160];
    std::snprintf(metric, sizeof metric, R"({"id": "mean_rate", "label": "Mean zero-crossing rate", "unit": "1/s", "value": %.6f})", mean);
    return duplicate(std::string(R"({"summary": "Zero-crossing rate measured.", "metrics": [)") + metric
        + R"(], "series": [{"id": "rate", "label": "Zero-crossing rate", "x_unit": "s", "y_unit": "1/s", "display": "line", "x": [)"
        + x + "], \"y\": [" + y + "]}], \"notes\": [\"Example plugin.\"]}");
}

char* process(const char* request, const cyal_audio* input, const cyal_audio*, float* output, const cyal_host*) {
    if (!input || input->channels != 1) return duplicate("Mono input expected");
    const auto gain = static_cast<float>(std::pow(10.0, parameter(request, "gain_db", 0) / 20));
    for (unsigned long long i = 0; i < input->frames; ++i) output[i] = input->samples[i] * gain;
    return nullptr;
}

void release(char* text) {
    std::free(text);
}

const cyal_plugin plugins[] = {
    {CYAL_PLUGIN_ABI_VERSION, analyzer_descriptor, &analyze, nullptr, &release},
    {CYAL_PLUGIN_ABI_VERSION, processor_descriptor, nullptr, &process, &release},
};

} // namespace

extern "C" CYAL_PLUGIN_EXPORT const cyal_plugin* cyal_plugin_entry(uint32_t index) {
    return index < sizeof plugins / sizeof plugins[0] ? &plugins[index] : nullptr;
}
