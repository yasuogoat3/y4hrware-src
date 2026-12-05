#include "macro_document.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

long long nowEpochMilliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

bool validMacroShape(const nlohmann::json& document) {
    return document.is_object() && document.contains("name") && document["name"].is_string() &&
        document.contains("command") && document["command"].is_string();
}

bool validY4hrDocument(const nlohmann::json& document, std::string& error) {
    if (!validMacroShape(document)) {
        error = "Y4hr macro has an invalid document shape";
        return false;
    }
    if (!document.contains("format") || !document["format"].is_string() ||
        document["format"] != "y4hr-macro" ||
        !document.contains("schemaVersion") || !document["schemaVersion"].is_number_integer() ||
        document["schemaVersion"] != 1) {
        error = "Y4hr macro format version is unsupported";
        return false;
    }
    if (!document.contains("trigger_key") || !document["trigger_key"].is_number_integer() ||
        document["trigger_key"].get<int>() < 0 || document["trigger_key"].get<int>() > 255 ||
        !document.contains("enabled") || !document["enabled"].is_boolean() ||
        !document.contains("execution_mode") || !document["execution_mode"].is_string()) {
        error = "Y4hr macro is missing required fields";
        return false;
    }
    const auto executionMode = document["execution_mode"].get<std::string>();
    if (executionMode != "once" && executionMode != "hold" && executionMode != "loop") {
        error = "Y4hr macro has an unsupported execution mode";
        return false;
    }
    if ((document.contains("description") &&
            (!document["description"].is_string() || document["description"].get<std::string>().size() > 1000)) ||
        (document.contains("tags") &&
            (!document["tags"].is_array() || document["tags"].size() > 32 ||
             !std::all_of(document["tags"].begin(), document["tags"].end(), [](const auto& tag) {
                 return tag.is_string() && tag.get<std::string>().size() <= 64;
             }))) ||
        (document.contains("createdAt") && !document["createdAt"].is_number_integer()) ||
        (document.contains("modifiedAt") && !document["modifiedAt"].is_number_integer()) ||
        (document.contains("applicationVersion") && !document["applicationVersion"].is_string())) {
        error = "Y4hr macro metadata is invalid";
        return false;
    }
    return true;
}

}

bool y4hr::macro::writeDocument(const std::filesystem::path& path,
                                const nlohmann::json& document) {
    static std::atomic<unsigned long long> sequence{0};
    const auto pending = std::filesystem::path(
        path.string() + ".tmp." + std::to_string(++sequence));
    {
        std::ofstream output(pending, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        const std::string contents = document.dump(2) + "\n";
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        output.flush();
        if (!output.good()) {
            std::error_code ignored;
            std::filesystem::remove(pending, ignored);
            return false;
        }
    }
    try {
        std::ifstream verification(pending, std::ios::binary);
        if (nlohmann::json::parse(verification) != document) {
            std::error_code ignored;
            std::filesystem::remove(pending, ignored);
            return false;
        }
    } catch (const std::exception&) {
        std::error_code ignored;
        std::filesystem::remove(pending, ignored);
        return false;
    }
#ifdef _WIN32
    if (MoveFileExW(pending.c_str(), path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
#else
    std::error_code renameError;
    std::filesystem::rename(pending, path, renameError);
    if (!renameError) return true;
#endif
    std::error_code ignored;
    std::filesystem::remove(pending, ignored);
    return false;
}

y4hr::macro::ReadResult y4hr::macro::readDocument(
    const std::filesystem::path& path, bool migrateLegacy, const std::string& applicationVersion) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    std::ostringstream buffer;
    buffer << input.rdbuf();
    std::string content = buffer.str();
    if (content.empty()) return {false, {}, "Macro document is empty"};

    try {
        auto document = nlohmann::json::parse(content);
        if (!validMacroShape(document)) {
            if (path.extension() == ".json") return {true, std::move(content), {}};
            return {false, {}, "Y4hr macro has an invalid document shape"};
        }
        if (path.extension() == ".y4hr") {
            std::string error;
            if (!validY4hrDocument(document, error)) return {false, {}, std::move(error)};
            return {true, std::move(content), {}};
        }
        if (path.extension() != ".json" || !migrateLegacy) return {true, std::move(content), {}};

        if (!document.contains("trigger_key")) document["trigger_key"] = 0;
        if (!document["trigger_key"].is_number_integer() ||
            document["trigger_key"].get<int>() < 0 || document["trigger_key"].get<int>() > 255) {
            return {true, std::move(content), "Legacy macro has an invalid trigger key and was preserved without migration"};
        }
        if (!document.contains("enabled")) document["enabled"] = true;
        if (!document["enabled"].is_boolean()) {
            return {true, std::move(content), "Legacy macro has an invalid enabled flag and was preserved without migration"};
        }
        if (!document.contains("execution_mode")) document["execution_mode"] = "once";
        if (!document["execution_mode"].is_string() ||
            (document["execution_mode"] != "once" && document["execution_mode"] != "hold" &&
             document["execution_mode"] != "loop")) {
            return {true, std::move(content), "Legacy macro has an unsupported execution mode and was preserved without migration"};
        }
        const auto migratedPath = path.parent_path() / (path.stem().string() + ".y4hr");
        std::error_code existsError;
        if (std::filesystem::exists(migratedPath, existsError)) {
            return {true, std::move(content), "An existing Y4hr macro was kept; legacy JSON was preserved"};
        }
        if (existsError) {
            return {true, std::move(content), "Could not check for an existing Y4hr macro; legacy JSON was preserved"};
        }
        const auto now = nowEpochMilliseconds();
        document["format"] = "y4hr-macro";
        document["schemaVersion"] = 1;
        if (!document.contains("createdAt")) document["createdAt"] = now;
        document["modifiedAt"] = now;
        document["applicationVersion"] = applicationVersion;
        std::string validationError;
        if (!validY4hrDocument(document, validationError)) {
            return {true, std::move(content), "Legacy macro could not be converted: " + validationError};
        }
        if (!writeDocument(migratedPath, document)) {
            return {true, std::move(content), "Macro migration could not be verified and written; legacy JSON was preserved"};
        }
        return {true, document.dump(2) + "\n", {}};
    } catch (const std::exception& error) {
        if (path.extension() == ".json") {
            return {true, std::move(content), std::string("Legacy macro JSON is invalid and was preserved: ") + error.what()};
        }
        return {false, {}, std::string("Y4hr macro is invalid: ") + error.what()};
    }
}
