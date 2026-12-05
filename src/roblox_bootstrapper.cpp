#include "roblox_bootstrapper.hpp"

#include <algorithm>
#include <cwctype>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <nlohmann/json.hpp>
#include <system_error>
#endif

namespace y4hr::bootstrapper {

bool isRobloxLaunchUri(std::wstring_view uri) {
    if (uri.empty() || uri.size() > 8192) return false;
    for (wchar_t ch : uri) {
        if (ch < 0x20 || ch == 0x7f || ch == L'"' || ch == L'\'' || ch == L'<' || ch == L'>')
            return false;
    }
    const auto hasScheme = [&](std::wstring_view scheme) {
        if (uri.size() < scheme.size()) return false;
        for (size_t i = 0; i < scheme.size(); ++i) {
            if (std::towlower(uri[i]) != std::towlower(scheme[i])) return false;
        }
        return true;
    };
    return hasScheme(L"roblox:") || hasScheme(L"roblox-player:");
}

std::wstring quoteWindowsArgument(std::wstring_view argument) {
    std::wstring result;
    result.reserve(argument.size() + 2);
    result.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t ch : argument) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'"') {
            result.append(backslashes * 2 + 1, L'\\');
            result.push_back(ch);
            backslashes = 0;
            continue;
        }
        result.append(backslashes, L'\\');
        backslashes = 0;
        result.push_back(ch);
    }
    result.append(backslashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

UriArgumentStatus parseRobloxUriArgument(const std::vector<std::wstring>& arguments,
                                         std::wstring& uri) {
    for (size_t i = 1; i + 1 < arguments.size(); ++i) {
        if (arguments[i] == L"--roblox-uri") {
            if (!isRobloxLaunchUri(arguments[i + 1])) return UriArgumentStatus::Invalid;
            uri = arguments[i + 1];
            return UriArgumentStatus::Valid;
        }
    }
    for (size_t i = 1; i < arguments.size(); ++i) {
        if (arguments[i] == L"--roblox-uri") return UriArgumentStatus::Invalid;
    }
    return UriArgumentStatus::None;
}

#ifdef _WIN32
namespace {

constexpr wchar_t kProtocolRoot[] = L"Software\\Classes\\";
constexpr wchar_t kBackupRoot[] = L"Software\\Y4hrware\\Bootstrapper\\ProtocolBackup\\";

struct RegistryValue {
    bool exists = false;
    DWORD type = REG_NONE;
    std::vector<BYTE> data;
};

struct ProtocolSnapshot {
    bool rootExisted = false;
    RegistryValue rootDefault;
    RegistryValue urlProtocol;
    bool iconKeyExisted = false;
    RegistryValue iconDefault;
    bool commandKeyExisted = false;
    RegistryValue commandDefault;
};

std::wstring protocolPath(const wchar_t* protocol) {
    return std::wstring(kProtocolRoot) + protocol;
}

bool readValue(HKEY root, const std::wstring& path, const wchar_t* name,
               RegistryValue& value, std::string& error) {
    DWORD type = 0;
    DWORD bytes = 0;
    LSTATUS status = RegGetValueW(root, path.c_str(), name, RRF_RT_ANY, &type, nullptr, &bytes);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) {
        value = {};
        return true;
    }
    if (status != ERROR_SUCCESS && status != ERROR_MORE_DATA) {
        error = "Could not read the existing Roblox link setting (Windows error " +
                std::to_string(status) + ").";
        return false;
    }
    value.exists = true;
    value.type = type;
    value.data.resize(bytes);
    if (bytes) {
        status = RegGetValueW(root, path.c_str(), name, RRF_RT_ANY, &type,
                              value.data.data(), &bytes);
        if (status != ERROR_SUCCESS) {
            error = "Could not back up the existing Roblox link setting (Windows error " +
                    std::to_string(status) + ").";
            return false;
        }
        value.data.resize(bytes);
    }
    return true;
}

bool keyExists(HKEY root, const std::wstring& path) {
    HKEY key = nullptr;
    const LSTATUS status = RegOpenKeyExW(root, path.c_str(), 0, KEY_QUERY_VALUE, &key);
    if (key) RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool writeValue(HKEY root, const std::wstring& path, const wchar_t* name,
                const RegistryValue& value, std::string& error) {
    if (!value.exists) {
        HKEY key = nullptr;
        const LSTATUS openStatus = RegOpenKeyExW(root, path.c_str(), 0, KEY_SET_VALUE, &key);
        if (openStatus == ERROR_FILE_NOT_FOUND || openStatus == ERROR_PATH_NOT_FOUND) return true;
        if (openStatus != ERROR_SUCCESS) {
            error = "Could not restore a Roblox link setting (Windows error " +
                    std::to_string(openStatus) + ").";
            return false;
        }
        const LSTATUS status = RegDeleteValueW(key, name ? name : L"");
        RegCloseKey(key);
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
            error = "Could not remove a Y4hrware Roblox link setting (Windows error " +
                    std::to_string(status) + ").";
            return false;
        }
        return true;
    }
    HKEY key = nullptr;
    DWORD disposition = 0;
    const LSTATUS createStatus = RegCreateKeyExW(root, path.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &key, &disposition);
    if (createStatus != ERROR_SUCCESS) {
        error = "Could not restore a Roblox link setting (Windows error " +
                std::to_string(createStatus) + ").";
        return false;
    }
    const BYTE* data = value.data.empty() ? nullptr : value.data.data();
    const LSTATUS status = RegSetValueExW(key, name, 0, value.type, data,
                                          static_cast<DWORD>(value.data.size()));
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        error = "Could not restore a Roblox link setting (Windows error " +
                std::to_string(status) + ").";
        return false;
    }
    return true;
}

