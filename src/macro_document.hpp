#pragma once

#include <filesystem>
#include <string>

#include <nlohmann/json.hpp>

namespace y4hr::macro {

struct ReadResult {
    bool success = false;
    std::string content;
    std::string error;
};

bool writeDocument(const std::filesystem::path& path, const nlohmann::json& document);
ReadResult readDocument(const std::filesystem::path& path, bool migrateLegacy,
                        const std::string& applicationVersion);

}
