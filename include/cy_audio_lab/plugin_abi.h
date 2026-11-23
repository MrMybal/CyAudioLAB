/* CyAudioLab external plugin ABI, version 1.
 *
 * A plugin is a shared library (.dll, .so, .dylib) that exports cyal_plugin_entry. The C interface keeps
 * plugins independent of the compiler and of the C++ standard library used by the application.
 *
 * Data crosses the boundary as UTF-8 JSON plus raw float samples:
 * - descriptor_json follows cy::audio::PluginDescriptor (see docs/plugins.md for the exact keys).
 * - request_json carries "parameters", "band", "regions", "first_frame", "reference_first_frame" and "file".
 * - analyze returns a JSON PluginResult, or {"error": "message"} on failure.
 * - process writes input->frames mono samples to output and returns NULL, or an error message.
 * Every string returned by the plugin is released with release().
 */
#ifndef CY_AUDIO_LAB_PLUGIN_ABI_H
#define CY_AUDIO_LAB_PLUGIN_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CYAL_PLUGIN_ABI_VERSION 1u

#if defined(_WIN32)
#define CYAL_PLUGIN_EXPORT __declspec(dllexport)
#else
#define CYAL_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

typedef struct cyal_audio {
    const float* samples; /* Interleaved. */
    uint64_t frames;
    int32_t channels;
    int32_t sample_rate;
} cyal_audio;

typedef struct cyal_host {
    void* context;
    int (*cancelled)(void* context);              /* Non-zero when the user cancelled. */
    void (*progress)(void* context, double fraction);
} cyal_host;

typedef struct cyal_plugin {
    uint32_t abi_version; /* CYAL_PLUGIN_ABI_VERSION */
    const char* descriptor_json;
    char* (*analyze)(const char* request_json, const cyal_audio* input, const cyal_audio* reference,
        const cyal_host* host);
    char* (*process)(const char* request_json, const cyal_audio* input, const cyal_audio* reference,
        float* output, const cyal_host* host);
    void (*release)(char* text);
} cyal_plugin;

/* A library may expose several plugins: return them one by one for index 0, 1, ... and NULL after the last. */
typedef const cyal_plugin* (*cyal_plugin_entry_fn)(uint32_t index);

#ifdef __cplusplus
}
#endif

#endif
