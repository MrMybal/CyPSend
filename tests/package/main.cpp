// Consumer of the installed CyPSend package: builds a manager and hashes a few bytes, which is
// enough to prove that the headers, the archives and their dependencies were all found.

#include <CyPSend/CyPSend.hpp>

#include <cstdio>
#include <string>

int main() {
    cypsend::TransferConfig config = cypsend::makeDefaultTransferConfig();
    if (!config.hasherFactory) {
        std::fprintf(stderr, "CyPSend::Blake3 is missing from the package\n");
        return 1;
    }
    cypsend::TransferManager manager(config);
    const std::string text = "abc";
    const cypsend::Hash256 digest = cypsend::blake3(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
    std::printf("CyPSend %s, blake3(\"abc\") = %s\n", std::string(cypsend::kVersionString).c_str(),
                cypsend::toHex(digest).c_str());
    manager.shutdown();
    return cypsend::toHex(digest).rfind("6437b3ac", 0) == 0 ? 0 : 1;
}
