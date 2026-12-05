#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace y4hr::bootstrapper {

struct CacheCleanupResult {
    bool success = false;
    std::uintmax_t removedEntries = 0;
    std::string error;
};

CacheCleanupResult cleanRobloxTemporaryFiles(const std::filesystem::path& localAppData);

}
