#pragma once

#include <string>
#include <string_view>

namespace license_heartbeat {

enum class ResponseAction {
    accepted,
    reauthenticate,
    terminate,
    retry,
};

bool parseResponse(unsigned status, std::string_view response, std::string& refreshedToken,
                   std::string& verifiedRole, std::string& error);
ResponseAction classifyStatus(unsigned status, bool kicked = false) noexcept;

}
