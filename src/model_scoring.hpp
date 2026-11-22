#pragma once

#include <cy_audio_lab/models.hpp>

namespace cy::audio::detail {

inline bool valid_model_thresholds(double lower, double higher) {
    return lower >= 0 && lower < higher && higher <= 1;
}

inline ModelAssessment assess_model_score(ModelTask task, double score, double lower, double higher) {
    if (score >= higher) return task == ModelTask::watermark ? ModelAssessment::watermark_present : ModelAssessment::higher_score;
    if (score <= lower) return task == ModelTask::watermark ? ModelAssessment::watermark_absent : ModelAssessment::lower_score;
    return ModelAssessment::inconclusive;
}

[[nodiscard]] std::string onnx_runtime_version();

} // namespace cy::audio::detail
