#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#endif

namespace y4hr::assets {

struct Replacement {
    std::string assetId;
    int assetTypeId = 0;
    std::filesystem::path file;
    std::string group;
};

struct Configuration {
    bool enabled = false;
    std::vector<Replacement> replacements;
};

std::filesystem::path stateDirectory();
Configuration loadConfiguration(const std::filesystem::path& directory);
bool loadConfiguration(const std::filesystem::path& directory,
                       Configuration& configuration, std::string& error);
bool saveConfiguration(const std::filesystem::path& directory,
                       const Configuration& configuration,
                       std::string& error);
bool isSupportedAssetType(int assetTypeId);
bool isSupportedReplacementFile(const std::filesystem::path& path);
std::string configurationJson(const Configuration& configuration);
bool parseConfiguration(const std::string& text,
                        Configuration& configuration,
                        std::string& error);

#ifdef _WIN32
bool launchWorker(const std::filesystem::path& executable,
                  const std::filesystem::path& directory,
                  DWORD parentProcessId,
                  std::string& error);
int runWorker(const std::filesystem::path& directory, DWORD parentProcessId);
std::string workerStatusJson(const std::filesystem::path& directory);
bool chooseReplacementFile(std::filesystem::path& path, std::string& error);
bool chooseConfigurationImportFile(std::filesystem::path& path, std::string& error);
bool importConfigurationFile(const std::filesystem::path& path,
                             Configuration& configuration,
                             std::size_t& skippedRules,
                             std::string& error);
#endif

}
