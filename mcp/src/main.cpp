#include <cy_audio_lab_mcp/gateway.hpp>
#include <cymcp/mcp.hpp>
#include <cymcp/insight.hpp>
#if CYMCP_INSIGHT_ENABLED
#include <CyInsightLib/CyInsight.hpp>
#endif
#ifdef CYAUDIOLAB_MCP_BUILTINS
#include <cy_audio_lab_tools/tools.hpp>
#endif
#include <fstream>
#include <iostream>

namespace {
using cymcp::Json;
std::filesystem::path configured_path(const std::filesystem::path& base, const std::string& value) {
    auto file = std::filesystem::u8path(value);
    return file.is_absolute() ? file : base / file;
}
Json load_config(const std::filesystem::path& file) {
    if (std::filesystem::file_size(file) > 1024 * 1024)
        throw cymcp::Error("InvalidArgument", "Configuration exceeds limit");
    std::ifstream input(file, std::ios::binary);
    if (!input) throw cymcp::Error("InvalidArgument", "Cannot read configuration");
    return cymcp::parse_json(std::string(std::istreambuf_iterator<char>(input), {}));
}
bool granted(const std::vector<std::string>& grants, const std::string& name) {
    for (const auto& grant : grants) {
        if (name == grant) return true;
        if (grant.ends_with(".*") && name.starts_with(grant.substr(0, grant.size() - 1))) return true;
    }
    return false;
}
std::string document_uri(const std::filesystem::path& file, const std::string& fragment) {
    const auto path = std::filesystem::absolute(file).lexically_normal().generic_u8string();
    std::string uri = "file://";
    if (path.empty() || path.front() != u8'/') uri += '/';
    constexpr char hex[] = "0123456789ABCDEF";
    for (const auto raw : path) {
        const auto c = static_cast<unsigned char>(raw);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '/' || c == ':' || c == '-' || c == '_' || c == '.' || c == '~') uri += static_cast<char>(c);
        else { uri += '%'; uri += hex[c >> 4]; uri += hex[c & 15]; }
    }
    if (!fragment.empty()) uri += '#' + fragment;
    return uri;
}
void serve(const Json& config, const std::filesystem::path& base) {
    CYMCP_INSIGHT_SCOPE("CyAudioLab/MCP/Serve");
    const auto grants = config.value("allow", std::vector<std::string>{});
    cymcp::Policy policy([grants](const cymcp::CallContext&, const std::string& name, const Json&) {
        return granted(grants, name) ? cymcp::Decision::allow : cymcp::Decision::deny;
    });
    auto operations = std::make_shared<cymcp::Registry>(policy);
    cy::audio::mcp::GatewayOptions options;
    options.code_mode = config.value("code_mode", cy::audio::mcp::Gateway::has_code_mode());
    options.gateway.page_size = config.value("page_size", std::size_t{20});
    options.gateway.inline_bytes = config.value("inline_bytes", std::size_t{16384});
    options.gateway.resources.max_stored_bytes = config.value("result_bytes", std::size_t{64 * 1024 * 1024});
    options.gateway.resources.result_ttl = std::chrono::milliseconds(config.value("result_ttl_ms", 300000));
    auto resources = std::make_shared<cymcp::ResourceRegistry>(policy, options.gateway.resources);
    if (config.contains("documentation") && config.at("documentation").value("enabled", false)) {
        for (const auto& entry : config.at("documentation").at("entries")) {
            cymcp::DocumentationLink link;
            link.id = entry.at("id").get<std::string>();
            link.title = entry.at("title").get<std::string>();
            link.uri = entry.contains("file")
                ? document_uri(configured_path(base, entry.at("file").get<std::string>()), entry.value("fragment", ""))
                : entry.at("uri").get<std::string>();
            link.kind = entry.value("kind", "app");
            link.format = entry.value("format", "link");
            link.mime_type = entry.value("mime_type", "");
            link.description = entry.value("description", "");
            link.language = entry.value("language", "");
            link.version = entry.value("version", "");
            options.gateway.documentation.push_back(link);
            if (entry.contains("read_file")) {
                cy::audio::mcp::register_document(*resources, link,
                    configured_path(base, entry.at("read_file").get<std::string>()));
            }
        }
        if (options.gateway.documentation.empty())
            throw cymcp::Error("InvalidArgument", "Enabled documentation needs entries");
    }
    cy::audio::mcp::Sources sources;
    const auto configured_sources = config.value("sources", Json::object());
    for (const auto& [id, file] : configured_sources.items())
        sources.emplace(id, configured_path(base, file.get<std::string>()));
    cy::audio::PluginRegistry plugins;
#ifdef CYAUDIOLAB_MCP_BUILTINS
    cy::audio::tools::register_builtin_plugins(plugins);
#endif
    // Loading external libraries is an explicit host configuration, never an agent tool.
    for (const auto& file : config.value("plugin_libraries", std::vector<std::string>{}))
        plugins.load_library(configured_path(base, file));
    cy::audio::mcp::register_audio_operations(*operations, std::move(sources), plugins,
        {config.value("max_decoded_samples", std::size_t{16 * 1024 * 1024})});
    cy::audio::mcp::Gateway gateway(operations, resources, std::move(options));
    cymcp::McpServerOptions transport;
    transport.resources = gateway.resources();
    cymcp::McpServer server(*gateway.tools(), "CyAudioLab", transport);
    // The SDK joins workers on exit and handles notifications/cancelled. No shell,
    // subprocess or JavaScript runtime is started by this application.
    server.serve_stdio(std::cin, std::cout);
}
} // namespace

int application_main(const std::filesystem::path& config_file) {
#if CYMCP_INSIGHT_ENABLED
    cyi::Session session; // Owned by the executable, before registries/workers.
#endif
    try {
        const auto file = std::filesystem::absolute(config_file);
        const auto config = load_config(file);
        const auto trace = config.value("trace_file", "");
        if (!trace.empty()) {
#if CYMCP_INSIGHT_ENABLED
            cyi::Config capture;
            capture.file = cymcp::path_utf8(configured_path(file.parent_path(), trace));
            std::string error;
            if (!session.Start(capture, error)) std::cerr << "Trace capture unavailable\n";
#else
            throw cymcp::Error("Unsupported", "Rebuild with CYMCP_ENABLE_INSIGHT=ON for tracing");
#endif
        }
        CYMCP_INSIGHT_THREAD_NAME("CyAudioLabMCP");
        serve(config, file.parent_path());
#if CYMCP_INSIGHT_ENABLED
        session.Stop();
#endif
        return 0;
    } catch (const cymcp::Error& error) {
        // Never echo configuration, script bodies, paths, links or tool results.
        std::cerr << "CyAudioLabMCP failed (" << error.code << ")\n";
    } catch (...) {
        std::cerr << "CyAudioLabMCP configuration or execution failed\n";
    }
    return 1;
}

int print_version() {
    std::cout << "CyAudioLabMCP " << CYAUDIOLAB_MCP_VERSION_TEXT << " / CyMCPSDK " << cymcp::version
              << " / Code Mode " << (cy::audio::mcp::Gateway::has_code_mode() ? "enabled" : "disabled") << '\n';
    return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring_view(argv[1]) == L"--version") return print_version();
    if (argc == 3 && std::wstring_view(argv[1]) == L"--config")
        return application_main(std::filesystem::path(argv[2]));
#else
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--version") return print_version();
    if (argc == 3 && std::string_view(argv[1]) == "--config")
        return application_main(std::filesystem::u8path(argv[2]));
#endif
    std::cerr << "Usage: CyAudioLabMCP --config host.json\n";
    return 2;
}
