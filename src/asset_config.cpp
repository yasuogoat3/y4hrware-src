#include "asset_proxy.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>
#include <unordered_map>

#ifdef _WIN32
#include <shobjidl.h>
#include <objbase.h>
#include <windows.h>
#endif

namespace y4hr::assets {
namespace {

using json = nlohmann::json;

bool validAssetId(const std::string& value) {
    return !value.empty() && value.size() <= 20 &&
           std::all_of(value.begin(), value.end(), [](unsigned char ch) {
               return std::isdigit(ch) != 0;
           });
}

std::string lowerExtension(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return extension;
}

bool atomicWrite(const std::filesystem::path& path, const std::string& contents,
                std::string& error) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        error = "Could not create the asset settings directory: " + ec.message();
        return false;
    }
    const auto pending = path.wstring() + L".new";
    {
        std::ofstream output(pending, std::ios::binary | std::ios::trunc);
        if (!output || !(output.write(contents.data(), static_cast<std::streamsize>(contents.size())))) {
            error = "Could not write asset settings.";
            return false;
        }
        output.flush();
        if (!output) {
            error = "Could not flush asset settings.";
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(pending.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "Could not atomically replace asset settings (Windows error " +
                std::to_string(GetLastError()) + ").";
        std::filesystem::remove(pending, ec);
        return false;
    }
#else
    std::filesystem::rename(pending, path, ec);
    if (ec) {
        error = "Could not atomically replace asset settings: " + ec.message();
        std::filesystem::remove(pending, ec);
        return false;
    }
#endif
    return true;
}

bool validate(const Configuration& configuration, std::string& error) {
    if (configuration.replacements.size() > 500) {
        error = "A maximum of 500 asset replacements is allowed.";
        return false;
    }
    if (configuration.enabled && configuration.replacements.empty()) {
        error = "Add at least one asset replacement before enabling the proxy.";
        return false;
    }
    std::set<std::string> ids;
    for (const auto& replacement : configuration.replacements) {
        if (!validAssetId(replacement.assetId)) {
            error = "Asset IDs must contain 1 to 20 digits.";
            return false;
        }
        if (replacement.group.size() > 80) {
            error = "Asset replacement group names must be 80 characters or fewer.";
            return false;
        }
        if (replacement.assetTypeId != 0 &&
            !isSupportedAssetType(replacement.assetTypeId)) {
            error = "The selected Roblox asset type is unsupported or is audio.";
            return false;
        }
        if (!replacement.file.empty() &&
            !isSupportedReplacementFile(replacement.file)) {
            error = "A replacement file is missing, too large, or has an audio extension.";
            return false;
        }
        if (!ids.insert(replacement.assetId).second) {
            error = "Each Roblox asset ID can only have one replacement.";
            return false;
        }
    }
    return true;
}

}

std::filesystem::path stateDirectory() {
#ifdef _WIN32
    if (const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA")) {
        if (*localAppData) return std::filesystem::path(localAppData) / L"Y4hrware" / L"asset-proxy";
    }
#else
    if (const char* home = std::getenv("HOME")) {
        if (*home) return std::filesystem::path(home) / ".local" / "share" / "Y4hrware" / "asset-proxy";
    }
#endif
    return std::filesystem::temp_directory_path() / "Y4hrware" / "asset-proxy";
}

bool isSupportedAssetType(int assetTypeId) {
    return assetTypeId >= 1 && assetTypeId <= 73 && assetTypeId != 3;
}

bool isSupportedReplacementFile(const std::filesystem::path& path) {
    static const std::set<std::string> audioExtensions{
        ".aac", ".aiff", ".flac", ".m4a", ".mp3", ".ogg", ".opus", ".wav", ".wma"
    };
    std::error_code ec;
    if (!path.is_absolute() || !std::filesystem::is_regular_file(path, ec) || ec) return false;
    const auto bytes = std::filesystem::file_size(path, ec);
    return !ec && bytes > 0 && bytes <= 128ull * 1024ull * 1024ull &&
           audioExtensions.count(lowerExtension(path)) == 0;
}

std::string configurationJson(const Configuration& configuration) {
    json output;
    output["enabled"] = configuration.enabled;
    output["replacements"] = json::array();
    for (const auto& replacement : configuration.replacements) {
        output["replacements"].push_back({
            {"assetId", replacement.assetId},
            {"assetTypeId", replacement.assetTypeId},
            {"file", replacement.file.u8string()},
            {"group", replacement.group}
        });
    }
    return output.dump(2);
}

bool parseConfiguration(const std::string& text, Configuration& configuration,
                        std::string& error) {
    try {
        const auto parsed = json::parse(text);
        if (!parsed.is_object()) {
            error = "Asset settings must be a JSON object.";
            return false;
        }
        Configuration candidate;
        candidate.enabled = parsed.value("enabled", false);
        const auto items = parsed.value("replacements", json::array());
        if (!items.is_array()) {
            error = "The asset replacement list is invalid.";
            return false;
        }
        for (const auto& item : items) {
            if (!item.is_object() || !item.contains("assetId") ||
                !item["assetId"].is_string() || !item.contains("assetTypeId") ||
                !item["assetTypeId"].is_number_integer() || !item.contains("file") ||
                !item["file"].is_string() ||
                (item.contains("group") && !item["group"].is_string())) {
                error = "An asset replacement entry is incomplete.";
                return false;
            }
            candidate.replacements.push_back({
                item["assetId"].get<std::string>(),
                item["assetTypeId"].get<int>(),
                std::filesystem::u8path(item["file"].get<std::string>()),
                item.value("group", std::string{})
            });
        }
        if (!validate(candidate, error)) return false;
        configuration = std::move(candidate);
        return true;
    } catch (const std::exception& exception) {
        error = std::string("Could not parse asset settings: ") + exception.what();
        return false;
    }
}

Configuration loadConfiguration(const std::filesystem::path& directory) {
    Configuration configuration;
    std::string error;
    loadConfiguration(directory, configuration, error);
    return configuration;
}

bool loadConfiguration(const std::filesystem::path& directory,
                       Configuration& configuration, std::string& error) {
    const auto path = directory / L"config.json";
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        if (std::filesystem::exists(path)) {
            error = "Asset settings exist but could not be opened.";
            return false;
        }
        configuration = {};
        return true;
    }
    std::ostringstream contents;
    contents << input.rdbuf();
    if (!input.good() && !input.eof()) {
        error = "Asset settings could not be read completely.";
        return false;
    }
    return parseConfiguration(contents.str(), configuration, error);
}

