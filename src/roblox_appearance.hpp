#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace y4hr::appearance {

struct OperationResult {
    std::size_t versions = 0;
    std::size_t files = 0;
};

bool validateAsset(const std::string& kind, const std::string& fileName,
                   const std::vector<std::uint8_t>& bytes, std::string& error);

std::string buildStatusJson(const std::vector<std::filesystem::path>& versionDirectories,
                            const std::filesystem::path& backupRoot, bool clientRunning);

OperationResult apply(const std::string& kind, const std::string& fileName,
                      const std::vector<std::uint8_t>& bytes,
                      const std::vector<std::filesystem::path>& versionDirectories,
                      const std::filesystem::path& backupRoot, bool clientRunning);

OperationResult restore(const std::string& kind,
                        const std::vector<std::filesystem::path>& versionDirectories,
                        const std::filesystem::path& backupRoot, bool clientRunning);

} // namespace y4hr::appearance
