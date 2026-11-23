#include "support.hpp"

#include <iostream>

namespace cy::audio::tools::test {
#if CYAL_TOOLS_RESTORATION
void run_restoration_tests();
#endif
#if CYAL_TOOLS_FORENSICS
void run_forensics_tests();
#endif
#if CYAL_TOOLS_INSPECTION
void run_inspection_tests();
#endif

void run_registry_tests() {
    const auto entries = registry().entries();
    require(!entries.empty(), "No built-in plugin registered");
    for (const auto& entry : entries) {
        const auto& descriptor = entry.plugin->descriptor();
        validate_descriptor(descriptor);
        require(entry.origin.builtin, "Built-in plugin marked external: " + descriptor.id);
        const auto defaults = resolve_parameters(descriptor);
        require(defaults.values.size() == descriptor.parameters.size(), "Defaults incomplete: " + descriptor.id);
    }
}
} // namespace cy::audio::tools::test

int main() {
    using namespace cy::audio::tools::test;
    try {
        run_registry_tests();
#if CYAL_TOOLS_RESTORATION
        run_restoration_tests();
#endif
#if CYAL_TOOLS_FORENSICS
        run_forensics_tests();
#endif
#if CYAL_TOOLS_INSPECTION
        run_inspection_tests();
#endif
        std::cout << "Built-in plugins verified: " << registry().entries().size() << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