bool saveConfiguration(const std::filesystem::path& directory,
                       const Configuration& configuration, std::string& error) {
    if (!validate(configuration, error)) return false;
    return atomicWrite(directory / L"config.json", configurationJson(configuration), error);
}

#ifdef _WIN32
bool launchWorker(const std::filesystem::path& executable,
                  const std::filesystem::path& directory,
                  DWORD parentProcessId, std::string& error) {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        error = "Could not create the local asset proxy directory: " + ec.message();
        return false;
    }
    std::wstring command = L"\"" + executable.wstring() + L"\" " +
                           std::to_wstring(parentProcessId);
    std::vector<wchar_t> writable(command.begin(), command.end());
    writable.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), writable.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                        executable.parent_path().c_str(), &startup, &process)) {
        error = "Could not start the background asset proxy worker (Windows error " +
                std::to_string(GetLastError()) + ").";
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

std::string workerStatusJson(const std::filesystem::path& directory) {
    const auto path = directory / L"status.json";
    std::ifstream input(path, std::ios::binary);
    if (!input) return R"({"enabled":false,"ready":false,"port":0,"playerActive":false,"message":"Proxy worker is not running."})";
    try {
        const auto status = json::parse(input);
        return status.is_object() ? status.dump() :
            R"({"enabled":false,"ready":false,"port":0,"playerActive":false,"message":"Invalid proxy status."})";
    } catch (...) {
        return R"({"enabled":false,"ready":false,"port":0,"playerActive":false,"message":"Proxy status could not be read."})";
    }
}

bool chooseReplacementFile(std::filesystem::path& path, std::string& error) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = SUCCEEDED(initialized);
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) {
        error = "Could not initialize the Windows file picker.";
        return false;
    }

    IFileOpenDialog* dialog = nullptr;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&dialog));
    if (SUCCEEDED(result)) {
        DWORD options = 0;
        result = dialog->GetOptions(&options);
        if (SUCCEEDED(result)) result = dialog->SetOptions(options | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
        COMDLG_FILTERSPEC filters[] = {
            {L"Supported non-audio assets", L"*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.mesh;*.rbxm;*.rbxmx;*.anim;*.json;*.obj;*.txt"},
            {L"All files", L"*.*"}
        };
        if (SUCCEEDED(result)) result = dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
        if (SUCCEEDED(result)) result = dialog->Show(nullptr);
        if (SUCCEEDED(result)) {
            IShellItem* item = nullptr;
            result = dialog->GetResult(&item);
            if (SUCCEEDED(result)) {
                PWSTR selected = nullptr;
                result = item->GetDisplayName(SIGDN_FILESYSPATH, &selected);
                if (SUCCEEDED(result) && selected) {
                    path = selected;
                    CoTaskMemFree(selected);
                }
                item->Release();
            }
        }
        dialog->Release();
    }
    if (uninitialize) CoUninitialize();
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return false;
    if (FAILED(result)) {
        error = "The Windows file picker could not select a replacement file.";
        return false;
    }
    if (!isSupportedReplacementFile(path)) {
        path.clear();
        error = "Choose a non-empty file no larger than 128 MiB; audio files are not accepted.";
        return false;
    }
    return true;
}

