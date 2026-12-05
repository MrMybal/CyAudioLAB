#include <cy_audio_lab_mcp/gateway.hpp>
#include <cymcp/insight.hpp>
#if CYMCP_INSIGHT_ENABLED
#include <CyInsightLib/CyInsight.hpp>
#include <CyInsightLib/Trace.hpp>
#endif
#ifdef CYAUDIOLAB_MCP_BUILTINS
#include <cy_audio_lab_tools/tools.hpp>
#endif
#include <cmath>
#include <fstream>
#include <future>
#include <iostream>
#include <set>

using namespace cy::audio;
using cymcp::Json;
namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
template<class F> void fails(F f) {
    try { f(); } catch (const cymcp::Error&) { return; }
    throw std::runtime_error("Expected a rejected call");
}
void wav(const std::filesystem::path& file) {
    std::ofstream out(file, std::ios::binary);
    const auto le = [&](std::uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) out.put(static_cast<char>(v >> (8 * i))); };
    out.write("RIFF", 4); le(36 + 16000, 4); out.write("WAVEfmt ", 8); le(16, 4);
    le(1, 2); le(1, 2); le(8000, 4); le(16000, 4); le(2, 2); le(16, 2);
    out.write("data", 4); le(16000, 4);
    for (int i = 0; i < 8000; ++i) le(static_cast<std::uint16_t>(static_cast<std::int16_t>(12000 * std::sin(i * 0.1))), 2);
}
class Gain final : public Plugin {
    PluginDescriptor d_;
    std::shared_ptr<std::atomic_bool> entered_;
public:
    explicit Gain(std::shared_ptr<std::atomic_bool> entered) : entered_(std::move(entered)) {
        d_.id = "test.gain"; d_.version = "1"; d_.kind = PluginKind::processor;
        d_.label = "Test gain"; d_.summary = "Multiply samples with a bounded factor"; d_.category = "Restoration";
        PluginParameter p; p.id = "factor"; p.label = "Factor"; p.minimum = 0; p.maximum = 2; p.default_number = 1;
        d_.parameters.push_back(p);
        p = {}; p.id = "wait"; p.label = "Wait for cancellation"; p.kind = ParameterKind::boolean;
        d_.parameters.push_back(p);
    }
    const PluginDescriptor& descriptor() const noexcept override { return d_; }
    AudioBuffer process(const PluginRequest& request, PluginContext& context) const override {
        if (request.parameters.flag("wait")) {
            entered_->store(true);
            while (!context.cancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            context.check();
        }
        AudioBuffer output{{}, request.input.audio.sample_rate, 1};
        for (const auto s : request.input.audio.interleaved) { context.check(); output.interleaved.push_back(s * static_cast<float>(request.parameters.number("factor"))); }
        return output;
    }
};
void run(const std::filesystem::path& dir, bool code) {
    std::filesystem::create_directories(dir);
    wav(dir / "input.wav");
    cymcp::Policy policy([](const cymcp::CallContext& c, const std::string& op, const Json&) {
        if (op == "resources.read") return cymcp::Decision::allow;
        return c.principal == "alice" && op != "test.denied" ? cymcp::Decision::allow : cymcp::Decision::deny;
    });
    auto native = std::make_shared<cymcp::Registry>(policy);
    auto plugin_entered = std::make_shared<std::atomic_bool>(false);
    {
        PluginRegistry plugins;
        plugins.add(std::make_shared<Gain>(plugin_entered));
#ifdef CYAUDIOLAB_MCP_BUILTINS
        tools::register_builtin_plugins(plugins);
#endif
        mcp::register_audio_operations(*native, {{"recording", dir / "input.wav"}}, plugins);
        check(native->size() == 7 + plugins.entries().size(), "All plugins must remain registered");
    } // registry handlers retain plugin ownership
    std::atomic_int calls{};
    native->add({"test.once", "PRIVATE_DESCRIPTION_SENTINEL", {{"type", "object"}, {"additionalProperties", false}}, Json::object(), false,
        [&](const Json&, const cymcp::CallContext&) { ++calls; return "before\nERROR one\nafter\nerror two\nend\nerror three\n"; }});
    native->add({"test.denied", "Denied operation", {{"type", "object"}}, Json::object(), false,
        [&](const Json&, const cymcp::CallContext&) { ++calls; return Json(); }});
    cymcp::ResourceOptions storage;
    storage.chunk_bytes = 32768;
    auto resources = std::make_shared<cymcp::ResourceRegistry>(policy, storage);
    cymcp::DocumentationLink ai;
    ai.id = "ai"; ai.title = "AI guide"; ai.uri = "cyaudiolab://docs/ai"; ai.kind = "ai"; ai.format = "markdown";
    ai.mime_type = "text/markdown";
    const auto doc = dir / "guide.md";
    { std::ofstream f(doc); f << "PRIVATE_DOCUMENT_BODY_SENTINEL\nUseful audio guide\n"; }
    mcp::register_document(*resources, ai, doc);
    cymcp::DocumentationLink manual;
    manual.id = "manual"; manual.title = "CyDoc manual";
    manual.uri = "https://example.invalid/Documentation.html#/fr/overview"; manual.format = "cydoc";
    mcp::GatewayOptions options;
    options.code_mode = code;
    options.gateway.page_size = 2;
    options.gateway.documentation = {ai, manual};
    mcp::Gateway gateway(native, resources, options);
    cymcp::CallContext context;
    context.principal = "alice";
    const auto tools = gateway.tools();
    check(tools->size() == (code ? 6 : 5), "Only gateway tools in bootstrap");
    const auto bootstrap = tools->describe().dump();
    check(bootstrap.find("PRIVATE_DESCRIPTION_SENTINEL") == std::string::npos &&
        bootstrap.find("example.invalid") == std::string::npos, "Bootstrap contains private catalogue/documentation");
    const auto invoke = [&](const std::string& name, const Json& args) { return tools->invoke(name, args, context); };
    const auto call = [&](const std::string& name, const Json& args) {
        return invoke("cy_tools_call", {{"name", name}, {"arguments", args}});
    };
    std::size_t count = 0;
    Json search{{"view", "categories"}};
    do {
        const auto page = invoke("cy_tools_search", search);
        check(page.at("total_functions") == native->size(), "Category totals disagree");
        for (const auto& c : page.at("categories")) count += c.at("functions").get<std::size_t>();
        if (!page.contains("nextCursor")) break;
        search["cursor"] = page.at("nextCursor");
    } while (true);
    check(count == native->size(), "Category pagination lost functions");
    const auto found = invoke("cy_tools_search", {{"category", "processing"}, {"query", "bounded factor"}});
    check(found.at("tools").size() == 1, "Full descriptions must remain searchable");
    check(invoke("cy_tools_search", {{"category", "unknown"}}).at("tools").empty(), "Category filter is exact");
    const auto schema = invoke("cy_tools_describe", {{"name", "processing.test.gain"}}).dump();
    check(schema.find("maximum") != std::string::npos && schema.find("factor") != std::string::npos, "Plugin parameter schema missing");
    fails([&] { call("processing.test.gain", {{"source", "recording"}, {"parameters", {{"factor", 3}}}}); });
    fails([&] { call("audio.measure", {{"source", "recording"}, {"unknown", true}}); });
    fails([&] { call("audio.measure", {{"source", "../input.wav"}}); });
    fails([&] { call("test.denied", Json::object()); });
    const auto measure_result = call("audio.measure", {{"source", "recording"}});
    check(measure_result.at("frames") == 8000 && measure_result.at("rms").get<double>() > 0.1, "Real audio measurement failed");
    check(call("audio.measure", {{"source", "recording"}, {"frames", {100, 300}}}).at("frames") == 200, "Selected frame count");
    const auto processed = call("processing.test.gain", {{"source", "recording"}, {"frames", {0, 10}}, {"parameters", {{"factor", 0}}}});
    check(processed.at("samples").size() == 10 && processed.at("samples")[2] == 0, "Real plugin call failed");
    // Index access must work while the file is absent: registration/search never load it.
    std::filesystem::rename(doc, dir / "hidden.md");
    const auto docs = invoke("cy_tools_search", {{"view", "documentation"}});
    check(docs.at("total_documents") == 2, "Documentation index missing");
    check(docs.at("documentation")[0].at("readable") == true && docs.at("documentation")[1].at("readable") == false,
        "Readable resources must be explicitly registered");
    check(docs.dump().find("PRIVATE_DOCUMENT_BODY_SENTINEL") == std::string::npos, "Index loaded document body");
    std::filesystem::rename(dir / "hidden.md", doc);
    check(invoke("cy_resources_read", {{"uri", ai.uri}}).dump().find("PRIVATE_DOCUMENT_BODY_SENTINEL") != std::string::npos,
        "Authorized document read failed");
    { std::ofstream f(doc); f << "changed"; }
    check(invoke("cy_resources_read", {{"uri", ai.uri}}).dump().find("PRIVATE_DOCUMENT_BODY_SENTINEL") != std::string::npos,
        "Document snapshot changed between reads");
    Json grep{{"text", "error"}, {"ignore_case", true}, {"limit", 1}, {"context_lines", 1}};
    fails([&] { invoke("cy_tools_call", {{"name", "test.once"}, {"arguments", Json::object()}, {"grep", {{"text", ""}}}}); });
    check(calls == 0, "Invalid grep ran the command");
    auto page = invoke("cy_tools_call", {{"name", "test.once"}, {"arguments", Json::object()}, {"grep", grep}});
    check(calls == 1 && page.at("matches").size() == 1, "Grep must invoke exactly once");
    check(page.at("matches")[0].at("before").size() == 1 && page.at("matches")[0].at("after").size() == 1, "Grep context missing");
    const auto uri = page.at("resource").at("uri");
    std::size_t matches = page.at("matches").size();
    while (!page.at("complete").get<bool>()) {
        auto next = grep; next["uri"] = uri; next["cursor"] = page.at("nextCursor");
        page = invoke("cy_resources_grep", next);
        matches += page.at("matches").size();
    }
    check(calls == 1 && matches == 3, "Paged grep replayed or lost the result");
    auto other = context; other.principal = "bob";
    fails([&] { tools->invoke("cy_resources_read", {{"uri", uri}}, other); });
    fails([&] { tools->invoke("cy_tools_call", {{"name", "test.once"}, {"arguments", Json::object()}}, other); });
    auto cancelled = context; cancelled.cancellation = context.cancellation.child(); cancelled.cancellation.cancel();
    fails([&] { tools->invoke("cy_tools_call", {{"name", "test.once"}, {"arguments", Json::object()}}, cancelled); });
    check(calls == 1, "Denied/cancelled call ran the handler");
    std::vector<std::future<void>> parallel;
    for (int i = 0; i < 6; ++i) parallel.push_back(std::async(std::launch::async, [&] {
        check(call("audio.measure", {{"source", "recording"}}).at("frames") == 8000, "Concurrent measurement failed");
    }));
    for (auto& f : parallel) f.get();
    auto running = context; running.cancellation = context.cancellation.child();
    auto cooperative = std::async(std::launch::async, [&] {
        fails([&] { tools->invoke("cy_tools_call", {{"name", "processing.test.gain"},
            {"arguments", {{"source", "recording"}, {"frames", {0, 10}}, {"parameters", {{"wait", true}}}}}}, running); });
    });
    const auto wait_until = cymcp::Clock::now() + std::chrono::seconds(5);
    while (!plugin_entered->load() && cymcp::Clock::now() < wait_until)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const bool entered = plugin_entered->load();
    running.cancellation.cancel();
    cooperative.get();
    check(entered, "Native plugin did not start before cancellation");
    auto deadline = context; deadline.cancellation = context.cancellation.child();
    deadline.cancellation.deadline = cymcp::Clock::now() + std::chrono::milliseconds(100);
    fails([&] { tools->invoke("cy_tools_call", {{"name", "processing.test.gain"},
        {"arguments", {{"source", "recording"}, {"frames", {0, 10}}, {"parameters", {{"wait", true}}}}}}, deadline); });
    if (code) {
        const auto executed = invoke("cy_tools_execute", {{"code", R"(
            const sources = await tools.call('audio.sources', {});
            const source = sources.sources[0];
            const probe = await tools.call('audio.probe', {source});
            const stats = await tools.call('audio.measure', {source, stream: probe.audio_tracks[0].stream});
            return {frames: stats.frames, rate: probe.audio_tracks[0].sample_rate};
        )"}});
        check(executed.at("calls") == 3 && executed.at("result").at("frames") == 8000 &&
            executed.at("result").at("rate") == 8000, "Embedded API chain failed");
        const auto filtered = invoke("cy_tools_execute", {{"code", R"(
            const first = await tools.call('test.once', {}, {grep:{text:'error', ignore_case:true, limit:1, context_lines:1}});
            const next = resources.grep({uri:first.resource.uri, cursor:first.nextCursor, text:'error', ignore_case:true, limit:1, context_lines:1});
            return [first.matches.length, next.matches.length, tools.search({view:'documentation', kind:'ai'}).total_documents];
        )"}});
        check(filtered.at("result") == Json({1, 1, 1}) && calls == 2, "Code Mode grep/documentation failed");
        fails([&] { invoke("cy_tools_execute", {{"code", "return await tools.call('test.denied', {});"}}); });
        fails([&] { invoke("cy_tools_execute", {{"code", "return require('fs');"}}); });
        fails([&] { invoke("cy_tools_execute", {{"code", "await tools.call('test.once', {}); throw new Error('PRIVATE_SCRIPT_SENTINEL');"}}); });
        check(calls == 3, "Failed script replayed a completed operation");
    } else {
        fails([&] { invoke("cy_tools_execute", {{"code", "return 1;"}}); });
    }
    // Optional index stays absent in the default gateway.
    mcp::Gateway defaults(native, resources);
    fails([&] { defaults.tools()->invoke("cy_tools_search", {{"view", "documentation"}}, context); });
    auto formats_options = options;
    formats_options.gateway.documentation.clear();
    for (const auto* format : {"cydoc", "markdown", "html", "pdf", "openapi", "custom-format"}) {
        cymcp::DocumentationLink entry;
        entry.id = format; entry.title = format;
        entry.uri = std::string("help+app://docs/") + format; entry.format = format;
        formats_options.gateway.documentation.push_back(entry);
    }
    mcp::Gateway formats_gateway(native, resources, formats_options);
    Json doc_query{{"view", "documentation"}};
    std::set<std::string> formats;
    do {
        const auto result = formats_gateway.tools()->invoke("cy_tools_search", doc_query, context);
        check(result.at("total_documents") == 6, "Document pagination total");
        for (const auto& entry : result.at("documentation")) formats.insert(entry.at("format").get<std::string>());
        if (!result.contains("nextCursor")) break;
        doc_query["cursor"] = result.at("nextCursor");
    } while (true);
    check(formats.size() == 6, "Document formats/pagination were not preserved");
    if (!mcp::Gateway::has_code_mode()) {
        mcp::GatewayOptions requested; requested.code_mode = true;
        fails([&] { mcp::Gateway unsupported(native, resources, requested); });
    }
    auto limited = std::make_shared<cymcp::Registry>(policy);
    mcp::register_audio_operations(*limited, {{"recording", dir / "input.wav"}}, {}, {10});
    fails([&] { limited->invoke("audio.measure", {{"source", "recording"}}, context); });
}
} // namespace
int main(int argc, char** argv) {
    try {
        check(argc == 3, "Expected output directory and mode");
        const auto dir = std::filesystem::u8path(argv[1]);
        std::filesystem::create_directories(dir);
#if CYMCP_INSIGHT_ENABLED
        cyi::Session session;
        cyi::Config capture; capture.file = cymcp::path_utf8(dir / "capture.cytrace");
        std::string error; check(session.Start(capture, error), "Cannot start shared trace session");
#endif
        run(dir, std::string_view(argv[2]) == "code");
#if CYMCP_INSIGHT_ENABLED
        session.Stop();
        struct Visitor final : cyi::TraceVisitor {
            bool host_scope = false;
            void Site(const cyi::SiteInfo& site) override {
                if (site.name == "CyAudioLab/Audio/Invoke") host_scope = true;
            }
        } visitor;
        cyi::TraceSummary summary;
        check(cyi::ReadTrace(cymcp::path_utf8(dir / "capture.cytrace"), visitor, summary, error), "Cannot read trace capture");
        check(summary.complete && summary.events > 0 && visitor.host_scope, "Shared trace lacks completed host scopes");
        std::ifstream input(dir / "capture.cytrace", std::ios::binary);
        const std::string bytes(std::istreambuf_iterator<char>(input), {});
        check(!bytes.empty(), "Trace capture is empty");
        for (const auto* secret : {"PRIVATE_DOCUMENT_BODY_SENTINEL", "PRIVATE_SCRIPT_SENTINEL", "PRIVATE_DESCRIPTION_SENTINEL", "example.invalid"})
            check(bytes.find(secret) == std::string::npos, "Application data leaked into trace capture");
#endif
        std::cout << "discovery categories schemas audio plugins grep pagination documentation policy ownership cancellation parallel code-mode: passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