bool writeString(HKEY root, const std::wstring& path, const wchar_t* name,
                 const std::wstring& value, std::string& error) {
    HKEY key = nullptr;
    DWORD disposition = 0;
    const LSTATUS createStatus = RegCreateKeyExW(root, path.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &key, &disposition);
    if (createStatus != ERROR_SUCCESS) {
        error = "Could not register Roblox link handling (Windows error " +
                std::to_string(createStatus) + ").";
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LSTATUS status = RegSetValueExW(key, name, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        error = "Could not register Roblox link handling (Windows error " +
                std::to_string(status) + ").";
        return false;
    }
    return true;
}

bool snapshotProtocol(const wchar_t* protocol, ProtocolSnapshot& snapshot,
                     std::string& error) {
    const std::wstring root = protocolPath(protocol);
    const std::wstring icon = root + L"\\DefaultIcon";
    const std::wstring command = root + L"\\shell\\open\\command";
    snapshot.rootExisted = keyExists(HKEY_CURRENT_USER, root);
    snapshot.iconKeyExisted = keyExists(HKEY_CURRENT_USER, icon);
    snapshot.commandKeyExisted = keyExists(HKEY_CURRENT_USER, command);
    return readValue(HKEY_CURRENT_USER, root, nullptr, snapshot.rootDefault, error) &&
           readValue(HKEY_CURRENT_USER, root, L"URL Protocol", snapshot.urlProtocol, error) &&
           readValue(HKEY_CURRENT_USER, icon, nullptr, snapshot.iconDefault, error) &&
           readValue(HKEY_CURRENT_USER, command, nullptr, snapshot.commandDefault, error);
}

nlohmann::json valueToJson(const RegistryValue& value) {
    return nlohmann::json{{"exists", value.exists}, {"type", value.type},
                          {"data", value.data}};
}

RegistryValue valueFromJson(const nlohmann::json& value) {
    RegistryValue result;
    result.exists = value.value("exists", false);
    result.type = value.value("type", static_cast<DWORD>(REG_NONE));
    if (value.contains("data") && value["data"].is_array()) {
        for (const auto& byte : value["data"]) {
            if (byte.is_number_unsigned()) result.data.push_back(static_cast<BYTE>(byte.get<unsigned>()));
            else if (byte.is_number_integer()) result.data.push_back(static_cast<BYTE>(byte.get<int>()));
        }
    }
    return result;
}

RegistryValue stringRegistryValue(const std::wstring& value) {
    RegistryValue result;
    result.exists = true;
    result.type = REG_SZ;
    const auto* begin = reinterpret_cast<const BYTE*>(value.c_str());
    result.data.assign(begin, begin + (value.size() + 1) * sizeof(wchar_t));
    return result;
}

bool sameRegistryValue(const RegistryValue& left, const RegistryValue& right) {
    return left.exists == right.exists && (!left.exists ||
        (left.type == right.type && left.data == right.data));
}

bool restoreIfUnchanged(const std::wstring& path, const wchar_t* name,
                        const RegistryValue& installed, const RegistryValue& previous,
                        std::string& error) {
    RegistryValue current;
    if (!readValue(HKEY_CURRENT_USER, path, name, current, error)) return false;
    if (!sameRegistryValue(current, installed)) return true;
    return writeValue(HKEY_CURRENT_USER, path, name, previous, error);
}

bool deleteKeyIfEmpty(const std::wstring& path, std::string& error) {
    HKEY key = nullptr;
    const LSTATUS openStatus = RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0,
        KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS, &key);
    if (openStatus == ERROR_FILE_NOT_FOUND || openStatus == ERROR_PATH_NOT_FOUND) return true;
    if (openStatus != ERROR_SUCCESS) {
        error = "Could not inspect a restored Roblox link setting (Windows error " +
                std::to_string(openStatus) + ").";
        return false;
    }
    DWORD subkeyCount = 0;
    DWORD valueCount = 0;
    const LSTATUS queryStatus = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr,
        &subkeyCount, nullptr, nullptr, &valueCount, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(key);
    if (queryStatus != ERROR_SUCCESS) {
        error = "Could not inspect a restored Roblox link setting (Windows error " +
                std::to_string(queryStatus) + ").";
        return false;
    }
    if (subkeyCount || valueCount) return true;
    const LSTATUS deleteStatus = RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
    if (deleteStatus == ERROR_SUCCESS || deleteStatus == ERROR_FILE_NOT_FOUND ||
        deleteStatus == ERROR_PATH_NOT_FOUND) return true;
    error = "Could not remove an empty Roblox link setting (Windows error " +
            std::to_string(deleteStatus) + ").";
    return false;
}

