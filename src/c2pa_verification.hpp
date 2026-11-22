#pragma once

#include <cy_audio_lab/evidence.hpp>

namespace cy::audio::detail {

[[nodiscard]] ProvenanceResult verify_c2pa_inputs(const std::filesystem::path& path,
    const C2paVerificationOptions& options, const SourceFile* expected_source,
    std::optional<std::string_view> expected_sidecar_sha256);

} // namespace cy::audio::detail
