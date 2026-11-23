#include <cy_audio_lab_tools/tools.hpp>

#include "plugins.hpp"

namespace cy::audio::tools {

void register_builtin_plugins(PluginRegistry& registry) {
#if CYAL_TOOLS_RESTORATION
    registry.add(make_dehum());
    registry.add(make_denoise());
    registry.add(make_equalizer());
    registry.add(make_dynamics());
    registry.add(make_declick());
    registry.add(make_declip());
    registry.add(make_stereo());
    registry.add(make_reference_cancel());
    registry.add(make_spectral_region());
    registry.add(make_hpss());
#endif
#if CYAL_TOOLS_FORENSICS
    registry.add(make_compression_history());
    registry.add(make_noise_floor());
    registry.add(make_duplicates());
    registry.add(make_echo());
    registry.add(make_ltas());
#endif
#if CYAL_TOOLS_INSPECTION
    registry.add(make_container());
    registry.add(make_speech_activity());
    registry.add(make_voice());
    registry.add(make_impulses());
    registry.add(make_region_measure());
    registry.add(make_loudness());
    registry.add(make_stereo_field());
    registry.add(make_tone());
#endif
    static_cast<void>(registry);
}

} // namespace cy::audio::tools
