#include "DecoderFactory.hpp"
#include "D3D11Decoder.hpp"
#include "SoftwareDecoder.hpp"

namespace heisenberg::decoder {

std::unique_ptr<IDecoder> createDecoder(const DecoderConfig& config) {
    if (config.preferred == DecoderBackend::D3D11) return std::make_unique<D3D11Decoder>();
    return std::make_unique<SoftwareDecoder>();
}

} // namespace heisenberg::decoder
