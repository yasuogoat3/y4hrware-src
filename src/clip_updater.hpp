#pragma once
#include <functional>
#include <string>

// Returns true only when this process was launched as the temporary update
// helper and handled the replacement operation.
bool applyPendingClipUpdate();

// Checks once for a strictly newer release, verifies its SHA-256 and starts a
// detached replacement helper. Same-version builds are deliberately ignored
// to prevent repair/update loops.
bool downloadAndLaunchClipUpdate(
    const std::string& currentVersion,
    const std::function<void(int, const std::string&)>& progress = {},
    const std::function<bool()>& cancelled = {});
