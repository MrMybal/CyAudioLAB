#include <cy_audio_lab/cy_audio_lab.hpp>

#include <array>
#include <fstream>
#include <iostream>

int main() {
    using namespace cy::audio;
    constexpr std::array<unsigned char, 48> wave{
        'R', 'I', 'F', 'F', 40, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
        0x40, 0x1f, 0, 0, 0x80, 0x3e, 0, 0, 2, 0, 16, 0,
        'd', 'a', 't', 'a', 4, 0, 0, 0, 0, 0x40, 0, 0xc0
    };
    try {
        const std::filesystem::path input = "consumer.wav";
        std::ofstream(input, std::ios::binary).write(reinterpret_cast<const char*>(wave.data()), wave.size());
        std::uint64_t hashed{};
        const auto source = with_operation_control({{}, [&](const OperationProgress& event) {
            if (event.stage == OperationStage::hashing) hashed = event.completed;
        }}, [&] { return register_source(input); });
        const auto decoded = decode(input);
        const auto stats = measure(decoded.audio.view());
        if (hashed != wave.size() || source.sha256.size() != 64 || stats.frames != 2 ||
            decoded.audio.sample_rate != 8000 || stats.rms != 0.5) {
            std::cerr << "Installed API produced unexpected audio or evidence\n";
            return 1;
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
