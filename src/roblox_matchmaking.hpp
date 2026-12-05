#pragma once

#include <optional>
#include <string>
#include <vector>

namespace y4hr::matchmaking {

struct PublicServer {
    std::string jobId;
    int playing = 0;
    int maxPlayers = 0;
    double pingMs = 0.0;
    double fps = 0.0;
    bool hasPing = false;
    bool hasFps = false;
};

bool isValidPublicJobId(const std::string& jobId);
std::optional<PublicServer> selectBestPublicServer(const std::vector<PublicServer>& servers);

struct RoValraServerDetails {
    std::string region;
    std::string firstSeen;
};

std::optional<RoValraServerDetails> parseRoValraServerDetails(
    const std::string& response, const std::string& expectedJobId, std::string& error);
std::optional<long long> estimateServerUptimeSeconds(
    const std::string& firstSeenUtc, long long nowEpochSeconds);

} // namespace y4hr::matchmaking
