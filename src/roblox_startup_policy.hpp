#pragma once

#include <string_view>

namespace y4hr::bootstrapper {

struct RobloxStartupActions {
    bool reconcileProtocolHandler = false;
    bool enableProtocolHandler = false;
    bool consumePendingUri = false;
};

inline RobloxStartupActions decideRobloxStartupActions(
    std::string_view appProfileId, bool handlerEnabled, bool handlerConfigured,
    bool handlerOwned, bool handlerPointsToCurrentExecutable, bool hasPendingUri) {
    if (appProfileId != "strap") return {};

    const bool optedIn = handlerConfigured && handlerEnabled;
    return {
        optedIn ? (!handlerOwned || !handlerPointsToCurrentExecutable) : handlerOwned,
        optedIn,
        optedIn && hasPendingUri,
    };
}

} // namespace y4hr::bootstrapper
