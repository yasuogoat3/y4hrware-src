#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <string>

namespace y4hrware::music {

nlohmann::json getState(bool includeArtwork = true);
nlohmann::json getStateForOverlay(std::uint64_t knownArtworkVersion);
nlohmann::json submitCommand(
    std::string action,
    double value = 0.0,
    std::string sessionId = {});

}
