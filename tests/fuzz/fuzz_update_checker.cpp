#include <cstddef>
#include <cstdint>
#include <string_view>

#include "ui/layout/update_checker.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    (void)harbour::ParseGitHubReleaseJson(input);
    (void)harbour::ParseSemVer(input);
    (void)harbour::IsUpdateAvailable("0.0.1", input);
    (void)harbour::ParseReleaseNotesMarkdown(input);
    return 0;
}