nlohmann::json snapshotToJson(const ProtocolSnapshot& snapshot) {
    return nlohmann::json{
        {"rootExisted", snapshot.rootExisted},
        {"rootDefault", valueToJson(snapshot.rootDefault)},
        {"urlProtocol", valueToJson(snapshot.urlProtocol)},
        {"iconKeyExisted", snapshot.iconKeyExisted},
        {"iconDefault", valueToJson(snapshot.iconDefault)},
        {"commandKeyExisted", snapshot.commandKeyExisted},
        {"commandDefault", valueToJson(snapshot.commandDefault)}
    };
}

ProtocolSnapshot snapshotFromJson(const nlohmann::json& json) {
    ProtocolSnapshot snapshot;
    snapshot.rootExisted = json.value("rootExisted", false);
    snapshot.rootDefault = valueFromJson(json.value("rootDefault", nlohmann::json::object()));
    snapshot.urlProtocol = valueFromJson(json.value("urlProtocol", nlohmann::json::object()));
    snapshot.iconKeyExisted = json.value("iconKeyExisted", false);
    snapshot.iconDefault = valueFromJson(json.value("iconDefault", nlohmann::json::object()));
    snapshot.commandKeyExisted = json.value("commandKeyExisted", false);
    snapshot.commandDefault = valueFromJson(json.value("commandDefault", nlohmann::json::object()));
    return snapshot;
}

bool saveBackup(const wchar_t* protocol, const ProtocolSnapshot& snapshot, std::string& error) {
    const std::wstring path = std::wstring(kBackupRoot) + protocol;
    HKEY key = nullptr;
    DWORD disposition = 0;
    const LSTATUS createStatus = RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &key, &disposition);
    if (createStatus != ERROR_SUCCESS) {
        error = "Could not safely back up the current Roblox link handler (Windows error " +
                std::to_string(createStatus) + ").";
        return false;
    }
    const auto removeIncompleteBackupKey = [&]() {
        if (disposition != REG_CREATED_NEW_KEY) return;
        const LSTATUS cleanupStatus = RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
        if (cleanupStatus != ERROR_SUCCESS && cleanupStatus != ERROR_FILE_NOT_FOUND &&
            cleanupStatus != ERROR_PATH_NOT_FOUND) {
            error += " The incomplete backup key could not be removed (Windows error " +
                     std::to_string(cleanupStatus) + ").";
        }
    };
    const std::string json = snapshotToJson(snapshot).dump();
    const int wideCount = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, json.c_str(),
                                               static_cast<int>(json.size()), nullptr, 0);
    if (!wideCount) {
        RegCloseKey(key);
        error = "Could not encode the Roblox link handler backup.";
        removeIncompleteBackupKey();
        return false;
    }
    std::wstring wideJson(static_cast<size_t>(wideCount), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, json.c_str(),
                            static_cast<int>(json.size()), wideJson.data(), wideCount) != wideCount) {
        RegCloseKey(key);
        error = "Could not encode the Roblox link handler backup.";
        removeIncompleteBackupKey();
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((wideJson.size() + 1) * sizeof(wchar_t));
    const LSTATUS status = RegSetValueExW(key, L"Snapshot", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(wideJson.c_str()), bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        error = "Could not save the Roblox link handler backup (Windows error " +
                std::to_string(status) + ").";
        removeIncompleteBackupKey();
        return false;
    }
    return true;
}