bool chooseConfigurationImportFile(std::filesystem::path& path, std::string& error) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = SUCCEEDED(initialized);
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) {
        error = "Could not initialize the Windows file picker.";
        return false;
    }

    IFileOpenDialog* dialog = nullptr;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&dialog));
    if (SUCCEEDED(result)) {
        DWORD options = 0;
        result = dialog->GetOptions(&options);
        if (SUCCEEDED(result)) {
            result = dialog->SetOptions(options | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
        }
        const COMDLG_FILTERSPEC filters[] = {
            {L"JSON configuration files", L"*.json"},
            {L"All files", L"*.*"}
        };
        if (SUCCEEDED(result)) {
            result = dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
        }
        if (SUCCEEDED(result)) result = dialog->Show(nullptr);
        if (SUCCEEDED(result)) {
            IShellItem* item = nullptr;
            result = dialog->GetResult(&item);
            if (SUCCEEDED(result)) {
                PWSTR selected = nullptr;
                result = item->GetDisplayName(SIGDN_FILESYSPATH, &selected);
                if (SUCCEEDED(result) && selected) {
                    path = selected;
                    CoTaskMemFree(selected);
                }
                item->Release();
            }
        }
        dialog->Release();
    }
    if (uninitialize) CoUninitialize();
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return false;
    if (FAILED(result)) {
        error = "The Windows file picker could not select a JSON configuration.";
        return false;
    }
    return true;
}

