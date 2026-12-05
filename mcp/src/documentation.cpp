#include <cy_audio_lab_mcp/gateway.hpp>
#include <cymcp/insight.hpp>
#include <fstream>

namespace cy::audio::mcp {
void register_document(cymcp::ResourceRegistry& resources, cymcp::DocumentationLink link,
    const std::filesystem::path& file, std::size_t max_bytes) {
    struct Snapshot {
        std::mutex mutex;
        std::filesystem::path file;
        std::size_t size;
        std::shared_ptr<const std::string> bytes;
    };
    const auto size = std::filesystem::file_size(file);
    if (size > max_bytes) throw cymcp::Error("ResourceLimit", "Document exceeds host limit");
    auto snapshot = std::make_shared<Snapshot>();
    snapshot->file = file;
    snapshot->size = static_cast<std::size_t>(size);
    cymcp::Resource resource;
    resource.uri = link.uri;
    resource.name = link.title;
    resource.description = link.description;
    resource.mime_type = link.mime_type.empty() ? "text/plain" : link.mime_type;
    resource.size = snapshot->size;
    resource.read = [snapshot](std::size_t offset, std::size_t length, const cymcp::CallContext& context) {
        CYMCP_INSIGHT_SCOPE("CyAudioLab/Documentation/Read");
        context.cancellation.check();
        std::lock_guard lock(snapshot->mutex);
        if (!snapshot->bytes) {
            std::ifstream input(snapshot->file, std::ios::binary);
            if (!input) throw cymcp::Error("ResourceReadFailed", "Cannot open configured document");
            auto bytes = std::make_shared<std::string>(snapshot->size, '\0');
            // Bounded chunks also make cancellation responsive during file loading.
            for (std::size_t pos = 0; pos < bytes->size();) {
                context.cancellation.check();
                const auto count = std::min<std::size_t>(32768, bytes->size() - pos);
                input.read(bytes->data() + pos, static_cast<std::streamsize>(count));
                if (static_cast<std::size_t>(input.gcount()) != count)
                    throw cymcp::Error("ResourceReadFailed", "Configured document changed before reading");
                pos += count;
            }
            if (input.peek() != std::char_traits<char>::eof())
                throw cymcp::Error("ResourceReadFailed", "Configured document changed before reading");
            snapshot->bytes = std::move(bytes);
        }
        return offset < snapshot->size ? snapshot->bytes->substr(offset, length) : std::string{};
    };
    resources.add(std::move(resource));
}
} // namespace cy::audio::mcp