bool loadBackup(const wchar_t* protocol, ProtocolSnapshot& snapshot) {
    const std::wstring path = std::wstring(kBackupRoot) + protocol;
    DWORD bytes = 0;
    DWORD type = 0;
    LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, path.c_str(), L"Snapshot",
                                   RRF_RT_REG_SZ, &type, nullptr, &bytes);
    if (status != ERROR_SUCCESS || bytes < sizeof(wchar_t)) return false;
    std::wstring wideJson(bytes / sizeof(wchar_t), L'\0');
    status = RegGetValueW(HKEY_CURRENT_USER, path.c_str(), L"Snapshot",
                          RRF_RT_REG_SZ, &type, wideJson.data(), &bytes);
    if (status != ERROR_SUCCESS) return false;
    while (!wideJson.empty() && wideJson.back() == L'\0') wideJson.pop_back();
    const int utf8Count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wideJson.c_str(),
                                               static_cast<int>(wideJson.size()), nullptr, 0,
                                               nullptr, nullptr);
    if (!utf8Count) return false;
    std::string json(static_cast<size_t>(utf8Count), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wideJson.c_str(),
                        static_cast<int>(wideJson.size()), json.data(), utf8Count,
                        nullptr, nullptr);
    try {
        snapshot = snapshotFromJson(nlohmann::json::parse(json));
        return true;
    } catch (...) {
        return false;
    }
}

bool readDefaultString(HKEY root, const std::wstring& path, std::wstring& value) {
    DWORD chars = 0;
    DWORD type = 0;
    LSTATUS status = RegGetValueW(root, path.c_str(), nullptr, RRF_RT_REG_SZ,
                                  &type, nullptr, &chars);
    if (status != ERROR_SUCCESS || chars < sizeof(wchar_t)) return false;
    value.assign(chars / sizeof(wchar_t), L'\0');
    status = RegGetValueW(root, path.c_str(), nullptr, RRF_RT_REG_SZ,
                          &type, value.data(), &chars);
    if (status != ERROR_SUCCESS) return false;
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return true;
}

bool commandBelongsToY4hrware(std::wstring_view command) {
    constexpr std::wstring_view suffix = L" --roblox-uri \"%1\"";
    if (command.size() <= suffix.size() ||
        command.substr(command.size() - suffix.size()) != suffix ||
        command.front() != L'"') return false;
    const size_t closingQuote = command.find(L'"', 1);
    if (closingQuote == std::wstring_view::npos) return false;
    const std::filesystem::path executable(command.substr(1, closingQuote - 1));
    return _wcsicmp(executable.filename().c_str(), L"Y4hrware.exe") == 0;
}

bool protocolMatchesY4hrware(const wchar_t* protocol, std::wstring_view expectedCommand = {}) {
    std::wstring current;
    if (!readDefaultString(HKEY_CURRENT_USER,
            protocolPath(protocol) + L"\\shell\\open\\command", current)) return false;
    return expectedCommand.empty() ? commandBelongsToY4hrware(current) : current == expectedCommand;
}