bool importConfigurationFile(const std::filesystem::path& path,
                             Configuration& configuration, std::size_t& skippedRules,
                             std::string& error) {
    skippedRules = 0;
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(path, ec);
    if (ec || bytes == 0 || bytes > 4ull * 1024ull * 1024ull) {
        error = "The selected JSON file is empty, unreadable, or larger than 4 MiB.";
        return false;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "The selected JSON file could not be opened.";
        return false;
    }
    std::ostringstream contents;
    contents << input.rdbuf();
    if (!input.good() && !input.eof()) {
        error = "The selected JSON file could not be read completely.";
        return false;
    }

    try {
        auto imported = json::parse(contents.str());
        const bool fleasionFormat =
            (imported.is_object() && imported.contains("replacement_rules")) ||
            (imported.is_array() && !imported.empty() &&
             imported.front().is_object() && !imported.front().contains("file"));
        if (fleasionFormat) {
            const json rules = imported.is_array()
                ? imported
                : imported["replacement_rules"];
            if (!rules.is_array()) {
                error = "The Fleasion replacement_rules field must be a JSON array.";
                return false;
            }

            json replacements = json::array();
            std::unordered_map<std::string, std::size_t> replacementIndexes;
            const auto appendRule = [&](const auto& self, const json& rule,
                                        const std::string& parentGroup) -> bool {
                if (!rule.is_object()) {
                    ++skippedRules;
                    return true;
                }
                const auto type = rule.find("type");
                if (type != rule.end() && type->is_string() &&
                    type->get<std::string>() == "group") {
                    const auto children = rule.find("children");
                    if (children == rule.end() || !children->is_array()) {
                        error = "A Fleasion rule group has an invalid children list.";
                        return false;
                    }
                    std::string group = parentGroup;
                    const auto name = rule.find("name");
                    if (name != rule.end() && name->is_string() &&
                        !name->get<std::string>().empty()) {
                        if (!group.empty()) group += " / ";
                        group += name->get<std::string>();
                    }
                    for (const auto& child : *children) {
                        if (!self(self, child, group)) return false;
                    }
                    return true;
                }
                const auto enabled = rule.find("enabled");
                if (enabled != rule.end() && !enabled->is_boolean()) {
                    ++skippedRules;
                    return true;
                }
                if (enabled != rule.end() && !enabled->get<bool>()) {
                    ++skippedRules;
                    return true;
                }
                const auto ids = rule.find("replace_ids");
                if (ids == rule.end() || !ids->is_array()) {
                    ++skippedRules;
                    return true;
                }

                std::string mode = "id";
                const auto modeValue = rule.find("mode");
                if (modeValue != rule.end()) {
                    if (!modeValue->is_string()) {
                        ++skippedRules;
                        return true;
                    }
                    mode = modeValue->get<std::string>();
                } else if (const auto remove = rule.find("remove");
                           remove != rule.end() && remove->is_boolean() &&
                           remove->get<bool>()) {
                    mode = "remove";
                }

                std::string replacementFile;
                if (mode == "local") {
                    const auto localPath = rule.find("local_path");
                    if (localPath == rule.end() || localPath->is_null()) {
                        mode = "remove";
                    } else if (!localPath->is_string()) {
                        ++skippedRules;
                        return true;
                    } else {
                        replacementFile = localPath->get<std::string>();
                        if (replacementFile.empty()) mode = "remove";
                    }
                } else if (mode == "cdn") {
                    const auto cdnUrl = rule.find("cdn_url");
                    if (cdnUrl == rule.end() || cdnUrl->is_null() ||
                        (cdnUrl->is_string() && cdnUrl->get<std::string>().empty())) {
                        mode = "remove";
                    } else if (!cdnUrl->is_string()) {
                        ++skippedRules;
                        return true;
                    } else {
                        ++skippedRules;
                        return true;
                    }
                } else if (mode == "id") {
                    const auto targetId = rule.find("with_id");
                    if (targetId != rule.end() && !targetId->is_null()) {
                        ++skippedRules;
                        return true;
                    }
                    mode = "remove";
                }
                if (mode != "local" && mode != "remove") {
                    ++skippedRules;
                    return true;
                }

                std::string group = parentGroup;
                const auto name = rule.find("name");
                if (group.empty() && name != rule.end() && name->is_string()) {
                    group = name->get<std::string>();
                }
                for (const auto& value : *ids) {
                    std::string assetId;
                    if (value.is_string()) {
                        assetId = value.get<std::string>();
                    } else if (value.is_number_unsigned()) {
                        assetId = std::to_string(value.get<std::uint64_t>());
                    } else if (value.is_number_integer()) {
                        assetId = std::to_string(value.get<std::int64_t>());
                    }
                    if (!validAssetId(assetId)) {
                        ++skippedRules;
                        continue;
                    }
                    const auto replacement = json{
                        {"assetId", std::move(assetId)},
                        {"assetTypeId", 0},
                        {"file", replacementFile},
                        {"group", group}
                    };
                    const auto replacementId = replacement["assetId"].get<std::string>();
                    const auto existing = replacementIndexes.find(replacementId);
                    if (existing == replacementIndexes.end()) {
                        replacementIndexes.emplace(replacementId, replacements.size());
                        replacements.push_back(replacement);
                    } else {
                        replacements[existing->second] = replacement;
                    }
                }
                return true;
            };

            for (const auto& rule : rules) {
                if (!appendRule(appendRule, rule, {})) return false;
            }
            imported = json{{"enabled", false}, {"replacements", std::move(replacements)}};
        } else if (imported.is_array()) {
            imported = json{{"enabled", false}, {"replacements", std::move(imported)}};
        }
        if (!imported.is_object() || !imported.contains("replacements") ||
            !imported["replacements"].is_array()) {
            error = "The JSON file must contain a replacements array.";
            return false;
        }

        for (auto& replacement : imported["replacements"]) {
            if (!replacement.is_object() || !replacement.contains("file") ||
                !replacement["file"].is_string()) {
                error = "An imported replacement is missing its local file path.";
                return false;
            }
            auto replacementPath =
                std::filesystem::u8path(replacement["file"].get<std::string>());
            const auto storedPath = replacement["file"].get<std::string>();
            if (storedPath.empty()) continue;
            if (fleasionFormat && storedPath.size() > 1 && storedPath[0] == '/' &&
                storedPath[1] != '/' && storedPath.find('\\') == std::string::npos) {
                replacementPath = std::filesystem::u8path(storedPath.substr(1));
            }
            if (replacementPath.is_relative()) {
                replacementPath = (path.parent_path() / replacementPath).lexically_normal();
                replacement["file"] = replacementPath.u8string();
            }
            if (fleasionFormat && !isSupportedReplacementFile(replacementPath)) {
                ++skippedRules;
                replacement = nullptr;
            }
        }
        if (fleasionFormat) {
            auto& replacements = imported["replacements"];
            replacements.erase(std::remove(replacements.begin(), replacements.end(),
                                           json(nullptr)),
                               replacements.end());
            if (replacements.empty()) {
                error = "No Fleasion rules could be imported. Y4hrware supports numeric local-file and removal rules; CDN URLs and ID-to-ID redirects are not supported.";
                return false;
            }
        }

        imported["enabled"] = false;
        return parseConfiguration(imported.dump(), configuration, error);
    } catch (const std::exception& exception) {
        error = std::string("Could not import asset configuration: ") + exception.what();
        return false;
    }
}
#endif

}
