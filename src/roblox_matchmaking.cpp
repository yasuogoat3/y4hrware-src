#include "roblox_matchmaking.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <utility>

namespace y4hr::matchmaking {

bool isValidPublicJobId(const std::string& jobId) {
    return jobId.size() >= 16 && jobId.size() <= 64 &&
        std::all_of(jobId.begin(), jobId.end(), [](unsigned char character) {
            return std::isxdigit(character) != 0 || character == '-';
        });
}

std::optional<PublicServer> selectBestPublicServer(const std::vector<PublicServer>& servers) {
    const PublicServer* best = nullptr;
    for (const auto& server : servers) {
        if (!isValidPublicJobId(server.jobId) || server.playing < 0 ||
            server.maxPlayers <= server.playing ||
            (server.hasPing && (!std::isfinite(server.pingMs) ||
                                server.pingMs <= 0.0 || server.pingMs > 10000.0)) ||
            (server.hasFps && (!std::isfinite(server.fps) ||
                               server.fps <= 0.0 || server.fps > 1000.0))) {
            continue;
        }
        bool better = !best;
        if (best) {
            if (server.hasPing != best->hasPing) {
                better = server.hasPing;
            } else if (server.hasPing && server.pingMs != best->pingMs) {
                better = server.pingMs < best->pingMs;
            } else if (server.hasFps != best->hasFps) {
                better = server.hasFps;
            } else if (server.hasFps && server.fps != best->fps) {
                better = server.fps > best->fps;
            } else {
                better = server.playing < best->playing;
            }
        }
        if (better) {
            best = &server;
        }
    }
    return best ? std::optional<PublicServer>(*best) : std::nullopt;
}

std::optional<RoValraServerDetails> parseRoValraServerDetails(
    const std::string& response, const std::string& expectedJobId, std::string& error) {
    error.clear();
    if (!isValidPublicJobId(expectedJobId)) {
        error = "The selected public server ID is invalid.";
        return std::nullopt;
    }
    try {
        const auto payload = nlohmann::json::parse(response);
        if (!payload.is_object() || payload.value("status", std::string{}) != "success" ||
            !payload.contains("servers") || !payload["servers"].is_array()) {
            error = "RoValra returned an invalid server details response.";
            return std::nullopt;
        }
        const auto& servers = payload["servers"];
        const auto found = std::find_if(servers.begin(), servers.end(),
            [&](const auto& server) {
                return server.is_object() && server.value("server_id", std::string{}) == expectedJobId;
            });
        if (found == servers.end()) {
            error = "RoValra did not return details for the selected server.";
            return std::nullopt;
        }

        RoValraServerDetails details;
        std::vector<std::string> locationParts;
        locationParts.reserve(3);
        for (const char* field : {"city", "region", "country"}) {
            const auto valueField = found->find(field);
            if (valueField == found->end() || !valueField->is_string()) continue;
            const std::string value = valueField->get<std::string>();
            if (value.empty() || value == "Unknown" || value.size() > 128 ||
                std::find(locationParts.begin(), locationParts.end(), value) != locationParts.end()) continue;
            locationParts.push_back(value);
        }
        std::size_t regionLength = locationParts.empty() ? 0 : (locationParts.size() - 1) * 2;
        for (const auto& part : locationParts) regionLength += part.size();
        details.region.reserve(regionLength);
        for (const auto& part : locationParts) {
            if (!details.region.empty()) details.region += ", ";
            details.region += part;
        }
        const auto firstSeenField = found->find("first_seen");
        if (firstSeenField != found->end() && firstSeenField->is_string()) {
            details.firstSeen = firstSeenField->get<std::string>();
            if (details.firstSeen.size() > 64) details.firstSeen.clear();
        }
        return details;
    } catch (const nlohmann::json::exception&) {
        error = "RoValra returned malformed server details.";
        return std::nullopt;
    }
}

std::optional<long long> estimateServerUptimeSeconds(
    const std::string& firstSeenUtc, long long nowEpochSeconds) {
    if (firstSeenUtc.size() < 19 || nowEpochSeconds < 0) return std::nullopt;
    if (firstSeenUtc.size() > 19) {
        const std::string_view suffix(firstSeenUtc.data() + 19, firstSeenUtc.size() - 19);
        if (suffix != "Z") {
            if (suffix.size() < 3 || suffix.front() != '.' || suffix.back() != 'Z' ||
                !std::all_of(suffix.begin() + 1, suffix.end() - 1, [](unsigned char value) {
                    return std::isdigit(value) != 0;
                })) {
                return std::nullopt;
            }
        }
    }

    std::tm parsed{};
    std::istringstream input(firstSeenUtc.substr(0, 19));
    input >> std::get_time(&parsed, "%Y-%m-%dT%H:%M:%S");
    if (input.fail()) return std::nullopt;
    if (parsed.tm_mon < 0 || parsed.tm_mon > 11 || parsed.tm_mday < 1 ||
        parsed.tm_hour < 0 || parsed.tm_hour > 23 || parsed.tm_min < 0 ||
        parsed.tm_min > 59 || parsed.tm_sec < 0 || parsed.tm_sec > 59) {
        return std::nullopt;
    }
    const int year = parsed.tm_year + 1900;
    const bool leapYear = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    constexpr int monthLengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const int maxDay = monthLengths[parsed.tm_mon] + (parsed.tm_mon == 1 && leapYear ? 1 : 0);
    if (parsed.tm_mday > maxDay) return std::nullopt;
    const std::tm original = parsed;
#ifdef _WIN32
    const std::time_t firstSeen = _mkgmtime(&parsed);
#else
    const std::time_t firstSeen = timegm(&parsed);
#endif
    if (firstSeen < 0 || parsed.tm_year != original.tm_year || parsed.tm_mon != original.tm_mon ||
        parsed.tm_mday != original.tm_mday || parsed.tm_hour != original.tm_hour ||
        parsed.tm_min != original.tm_min || parsed.tm_sec != original.tm_sec ||
        static_cast<long long>(firstSeen) > nowEpochSeconds) {
        return std::nullopt;
    }
    return nowEpochSeconds - static_cast<long long>(firstSeen);
}

} // namespace y4hr::matchmaking