bool restoreProtocol(const wchar_t* protocol, const ProtocolSnapshot& snapshot,
                     std::string& error) {
    std::wstring currentCommandText;
    const bool currentCommandManaged =
        readDefaultString(HKEY_CURRENT_USER,
            protocolPath(protocol) + L"\\shell\\open\\command", currentCommandText) &&
        commandBelongsToY4hrware(currentCommandText);
    const std::wstring root = protocolPath(protocol);
    const std::wstring icon = root + L"\\DefaultIcon";
    const std::wstring command = root + L"\\shell\\open\\command";
    if (currentCommandManaged) {
        const size_t closingQuote = currentCommandText.find(L'"', 1);
        if (currentCommandText.empty() || currentCommandText.front() != L'"' ||
            closingQuote == std::wstring::npos) {
            error = "The current Roblox link handler command is invalid; no registry values were changed.";
            return false;
        }
        RegistryValue currentCommand;
        RegistryValue currentIcon;
        if (!readValue(HKEY_CURRENT_USER, command, nullptr, currentCommand, error) ||
            !readValue(HKEY_CURRENT_USER, icon, nullptr, currentIcon, error)) return false;
        const std::filesystem::path executable(currentCommandText.substr(1, closingQuote - 1));
        const RegistryValue installedIcon = stringRegistryValue(quoteWindowsArgument(executable.native()));
        if (!restoreIfUnchanged(command, nullptr, currentCommand, snapshot.commandDefault, error) ||
            (sameRegistryValue(currentIcon, installedIcon) &&
             !restoreIfUnchanged(icon, nullptr, currentIcon, snapshot.iconDefault, error))) return false;
    }
    if (!restoreIfUnchanged(root, L"URL Protocol", stringRegistryValue(L""),
                            snapshot.urlProtocol, error) ||
        !restoreIfUnchanged(root, nullptr, stringRegistryValue(L"URL:Roblox Protocol"),
                            snapshot.rootDefault, error)) return false;
    if (!snapshot.commandKeyExisted &&
        !deleteKeyIfEmpty(root + L"\\shell\\open\\command", error)) return false;
    if (!snapshot.iconKeyExisted && !deleteKeyIfEmpty(icon, error)) return false;
    if (!snapshot.rootExisted) {
        if (!deleteKeyIfEmpty(root + L"\\shell\\open", error) ||
            !deleteKeyIfEmpty(root + L"\\shell", error) ||
            !deleteKeyIfEmpty(root, error)) return false;
    }
    return true;
}

bool getExecutablePath(std::filesystem::path& path) {
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!length || length >= buffer.size()) return false;
    buffer.resize(length);
    path = buffer;
    return true;
}

std::wstring registrationCommand(const std::filesystem::path& executable) {
    return quoteWindowsArgument(executable.native()) + L" --roblox-uri \"%1\"";
}

bool isEnabled() {
    return protocolMatchesY4hrware(L"roblox") && protocolMatchesY4hrware(L"roblox-player");
}

bool deleteBackup(const wchar_t* protocol) {
    const std::wstring path = std::wstring(kBackupRoot) + protocol;
    const LSTATUS status = RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

bool registerOneProtocol(const wchar_t* protocol, const std::filesystem::path& executable,
                         const std::wstring& commandLine, std::string& error) {
    ProtocolSnapshot snapshot;
    const std::wstring backupPath = std::wstring(kBackupRoot) + protocol;
    if (keyExists(HKEY_CURRENT_USER, backupPath)) {
        if (!loadBackup(protocol, snapshot)) {
            error = "The saved Roblox link-handler backup is invalid. It was left untouched.";
            return false;
        }
        if (!protocolMatchesY4hrware(protocol) &&
            (!snapshotProtocol(protocol, snapshot, error) || !saveBackup(protocol, snapshot, error))) {
            return false;
        }
    } else {
        if (protocolMatchesY4hrware(protocol)) {
            error = "Roblox links already point to Y4hrware, but the original Windows setting backup is missing. The link handler was left unchanged.";
            return false;
        }
        if (!snapshotProtocol(protocol, snapshot, error) ||
            !saveBackup(protocol, snapshot, error)) return false;
    }
    const std::wstring root = protocolPath(protocol);
    const std::wstring icon = root + L"\\DefaultIcon";
    const std::wstring command = root + L"\\shell\\open\\command";
    const bool written =
        writeString(HKEY_CURRENT_USER, root, nullptr, L"URL:Roblox Protocol", error) &&
        writeString(HKEY_CURRENT_USER, root, L"URL Protocol", L"", error) &&
        writeString(HKEY_CURRENT_USER, icon, nullptr, quoteWindowsArgument(executable.native()), error) &&
        writeString(HKEY_CURRENT_USER, command, nullptr, commandLine, error);
    if (written) return true;
    std::string rollbackError;
    restoreIfUnchanged(command, nullptr, stringRegistryValue(commandLine),
                       snapshot.commandDefault, rollbackError);
    restoreIfUnchanged(icon, nullptr, stringRegistryValue(quoteWindowsArgument(executable.native())),
                       snapshot.iconDefault, rollbackError);
    restoreIfUnchanged(root, L"URL Protocol", stringRegistryValue(L""),
                       snapshot.urlProtocol, rollbackError);
    restoreIfUnchanged(root, nullptr, stringRegistryValue(L"URL:Roblox Protocol"),
                       snapshot.rootDefault, rollbackError);
    if (!rollbackError.empty()) error += " " + rollbackError;
    return false;
}

std::filesystem::path latestRobloxExecutable(std::error_code& error) {
    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    if (!localAppData) {
        error = std::make_error_code(std::errc::no_such_file_or_directory);
        return {};
    }
    const std::filesystem::path versions = std::filesystem::path(localAppData) / L"Roblox" / L"Versions";
    std::filesystem::path selected;
    std::filesystem::file_time_type latest{};
    if (!std::filesystem::exists(versions, error) || error) return {};
    for (std::filesystem::directory_iterator it(versions, error), end; it != end && !error; it.increment(error)) {
        if (!it->is_directory(error) || error) continue;
        const auto candidate = it->path() / L"RobloxPlayerBeta.exe";
        if (!std::filesystem::is_regular_file(candidate, error) || error) {
            error.clear();
            continue;
        }
        const auto writeTime = std::filesystem::last_write_time(candidate, error);
        if (error) {
            error.clear();
            continue;
        }
        if (selected.empty() || writeTime > latest) {
            selected = candidate;
            latest = writeTime;
        }
    }
    if (selected.empty() && !error) error = std::make_error_code(std::errc::no_such_file_or_directory);
    return selected;
}

std::string windowsError(const char* action, DWORD code) {
    return std::string(action) + " (Windows error " + std::to_string(code) + ").";
}

}

