#include <cy_audio_lab_mcp/gateway.hpp>
#include <cymcp/insight.hpp>
#ifdef CYAUDIOLAB_HAS_CODE_MODE
#include <cymcp/code_mode.hpp>
#endif

namespace cy::audio::mcp {
static_assert(std::string_view(cymcp::version) == "0.8.0", "CyAudioLab requires CyMCPSDK 0.8.0");
static_assert(std::string_view(cymcp::version) == "0.8.0", "CyAudioLab requires CyMCPSDK 0.8.0");

bool Gateway::has_code_mode() noexcept {
#ifdef CYAUDIOLAB_HAS_CODE_MODE
    return true;
#else
    return false;
#endif
}

Gateway::Gateway(std::shared_ptr<const cymcp::Registry> operations,
    std::shared_ptr<cymcp::ResourceRegistry> resources, GatewayOptions options)
    : resources_(std::move(resources)) {
    CYMCP_INSIGHT_SCOPE("CyAudioLab/Gateway/Create");
    if (!operations || !resources_) throw cymcp::Error("InvalidArgument", "Operations and resources are required");
    if (options.code_mode) {
#ifdef CYAUDIOLAB_HAS_CODE_MODE
        cymcp::CodeModeOptions code;
        code.gateway = std::move(options.gateway);
        // Audio/plugin handlers are sequential within one execution.
        code.workers = 1;
        tools_ = cymcp::CodeModeGateway(std::move(operations), code, resources_).tools();
#else
        throw cymcp::Error("Unsupported", "Rebuild with CYMCP_BUILD_CODE_MODE=ON");
#endif
    } else {
        tools_ = cymcp::ToolGateway(std::move(operations), options.gateway, resources_).tools();
    }
}
} // namespace cy::audio::mcp
