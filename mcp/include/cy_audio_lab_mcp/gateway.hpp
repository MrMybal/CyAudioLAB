#pragma once

#include <cy_audio_lab/plugin.hpp>
#include <cymcp/resources.hpp>

namespace cy::audio::mcp {

struct GatewayOptions {
    bool code_mode = false;
    cymcp::ToolGatewayOptions gateway;
};

// Owns the exposed registry and shared resources. The original Registry's policy
// remains authoritative. No operations are removed, even in a small catalogue.
class Gateway {
public:
    Gateway(std::shared_ptr<const cymcp::Registry> operations,
        std::shared_ptr<cymcp::ResourceRegistry> resources, GatewayOptions options = {});
    [[nodiscard]] std::shared_ptr<const cymcp::Registry> tools() const { return tools_; }
    [[nodiscard]] std::shared_ptr<cymcp::ResourceRegistry> resources() const { return resources_; }
    [[nodiscard]] static bool has_code_mode() noexcept;
private:
    std::shared_ptr<const cymcp::Registry> tools_;
    std::shared_ptr<cymcp::ResourceRegistry> resources_;
};

struct AudioOptions {
    // Bounds one decoded input, including all channels. Exceeding it fails;
    // it never silently analyzes a truncated track.
    std::size_t max_decoded_samples = 16 * 1024 * 1024;
};
using Sources = std::map<std::string, std::filesystem::path>;

// Host-selected files only. Each installed plugin becomes analysis.<id> or
// processing.<id>, retaining its full searchable description and parameter schema.
// Copies source mappings and plugin shared_ptrs; no borrowed plugin/audio views escape.
void register_audio_operations(cymcp::Registry&, Sources,
    const PluginRegistry& plugins = {}, AudioOptions = {});

// Explicit opt-in text resource. Only file metadata is read here; its immutable
// snapshot is loaded on first authorized read/grep. No URI fetching is implied.
void register_document(cymcp::ResourceRegistry&, cymcp::DocumentationLink,
    const std::filesystem::path&, std::size_t max_bytes = 16 * 1024 * 1024);

} // namespace cy::audio::mcp
