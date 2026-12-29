#pragma once
#include "VideoMetadata.hpp"
#include <string>

namespace heisenberg {
enum class VideoStandard { Sdr, Pq, Hlg, Hdr10, Hdr10Plus, DolbyVision, Vivid };

inline AVColorTransferCharacteristic videoTransfer(VideoStandard standard) {
    return standard == VideoStandard::Sdr   ? AVCOL_TRC_BT709
           : standard == VideoStandard::Hlg ? AVCOL_TRC_ARIB_STD_B67
                                            : AVCOL_TRC_SMPTE2084;
}

struct VideoDelivery {
    VideoStandard standard = VideoStandard::Sdr;
    // Delivery data must be supplied and verified independently of decoded source metadata.
    std::optional<MasteringDisplay> mastering;
    bool verified = false;

    bool hdr() const {
        return standard != VideoStandard::Sdr;
    }

    std::string error() const;
};
} // namespace heisenberg
