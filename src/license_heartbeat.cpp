#include "license_heartbeat.hpp"

#include <nlohmann/json.hpp>

namespace license_heartbeat {

bool parseResponse(unsigned status, std::string_view response, std::string& refreshedToken,
                   std::string& verifiedRole, std::string& error) {
    refreshedToken.clear();
    verifiedRole.clear();
    error.clear();

    if (status < 200 || status >= 300) {
        error = "Heartbeat request returned HTTP status " + std::to_string(status) + ".";
        try {
            const auto payload = nlohmann::json::parse(response);
            const auto detail = payload.find("error");
            if (detail != payload.end() && detail->is_string()) {
                const std::string message = detail->get<std::string>();
                if (!message.empty() && message.size() <= 256)
                    error += " " + message;
            }
        } catch (const nlohmann::json::exception&) {
        }
        return false;
    }

    try {
        const auto payload = nlohmann::json::parse(response);
        if (!payload.is_object()) {
            error = "Heartbeat response did not authorize the license.";
            return false;
        }
        const auto valid = payload.find("valid");
        if (valid == payload.end() || !valid->is_boolean() || !valid->get<bool>()) {
            error = "Heartbeat response did not authorize the license.";
            return false;
        }

        const auto role = payload.find("role");
        if (role == payload.end() || !role->is_string()) {
            error = "Heartbeat response did not contain a valid license role.";
            return false;
        }
        const std::string parsedRole = role->get<std::string>();
        if (parsedRole != "owner" && parsedRole != "crew" && parsedRole != "member") {
            error = "Heartbeat response contained an unsupported license role.";
            return false;
        }

        const auto token = payload.find("sessionToken");
        if (token != payload.end() && !token->is_string()) {
            error = "Heartbeat response contained an invalid session token.";
            return false;
        }

        if (token != payload.end()) refreshedToken = token->get<std::string>();
        verifiedRole = parsedRole;
        return true;
    } catch (const nlohmann::json::exception&) {
        error = "Heartbeat response contained invalid JSON.";
        return false;
    }
}

ResponseAction classifyStatus(unsigned status, bool kicked) noexcept {
    if (status >= 200 && status < 300) return ResponseAction::accepted;
    if (status == 403 && kicked) return ResponseAction::terminate;
    if (status == 401 || status == 403) return ResponseAction::reauthenticate;
    return ResponseAction::retry;
}

}
