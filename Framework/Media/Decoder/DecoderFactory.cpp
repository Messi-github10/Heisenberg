#include "DecoderFactory.hpp"

#include <Resources/ResourceSystem.hpp>

#include "D3D11Decoder.hpp"
#include "SoftwareDecoder.hpp"

namespace heisenberg::decoder {

std::unique_ptr<IDecoder> createDecoder(const DecoderConfig& config) {
    if (config.preferred == DecoderBackend::D3D11) {
        auto device = config.device;
        if (!device.key().generation) {
            device = resource::applicationResources().videoDevice(resource::Api::D3D11).value;
        }
        return std::make_unique<D3D11Decoder>(std::move(device));
    }
    return std::make_unique<SoftwareDecoder>();
}

} // namespace heisenberg::decoder
