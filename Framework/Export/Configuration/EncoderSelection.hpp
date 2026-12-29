#pragma once
#include "ExportPreflight.hpp"

namespace heisenberg::encoding_detail {
struct EncoderSupport {
    std::string name;
    std::vector<uint64_t> devices;
    bool supportsInput = false;
};
struct EncoderInventory {
    std::optional<uint64_t> renderDevice;
    std::vector<EncoderSupport> hardware;
    EncoderSupport software;
};

// One capability snapshot per target. Candidate selection never opens codecs
// or allocates an encoder surface. Startup must still validate the live device.
EncoderInventory queryEncoders(const ExportTarget&);
void selectEncoders(ResolvedExportTarget&, PreflightReport&, const EncoderInventory&);
} // namespace heisenberg::encoding_detail
