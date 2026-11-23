#pragma once

#include <cy_audio_lab_ui/workbench.hpp>

namespace cy::audio::desktop {

// Applies the listening aids to a mono buffer, in order: noise reduction, normalization, gain.
// For playback only: the result is never recorded in a case.
void enhance(AudioBuffer& mono, const ui::ListeningOptions& options);

// Spectral subtraction with a noise profile estimated on the quietest tenth of the signal.
// strength 0..1 scales the subtracted profile; a gain floor limits the "musical noise" of the method.
void reduce_noise(std::vector<float>& samples, float strength);

} // namespace cy::audio::desktop
