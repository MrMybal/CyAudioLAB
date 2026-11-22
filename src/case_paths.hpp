#pragma once

#include <algorithm>
#include <filesystem>

namespace cy::audio::detail {

inline bool is_case_relative_path(const std::filesystem::path& path) {
    return !path.empty() && !path.has_root_path() && !path.filename().empty() && path.filename() != "."
        && std::ranges::find(path, std::filesystem::path("..")) == path.end();
}

} // namespace cy::audio::detail
