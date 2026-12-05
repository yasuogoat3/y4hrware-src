#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace y4hr::deployment {

struct Package {
    std::string name;
    std::string md5;
    std::uint64_t compressedSize = 0;
    std::uint64_t uncompressedSize = 0;
};

bool isValidVersionId(std::string_view versionId);
std::vector<Package> parsePackageManifest(std::string_view manifest, std::string& error);

struct InstallStatus {
    bool running = false;
    bool complete = false;
    bool success = false;
    unsigned int progress = 0;
    std::string versionId;
    std::string message;
    std::string error;
};

class LiveInstaller {
public:
    LiveInstaller();
    ~LiveInstaller();

    LiveInstaller(const LiveInstaller&) = delete;
    LiveInstaller& operator=(const LiveInstaller&) = delete;

    bool start(std::string& error);
    InstallStatus status() const;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace y4hr::deployment
