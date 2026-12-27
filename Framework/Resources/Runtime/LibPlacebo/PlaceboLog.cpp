#include "PlaceboLog.hpp"

#include <Utiles/Logger/Logger.hpp>

namespace heisenberg::renderer {
namespace {
constexpr pl_log_level kLibplaceboLogLevel = PL_LOG_WARN;

void LibplaceboLogCallback(void*, pl_log_level level, const char* message) {
    if (!message) {
        return;
    }

    switch (level) {
    case PL_LOG_FATAL:
        LOG_CRITICAL("[libplacebo] {}", message);
        break;
    case PL_LOG_ERR:
        LOG_ERROR("[libplacebo] {}", message);
        break;
    case PL_LOG_WARN:
        LOG_WARN("[libplacebo] {}", message);
        break;
    case PL_LOG_INFO:
        LOG_INFO("[libplacebo] {}", message);
        break;
    case PL_LOG_DEBUG:
        LOG_DEBUG("[libplacebo] {}", message);
        break;
    case PL_LOG_TRACE:
        LOG_TRACE("[libplacebo] {}", message);
        break;
    default:
        break;
    }
}

} // namespace

pl_log createPlaceboLog() {
    struct pl_log_params params{};
    params.log_cb = LibplaceboLogCallback;
    params.log_level = kLibplaceboLogLevel;
    return pl_log_create(PL_API_VER, &params);
}

} // namespace heisenberg::renderer