ProtocolHandlerStatus getProtocolHandlerStatus() {
    ProtocolHandlerStatus status;
    status.enabled = isEnabled();
    status.ownedByY4hrware =
        protocolMatchesY4hrware(L"roblox") || protocolMatchesY4hrware(L"roblox-player");
    std::filesystem::path executable;
    if (getExecutablePath(executable)) {
        const std::wstring expected = registrationCommand(executable);
        status.currentExecutable =
            protocolMatchesY4hrware(L"roblox", expected) &&
            protocolMatchesY4hrware(L"roblox-player", expected);
    }
    return status;
}

bool setProtocolHandlerEnabled(bool enabled, const std::filesystem::path& executable,
                               std::string& error) {
    if (enabled) {
        const std::wstring command = registrationCommand(executable);
        if (!registerOneProtocol(L"roblox", executable, command, error)) return false;
        if (!registerOneProtocol(L"roblox-player", executable, command, error)) {
            ProtocolSnapshot snapshot;
            if (loadBackup(L"roblox", snapshot))
                restoreProtocol(L"roblox", snapshot, error);
            return false;
        }
        DWORD_PTR ignored = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                            reinterpret_cast<LPARAM>(L"Software\\Classes"),
                            SMTO_ABORTIFHUNG, 2000, &ignored);
        return true;
    }

    ProtocolSnapshot playerSnapshot;
    ProtocolSnapshot legacySnapshot;
    const bool hasPlayer = loadBackup(L"roblox-player", playerSnapshot);
    const bool hasLegacy = loadBackup(L"roblox", legacySnapshot);
    if ((protocolMatchesY4hrware(L"roblox-player") && !hasPlayer) ||
        (protocolMatchesY4hrware(L"roblox") && !hasLegacy)) {
        error = "Y4hrware owns a Roblox link setting but its saved original could not be found. The current setting was left unchanged.";
        return false;
    }
    if (hasPlayer && !restoreProtocol(L"roblox-player", playerSnapshot, error)) return false;
    if (hasLegacy && !restoreProtocol(L"roblox", legacySnapshot, error)) return false;
    if (hasPlayer && !deleteBackup(L"roblox-player")) {
        error = "Roblox links were restored, but Y4hrware could not remove its backup.";
        return false;
    }
    if (hasLegacy && !deleteBackup(L"roblox")) {
        error = "Roblox links were restored, but Y4hrware could not remove its backup.";
        return false;
    }
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"Software\\Classes"),
                        SMTO_ABORTIFHUNG, 2000, &ignored);
    return true;
}

bool launchRobloxUri(std::wstring_view uri, std::string& error) {
    if (!isRobloxLaunchUri(uri)) {
        error = "The Roblox link is invalid or uses an unsupported format.";
        return false;
    }
    std::error_code fsError;
    const std::filesystem::path executable = latestRobloxExecutable(fsError);
    if (executable.empty()) {
        error = "No Roblox Player installation was found. Install or update Roblox, then try again.";
        return false;
    }
    std::wstring commandLine = quoteWindowsArgument(executable.native());
    commandLine.push_back(L' ');
    commandLine += quoteWindowsArgument(uri);
    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const std::wstring workingDirectory = executable.parent_path().native();
    if (!CreateProcessW(executable.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT, nullptr, workingDirectory.c_str(),
                        &startup, &process)) {
        error = windowsError("Windows could not start Roblox", GetLastError());
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}
#endif

}
