#include "webview/webview.h"
#include "launcher_ui_embedded.hpp"
#include "launcher_apps_embedded.hpp"
#include "launcher_app_icons.hpp"
#include "launcher_version.hpp"
#include "settings_validation.hpp"
#include "../src/obfuscated_string.hpp"
#include "../update_security.hpp"
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <urlmon.h>
#include <dwmapi.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <stdexcept>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include <iomanip>
#include <regex>
#include <vector>
#include <atomic>
#include <algorithm>
#include <thread>
#include <nlohmann/json.hpp>

#ifdef UNICODE
#undef UNICODE
#endif

namespace fs = std::filesystem;
std::atomic<bool> g_launcherAuthorized{false};

#ifdef _WIN32
static WNDPROC g_launcherOriginalWndProc = nullptr;
static constexpr UINT WM_LAUNCHER_TRAY = WM_APP + 34;
static constexpr UINT WM_LAUNCHER_TRAY_CALLBACK = WM_APP + 35;
static HWND g_launcherWindow = nullptr;
static bool g_launcherTrayEnabled = false;

static void removeLauncherTrayIcon() {
    if (!g_launcherWindow) return;
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = g_launcherWindow;
    icon.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &icon);
}

static LRESULT CALLBACK LauncherFramelessWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_LAUNCHER_TRAY_CALLBACK &&
        (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK || lParam == WM_RBUTTONUP)) {
        removeLauncherTrayIcon();
        ShowWindow(hwnd, SW_SHOW);
        ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        return 0;
    }
    if (msg == WM_DESTROY) removeLauncherTrayIcon();
    if (msg == WM_NCCALCSIZE && wParam == TRUE) {
        return 0;
    }
    return CallWindowProc(g_launcherOriginalWndProc, hwnd, msg, wParam, lParam);
}

void hideNativeTitleBar(HWND hwnd) {
    LONG_PTR style = GetWindowLongPtr(hwnd, GWL_STYLE);
    style &= ~WS_CAPTION;
    style |= WS_THICKFRAME;
    SetWindowLongPtr(hwnd, GWL_STYLE, style);

    if (!g_launcherOriginalWndProc) {
        g_launcherOriginalWndProc = (WNDPROC)SetWindowLongPtr(hwnd, GWLP_WNDPROC, (LONG_PTR)LauncherFramelessWndProc);
    }

    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

    MARGINS m = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &m);

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}
#endif

#ifndef Y4H_LAUNCHER_VERSION
#error Y4H_LAUNCHER_VERSION must be generated from apps/apps.json.
#endif
const char kLauncherVersion[] = Y4H_LAUNCHER_VERSION;
const char kLauncherVersionMarker[] =
    "Y4H_EMBEDDED_LAUNCHER_VERSION=" Y4H_LAUNCHER_VERSION;

std::string exeDirectory() {
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    fs::path p(path);
    return p.parent_path().string();
}

std::string localInstallDir() {
    char path[MAX_PATH];
    fs::path candidate;
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
        candidate = fs::path(path) / "Y4hrware";
    } else {
        char tempPath[MAX_PATH] = {0};
        const DWORD length = GetTempPathA(MAX_PATH, tempPath);
        candidate = (length > 0 && length < MAX_PATH) ? fs::path(tempPath) / "Y4hrware" : fs::path(exeDirectory()) / "Y4hrwareData";
    }
    std::error_code ec;
    fs::create_directories(candidate, ec);
    if (!ec) {
        const fs::path probe = candidate / ".launcher-write-test";
        std::ofstream out(probe, std::ios::binary | std::ios::trunc);
        if (out) { out << '1'; out.close(); fs::remove(probe, ec); return candidate.string(); }
    }
    char tempPath[MAX_PATH] = {0};
    const DWORD length = GetTempPathA(MAX_PATH, tempPath);
    fs::path fallback = (length > 0 && length < MAX_PATH) ? fs::path(tempPath) / "Y4hrware" : fs::path(exeDirectory());
    fs::create_directories(fallback, ec);
    return fallback.string();
}

void appendLauncherSelfCheckLog(const std::string& message) {
    const fs::path directory = fs::path(localInstallDir()) / "logs";
    std::error_code ec;
    fs::create_directories(directory, ec);
    if (ec) {
        OutputDebugStringA((std::string("Could not create launcher self-check log directory: ") +
            ec.message() + "\n").c_str());
        return;
    }
    std::ofstream output(directory / "launcher-self-check.log", std::ios::app);
    if (!output) {
        OutputDebugStringA("Could not open launcher self-check log.\n");
        return;
    }
    output << "[startup] " << message << '\n';
    if (!output.good()) OutputDebugStringA("Could not write launcher self-check log.\n");
}

std::string fileRead(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return "";
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string executableFileVersion(const fs::path& executable) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(executable.c_str(), &ignored);
    if (!size) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(executable.c_str(), 0, size, data.data())) return {};
    VS_FIXEDFILEINFO* info = nullptr;
    UINT infoSize = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &infoSize) ||
        !info || infoSize < sizeof(VS_FIXEDFILEINFO)) return {};
    std::ostringstream version;
    version << HIWORD(info->dwFileVersionMS) << '.' << LOWORD(info->dwFileVersionMS) << '.'
            << HIWORD(info->dwFileVersionLS);
    return version.str();
}

bool fileWrite(const std::string& path, const std::string& contents) {
    static std::atomic<unsigned long long> writeSequence{0};
    const fs::path target(path), pending = target.string() + ".tmp." +
        std::to_string(GetCurrentProcessId()) + "." + std::to_string(++writeSequence);
    {
        std::ofstream out(pending, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.flush();
        if (!out.good()) { std::error_code ignored; fs::remove(pending, ignored); return false; }
    }
    if (MoveFileExA(pending.string().c_str(), target.string().c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    std::error_code ignored; fs::remove(pending, ignored); return false;
}

bool replaceDownloadedFile(const fs::path& pending, const fs::path& target) {
    return MoveFileExA(pending.string().c_str(), target.string().c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

fs::path sharedSettingsPath() {
    char path[MAX_PATH]{};
    fs::path directory;
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_APPDATA, nullptr, 0, path)))
        directory = fs::path(path) / "Y4hrware";
    else
        directory = fs::path(localInstallDir());
    std::error_code ignored; fs::create_directories(directory, ignored);
    return directory / "settings.json";
}

std::string jsonEscape(const std::string& input) {
    std::ostringstream oss;
    for (char c : input) {
        switch (c) {
            case '\\': oss << "\\\\"; break;
            case '"': oss << "\\\""; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default: oss << c; break;
        }
    }
    return oss.str();
}

std::string pathToFileUrl(std::string path) {
    for (char& c : path) {
        if (c == '\\') c = '/';
    }
    if (path.size() >= 2 && path[1] == ':') {
        if (path.rfind("///", 0) != 0) {
            path.insert(0, "///");
        }
    }
    return path;
}

std::string getEnvOrDefault(const char* name, const std::string& fallback) {
    char buf[1024] = {0};
    DWORD len = GetEnvironmentVariableA(name, buf, sizeof(buf));
    if (len > 0 && len < sizeof(buf)) return std::string(buf);
    return fallback;
}

bool downloadFile(const std::string& url, const fs::path& destination) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)url;
    (void)destination;
    return false;
#else
    if (url.rfind("https://", 0) != 0) return false;
    std::string destStr = destination.string();
    HRESULT hr = URLDownloadToFileA(nullptr, url.c_str(), destStr.c_str(), 0, nullptr);
    if (FAILED(hr)) return false;
    std::error_code ec;
    constexpr std::uintmax_t maxDownloadBytes = 64ULL * 1024ULL * 1024ULL;
    if (!fs::is_regular_file(destination, ec) || ec || fs::file_size(destination, ec) > maxDownloadBytes || ec) {
        fs::remove(destination, ec);
        return false;
    }
    return true;
#endif
}

bool validateLicenseSession(const std::string& token, std::string* refreshedToken = nullptr,
                            std::string* verifiedRole = nullptr) {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
    (void)token;
    (void)refreshedToken;
    (void)verifiedRole;
    return false;
#else
    if (token.empty()) return false;
    HINTERNET session = WinHttpOpen(L"Y4hrware Launcher Auth/2.2",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 5000, 5000, 7000, 7000);
    HINTERNET connection = WinHttpConnect(session, L"y4hrware.vercel.app", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST", L"/api/license/heartbeat",
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    const std::wstring wideToken(token.begin(), token.end());
    const std::wstring headers = L"Authorization: Bearer " + wideToken + L"\r\nContent-Type: application/json\r\n";
    const char body[] = "{\"client\":\"launcher\"}";
    const BOOL sent = request && WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(-1L),
        const_cast<char*>(body), static_cast<DWORD>(sizeof(body) - 1), static_cast<DWORD>(sizeof(body) - 1), 0);
    DWORD status = 0;
    std::string responseBody;
    if (sent && WinHttpReceiveResponse(request, nullptr)) {
        DWORD size = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available > 0 && responseBody.size() < 65536) {
            std::vector<char> buffer(std::min<DWORD>(available, 65536 - static_cast<DWORD>(responseBody.size())));
            DWORD read = 0;
            if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read) || read == 0) break;
            responseBody.append(buffer.data(), read);
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (status < 200 || status >= 300) return false;
    const auto payload = nlohmann::json::parse(responseBody, nullptr, false);
    if (!payload.is_object() || !payload.value("valid", false)) return false;
    if (refreshedToken && payload.contains("sessionToken") && payload["sessionToken"].is_string()) {
        *refreshedToken = payload["sessionToken"].get<std::string>();
    }
    if (verifiedRole && payload.contains("role") && payload["role"].is_string()) {
        *verifiedRole = payload["role"].get<std::string>();
    }
    return true;
#endif
}

fs::path launcherAuthPath() {
    fs::path dir(localInstallDir());
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir / "launcher.auth";
}

fs::path launcherSettingsPath() {
    return fs::path(localInstallDir()) / "launcher-settings.json";
}

nlohmann::json loadLauncherSettings() {
    const std::string content = fileRead(launcherSettingsPath().string());
    if (content.empty()) return nlohmann::json::object();
    try {
        const auto value = nlohmann::json::parse(content);
        return value.is_object() ? value : nlohmann::json::object();
    } catch (const std::exception& error) {
        OutputDebugStringA((std::string("Could not parse launcher settings: ") + error.what() + "\n").c_str());
        return nlohmann::json::object();
    }
}

bool updateLauncherAutoStart(bool enabled) {
    HKEY key = nullptr;
    const LONG opened = RegCreateKeyExA(HKEY_CURRENT_USER,
        "Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &key, nullptr);
    if (opened != ERROR_SUCCESS) return false;
    LONG result = ERROR_SUCCESS;
    if (enabled) {
        char executable[MAX_PATH]{};
        const DWORD length = GetModuleFileNameA(nullptr, executable, MAX_PATH);
        if (!length || length >= MAX_PATH) result = ERROR_PATH_NOT_FOUND;
        else {
            const std::string command = "\"" + std::string(executable, length) + "\"";
            result = RegSetValueExA(key, "Y4hrware Launcher", 0, REG_SZ,
                reinterpret_cast<const BYTE*>(command.c_str()),
                static_cast<DWORD>(command.size() + 1));
        }
    } else {
        result = RegDeleteValueA(key, "Y4hrware Launcher");
        if (result == ERROR_FILE_NOT_FOUND) result = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

bool saveLauncherSetting(const std::string& name, const nlohmann::json& value,
    std::string& error) {
    if (!y4h_launcher_settings::validateSetting(name, value, error))
        return false;
#ifdef Y4H_DISABLE_AUTO_UPDATE
    if (name == "automaticUpdates") {
        error = "Automatic updates are disabled in this test build.";
        return false;
    }
#endif
    auto settings = loadLauncherSettings();
    settings[name] = value;
    const fs::path settingsPath = launcherSettingsPath();
    if (!fileWrite(settingsPath.string(), settings.dump(2))) {
        error = "Could not write launcher settings to " + settingsPath.string() + ".";
        return false;
    }
    if (name == "launchAtStartup" && !updateLauncherAutoStart(value.get<bool>())) {
        error = "Could not update the Windows startup registry entry.";
        return false;
    }
    if (name == "minimizeToTray" && value.is_boolean()) g_launcherTrayEnabled = value.get<bool>();
    return true;
}

void minimizeLauncherWindow() {
#ifdef _WIN32
    if (!g_launcherWindow) return;
    const auto settings = loadLauncherSettings();
    g_launcherTrayEnabled = settings.value("minimizeToTray", false);
    if (!g_launcherTrayEnabled) {
        ShowWindow(g_launcherWindow, SW_MINIMIZE);
        return;
    }
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = g_launcherWindow;
    icon.uID = 1;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = WM_LAUNCHER_TRAY_CALLBACK;
    icon.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    wcscpy_s(icon.szTip, L"Y4hrware Launcher");
    if (Shell_NotifyIconW(NIM_ADD, &icon)) {
        ShowWindow(g_launcherWindow, SW_HIDE);
    }
#endif
}

bool saveRememberedLicense(const std::string& key) {
    DATA_BLOB input{static_cast<DWORD>(key.size()),
                    reinterpret_cast<BYTE*>(const_cast<char*>(key.data()))};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"Y4hrware Launcher", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
    std::ostringstream encoded;
    encoded << std::hex << std::setfill('0');
    for (DWORD i = 0; i < output.cbData; ++i) encoded << std::setw(2) << static_cast<unsigned>(output.pbData[i]);
    LocalFree(output.pbData);
    return fileWrite(launcherAuthPath().string(), encoded.str());
}

bool saveSharedLicenseSession(const std::string& token, const std::string& role) {
    if (token.empty() || role.empty()) return false;
    wchar_t* localAppData = nullptr;
    size_t localAppDataLength = 0;
    if (_wdupenv_s(&localAppData, &localAppDataLength, L"LOCALAPPDATA") != 0 ||
        !localAppData || !*localAppData) {
        std::free(localAppData);
        return false;
    }
    const fs::path directory = fs::path(localAppData) / "Y4hrware";
    std::free(localAppData);
    std::error_code directoryError;
    fs::create_directories(directory, directoryError);
    if (directoryError) return false;

    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrware.LicenseState");
    if (!mutex) return false;
    const DWORD waitResult = WaitForSingleObject(mutex, INFINITE);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return false;
    }

    const std::string plain = nlohmann::json{
        {"activated", true},
        {"username", "Discord user"},
        {"role", role},
        {"type", "discord"},
        {"activatedAt", ""},
        {"sessionToken", token}
    }.dump(2) + "\n";
    DATA_BLOB input{static_cast<DWORD>(plain.size()),
                    reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
    DATA_BLOB output{};
    const bool protectedData = CryptProtectData(&input, L"Y4hrware License", nullptr, nullptr,
        nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output) != FALSE;
    bool saved = false;
    if (protectedData) {
        std::string encrypted("Y4DP1", 5);
        encrypted.append(reinterpret_cast<const char*>(output.pbData), output.cbData);
        SecureZeroMemory(output.pbData, output.cbData);
        LocalFree(output.pbData);
        saved = fileWrite((directory / "license.dat").string(), encrypted);
        SecureZeroMemory(encrypted.data(), encrypted.size());
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return saved;
}

std::string loadRememberedLicense() {
    const std::string encoded = fileRead(launcherAuthPath().string());
    if (encoded.empty() || encoded.size() % 2) return "";
    std::vector<BYTE> bytes;
    bytes.reserve(encoded.size() / 2);
    try {
        for (size_t i = 0; i < encoded.size(); i += 2)
            bytes.push_back(static_cast<BYTE>(std::stoul(encoded.substr(i, 2), nullptr, 16)));
    } catch (...) { return ""; }
    DATA_BLOB input{static_cast<DWORD>(bytes.size()), bytes.data()};
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output)) return "";
    std::string key(reinterpret_cast<char*>(output.pbData), output.cbData);
    LocalFree(output.pbData);
    return key;
}

std::string sha256File(const fs::path& path) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectSize = 0, bytes = 0;
    std::vector<unsigned char> object;
    std::vector<unsigned char> digest(32);
    std::ifstream input(path, std::ios::binary);
    if (!input ||
        BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                          reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize), &bytes, 0) < 0) {
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
        return "";
    }
    object.resize(objectSize);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectSize, nullptr, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return "";
    }
    char buffer[64 * 1024];
    while (input) {
        input.read(buffer, sizeof(buffer));
        const auto count = input.gcount();
        if (count > 0 && BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer),
                                       static_cast<ULONG>(count), 0) < 0) {
            BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(algorithm, 0);
            return "";
        }
    }
    const bool ok = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return "";
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (unsigned char byte : digest) output << std::setw(2) << static_cast<unsigned int>(byte);
    return output.str();
}

std::string extractJsonString(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    pos = json.find_first_not_of(" \t\r\n", pos + 1);
    if (pos == std::string::npos || json[pos] != '"') return "";
    size_t start = pos + 1;
    size_t end = json.find('"', start);
    while (end != std::string::npos && json[end - 1] == '\\') {
        end = json.find('"', end + 1);
    }
    if (end == std::string::npos) return "";
    return json.substr(start, end - start);
}

struct UpdateManifest {
    std::string version;
    std::string y4hrwareExe;
    std::string sha256;
    std::string clipVersion;
    std::string clipExe;
    std::string clipSha256;
    std::string clipVersionSignatureAlgorithm;
    std::string clipVersionSignature;
    std::string launcherVersion;
    std::string launcherExe;
    std::string launcherSha256;
    std::string assetProxyExe;
    std::string assetProxySha256;
    std::string assetProxySignatureAlgorithm;
    std::string assetProxySignature;
    std::string signatureAlgorithm;
    std::string signature;
};

bool fetchRemoteManifest(UpdateManifest& manifest) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    manifest = UpdateManifest{};
    return false;
#else
#ifdef NDEBUG
    const std::string manifestUrl = "https://y4hrware.vercel.app/updates/latest.json?cache=" + std::to_string(GetTickCount64());
#else
    const std::string manifestUrl = getEnvOrDefault("Y4H_UPDATE_MANIFEST_URL", "https://y4hrware.vercel.app/updates/latest.json");
#endif
    static std::atomic<unsigned long long> manifestSequence{0};
    fs::path tempManifest = fs::temp_directory_path() /
        ("y4hrware_update_manifest_" + std::to_string(GetCurrentProcessId()) + "_" +
         std::to_string(++manifestSequence) + ".json");
    if (!downloadFile(manifestUrl, tempManifest)) {
        std::error_code ignored;
        fs::remove(tempManifest, ignored);
        return false;
    }
    std::string text = fileRead(tempManifest.string());
    std::error_code ignored;
    fs::remove(tempManifest, ignored);
    if (text.empty()) return false;
    manifest.version = extractJsonString(text, "version");
    manifest.y4hrwareExe = extractJsonString(text, "y4hrwareExe");
    manifest.sha256 = extractJsonString(text, "sha256");
    manifest.clipVersion = extractJsonString(text, "clipVersion");
    manifest.clipExe = extractJsonString(text, "clipExe");
    manifest.clipSha256 = extractJsonString(text, "clipSha256");
    manifest.clipVersionSignatureAlgorithm =
        extractJsonString(text, "clipVersionSignatureAlgorithm");
    manifest.clipVersionSignature = extractJsonString(text, "clipVersionSignature");
    manifest.launcherVersion = extractJsonString(text, "launcherVersion");
    manifest.launcherExe = extractJsonString(text, "launcherExe");
    manifest.launcherSha256 = extractJsonString(text, "launcherSha256");
    manifest.assetProxyExe = extractJsonString(text, "assetProxyExe");
    manifest.assetProxySha256 = extractJsonString(text, "assetProxySha256");
    manifest.assetProxySignatureAlgorithm = extractJsonString(text, "assetProxySignatureAlgorithm");
    manifest.assetProxySignature = extractJsonString(text, "assetProxySignature");
    manifest.signatureAlgorithm = extractJsonString(text, "signatureAlgorithm");
    manifest.signature = extractJsonString(text, "signature");
    const std::string payload = y4h_update_security::canonicalPayload(
        manifest.version, manifest.y4hrwareExe, manifest.sha256, manifest.clipExe,
        manifest.clipSha256, manifest.launcherVersion, manifest.launcherExe,
        manifest.launcherSha256, extractJsonString(text, "rollbackFromVersion"));
    std::array<std::uint64_t, 3> parsedVersion{};
    const bool coreSignatureValid = y4h_update_security::verifyManifestSignature(
               payload, manifest.signatureAlgorithm, manifest.signature) &&
           y4h_update_security::parseSemanticVersion(manifest.version, parsedVersion) &&
           manifest.y4hrwareExe == "https://y4hrware.vercel.app/updates/y4hrware.exe" &&
           manifest.clipExe == "https://y4hrware.vercel.app/updates/y4hrware-clip.exe" &&
           manifest.launcherExe == "https://y4hrware.vercel.app/updates/y4hrware-launcher.exe" &&
           manifest.sha256.size() == 64 && manifest.clipSha256.size() == 64 &&
           manifest.launcherSha256.size() == 64;
    if (!coreSignatureValid) return false;
    const bool hasClipVersion = text.find("\"clipVersion\"") != std::string::npos;
    if (hasClipVersion && !y4h_update_security::validClipManifest(
            manifest.clipVersion, manifest.clipExe, manifest.clipSha256,
            manifest.clipVersionSignatureAlgorithm, manifest.clipVersionSignature))
        return false;
    const bool hasAssetProxyManifest = !manifest.assetProxyExe.empty() ||
        !manifest.assetProxySha256.empty() || !manifest.assetProxySignature.empty();
    if (!hasAssetProxyManifest) return manifest.version != "4.1.19";
    return y4h_update_security::validAssetProxyManifest(
        manifest.version, manifest.assetProxyExe, manifest.assetProxySha256,
        manifest.assetProxySignatureAlgorithm, manifest.assetProxySignature);
#endif
}

bool isVersionNewer(const std::string& remote, const std::string& current) {
    return y4h_update_security::isSemanticVersionNewer(remote, current);
}

bool installRemoteApp(const fs::path& dest, bool installClip, std::string& errorMessage) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)dest;
    (void)installClip;
    errorMessage = "Updates are disabled in this test build.";
    return false;
#else
    UpdateManifest manifest;
    if (!fetchRemoteManifest(manifest)) {
        errorMessage = "Could not load the signed update manifest.";
        return false;
    }
    const fs::path finalExe = dest / "y4hrware.exe";
    std::array<std::uint64_t, 3> parsedVersion{};
    if (!y4h_update_security::parseSemanticVersion(manifest.version, parsedVersion)) {
        errorMessage = "The signed update has an invalid semantic version.";
        return false;
    }
    std::string installedVersion = executableFileVersion(finalExe);
    if (installedVersion.empty()) installedVersion = fileRead((dest / "version.txt").string());
    if (fs::exists(finalExe) && !isVersionNewer(manifest.version, installedVersion)) {
        errorMessage = "Update refused: only a strictly newer version may replace Y4hrware.";
        return false;
    }
    const std::string clipVersion = manifest.clipVersion.empty()
        ? manifest.version : manifest.clipVersion;
    if (installClip && fs::exists(dest / "Y4hrware Clip.exe")) {
        std::string installedClipVersion =
            executableFileVersion(dest / "Y4hrware Clip.exe");
        if (installedClipVersion.empty())
            installedClipVersion = fileRead((dest / "clip-version.txt").string());
        if (installedClipVersion.empty())
            installedClipVersion = fileRead((dest / "version.txt").string());
        if (!isVersionNewer(clipVersion, installedClipVersion)) {
            errorMessage = "Update refused: only a strictly newer version may replace Y4hrware Clip.";
            return false;
        }
    }
    std::error_code ec;
    fs::create_directories(dest, ec);
    if (ec) {
        errorMessage = "Could not create the installation folder.";
        return false;
    }
    const fs::path pendingExe = dest / "y4hrware.exe.download";
    fs::remove(pendingExe, ec);
    const std::string appDownloadUrl = manifest.y4hrwareExe + "?version=" + manifest.version + "&sha=" + manifest.sha256;
    if (!downloadFile(appDownloadUrl, pendingExe)) {
        errorMessage = "Could not download the signed Y4hrware executable.";
        return false;
    }
    const std::string actualHash = sha256File(pendingExe);
    if (actualHash.empty() || _stricmp(actualHash.c_str(), manifest.sha256.c_str()) != 0) {
        fs::remove(pendingExe, ec);
        errorMessage = "Update refused: the Y4hrware executable failed SHA-256 verification.";
        return false;
    }
    if (!manifest.assetProxyExe.empty()) {
        const fs::path finalWorker = dest /
            ("y4hrware-asset-proxy-" + manifest.version + ".exe");
        if (fs::exists(finalWorker)) {
            const std::string workerHash = sha256File(finalWorker);
            if (workerHash.empty() ||
                _stricmp(workerHash.c_str(), manifest.assetProxySha256.c_str()) != 0) {
                errorMessage = "The installed asset proxy does not match the signed release.";
                return false;
            }
        } else {
            const fs::path pendingWorker = finalWorker.string() + ".download";
            fs::remove(pendingWorker, ec);
            const std::string workerUrl = manifest.assetProxyExe + "?version=" +
                manifest.version + "&sha=" + manifest.assetProxySha256;
            if (!downloadFile(workerUrl, pendingWorker)) {
                fs::remove(pendingWorker, ec);
                errorMessage = "Could not download the asset proxy worker.";
                return false;
            }
            const std::string workerHash = sha256File(pendingWorker);
            if (workerHash.empty() ||
                _stricmp(workerHash.c_str(), manifest.assetProxySha256.c_str()) != 0) {
                fs::remove(pendingWorker, ec);
                errorMessage = "The asset proxy worker failed SHA-256 verification.";
                return false;
            }
            if (!replaceDownloadedFile(pendingWorker, finalWorker)) {
                fs::remove(pendingWorker, ec);
                errorMessage = "Could not install the asset proxy worker.";
                return false;
            }
        }
    }
    if (!replaceDownloadedFile(pendingExe, finalExe)) {
        fs::remove(pendingExe, ec);
        errorMessage = "Close Y4hrware before updating.";
        return false;
    }
    fs::create_directories(dest / "presets", ec);
    fs::create_directories(dest / "offsets", ec);
    if (!fileWrite((dest / "version.txt").string(), manifest.version)) {
        errorMessage = "Could not write version.txt.";
        return false;
    }
    if (installClip) {
        const fs::path finalClip = dest / "Y4hrware Clip.exe";
        const fs::path pendingClip = dest / "Y4hrware Clip.exe.download";
        fs::remove(pendingClip, ec);
        const std::string clipDownloadUrl = manifest.clipExe + "?version=" + clipVersion + "&sha=" + manifest.clipSha256;
        if (!downloadFile(clipDownloadUrl, pendingClip)) {
            errorMessage = "Could not download the signed Y4hrware Clip executable.";
            return false;
        }
        const std::string clipHash = sha256File(pendingClip);
        if (clipHash.empty() || _stricmp(clipHash.c_str(), manifest.clipSha256.c_str()) != 0) {
            fs::remove(pendingClip, ec);
            errorMessage = "Y4hrware Clip failed SHA-256 verification.";
            return false;
        }
        if (!replaceDownloadedFile(pendingClip, finalClip)) {
            fs::remove(pendingClip, ec);
            errorMessage = "Close Y4hrware Clip before updating.";
            return false;
        }
        if (!fileWrite((dest / "clip-version.txt").string(), clipVersion)) {
            errorMessage = "The Clip app was installed, but its version file could not be saved.";
            return false;
        }
    }
    return true;
#endif
}

bool installRemoteClip(const fs::path& dest, std::string& errorMessage) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)dest;
    errorMessage = "Updates are disabled in this test build.";
    return false;
#else
    UpdateManifest manifest;
    if (!fetchRemoteManifest(manifest)) { errorMessage = "Unable to load the update manifest."; return false; }
    const fs::path finalExe = dest / "Y4hrware Clip.exe";
    const std::string version = manifest.clipVersion.empty()
        ? manifest.version : manifest.clipVersion;
    std::string installedVersion = executableFileVersion(finalExe);
    if (installedVersion.empty())
        installedVersion = fileRead((dest / "clip-version.txt").string());
    std::array<std::uint64_t, 3> parsedVersion{};
    if (!y4h_update_security::parseSemanticVersion(version, parsedVersion) ||
        (fs::exists(finalExe) && !isVersionNewer(version, installedVersion))) {
        errorMessage = "Clip update refused: only a strictly newer signed version may replace the installed app.";
        return false;
    }
    std::error_code ec;
    fs::create_directories(dest, ec);
    if (ec) { errorMessage = "Unable to create the installation folder."; return false; }
    const fs::path pendingExe = dest / "Y4hrware Clip.exe.download";
    fs::remove(pendingExe, ec);
    const std::string url = manifest.clipExe + "?version=" + version + "&sha=" + manifest.clipSha256;
    if (!downloadFile(url, pendingExe)) { errorMessage = "Unable to download Y4hrware Clip."; return false; }
    const std::string hash = sha256File(pendingExe);
    if (hash.empty() || _stricmp(hash.c_str(), manifest.clipSha256.c_str()) != 0) {
        fs::remove(pendingExe, ec); errorMessage = "Clip installation refused: invalid SHA-256 fingerprint."; return false;
    }
    if (!replaceDownloadedFile(pendingExe, finalExe)) {
        fs::remove(pendingExe, ec); errorMessage = "Close Y4hrware Clip before updating."; return false;
    }
    return fileWrite((dest / "clip-version.txt").string(), version);
#endif
}

fs::path findAppSource();
bool copyFromSource(const fs::path& destination);

bool installRemoteOrSource(const fs::path& dest, bool installClip, std::string& errorMessage) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)dest;
    (void)installClip;
    errorMessage = "Updates are disabled in this test build.";
    return false;
#else
    if (installRemoteApp(dest, installClip, errorMessage)) {
        return true;
    }
#ifndef NDEBUG
    fs::path source = findAppSource();
    if (!source.empty() && copyFromSource(dest)) {
        return true;
    }
#endif
    return false;
#endif
}

std::string stripJsonStringArg(std::string req) {
    if (req.size() >= 2 && req.front() == '[' && req.back() == ']') {
        req = req.substr(1, req.size() - 2);
    }
    if (req.size() >= 2 && req.front() == '"' && req.back() == '"') {
        req = req.substr(1, req.size() - 2);
    }
    return req;
}

bool applyLauncherUpdateMode(int argc, char** argv) {
    if (argc < 5 || std::string(argv[1]) != "--apply-update") return false;
#ifdef Y4H_DISABLE_AUTO_UPDATE
    return true;
#else
    const fs::path target = fs::path(argv[2]);
    if (_stricmp(target.filename().string().c_str(), "y4hrware-launcher.exe") != 0) return true;
    const std::string sourceHash = sha256File(fs::path(argv[0]));
    if (std::strlen(argv[4]) != 64 || sourceHash.empty() ||
        _stricmp(sourceHash.c_str(), argv[4]) != 0) {
        MessageBoxA(nullptr, "The signed launcher update package failed integrity verification.",
                    "Y4hrware update", MB_OK | MB_ICONERROR);
        return true;
    }
    const DWORD parentPid = static_cast<DWORD>(std::strtoul(argv[3], nullptr, 10));
    if (parentPid) {
        HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
        if (parent) {
            const DWORD waitResult = WaitForSingleObject(parent, 15000);
            CloseHandle(parent);
            if (waitResult != WAIT_OBJECT_0) {
                MessageBoxA(nullptr, "Launcher update timed out. Close Y4hrware Launcher and try again.",
                            "Y4hrware update", MB_OK | MB_ICONWARNING);
                return true;
            }
        }
    }
    const fs::path stagedTarget = target.string() + ".new";
    std::error_code ec;
    fs::remove(stagedTarget, ec);
    ec.clear();
    fs::copy_file(fs::path(argv[0]), stagedTarget, fs::copy_options::overwrite_existing, ec);
    const std::string stagedHash = ec ? std::string{} : sha256File(stagedTarget);
    const bool verified = !ec && !sourceHash.empty() && sourceHash == stagedHash;
    const bool replaced = verified && MoveFileExW(stagedTarget.c_str(), target.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!replaced) {
        fs::remove(stagedTarget, ec);
        MessageBoxA(nullptr, "The launcher update could not be installed. Your current launcher was kept.",
                    "Y4hrware update", MB_OK | MB_ICONERROR);
        return true;
    }
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", target.c_str(), nullptr,
            target.parent_path().c_str(), SW_SHOWNORMAL)) <= 32) {
        MessageBoxA(nullptr, "The launcher was updated but could not be restarted. Open it again from its install folder.",
                    "Y4hrware update", MB_OK | MB_ICONWARNING);
    }
    return true;
#endif
}

bool startLauncherSelfUpdate(HWND launcherWindow) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)launcherWindow;
    return false;
#else
    char current[MAX_PATH]{};
    if (!GetModuleFileNameA(nullptr, current, MAX_PATH)) {
        appendLauncherSelfCheckLog("update decision: app=launcher installedVersion=" +
            std::string(kLauncherVersion) +
            " installedVersionSource=Y4H_LAUNCHER_VERSION compile definition remoteVersion=unknown "
            "installedHash=unavailable expectedHash=unknown decision=skip reason=executable path unavailable");
        return false;
    }
    const fs::path currentPath(current);
    UpdateManifest manifest;
    if (!fetchRemoteManifest(manifest)) {
        appendLauncherSelfCheckLog("update decision: app=launcher installedVersion=" +
            std::string(kLauncherVersion) +
            " installedVersionSource=Y4H_LAUNCHER_VERSION compile definition from apps/apps.json marker=" +
            kLauncherVersionMarker + " remoteVersion=unknown installedHash=" +
            sha256File(currentPath) + " expectedHash=unknown decision=skip reason=manifest invalid or unavailable");
        return false;
    }
    const std::string installedHash = sha256File(currentPath);
    const bool shouldUpdate = isVersionNewer(manifest.launcherVersion, kLauncherVersion);
    appendLauncherSelfCheckLog("update decision: app=launcher installedVersion=" +
        std::string(kLauncherVersion) +
        " installedVersionSource=Y4H_LAUNCHER_VERSION compile definition from apps/apps.json marker=" +
        kLauncherVersionMarker + " fileVersionResource=" + executableFileVersion(currentPath) +
        " remoteVersion=" + manifest.launcherVersion +
        " installedHash=" + (installedHash.empty() ? "unavailable" : installedHash) +
        " expectedHash=" + manifest.launcherSha256 +
        " decision=" + (shouldUpdate ? "update" : "skip") +
        " reason=" + (shouldUpdate ? "remote version is strictly newer"
                                   : "remote version is not strictly newer"));
    if (!shouldUpdate) return false;
    if (manifest.launcherExe != "https://y4hrware.vercel.app/updates/y4hrware-launcher.exe" ||
        manifest.launcherSha256.size() != 64) {
        appendLauncherSelfCheckLog("update decision: app=launcher decision=skip reason=launcher URL or hash invalid");
        return false;
    }
    const fs::path updateDirectory = fs::path(localInstallDir()) / "updates";
    std::error_code ec;
    fs::create_directories(updateDirectory, ec);
    if (ec) return false;
    const fs::path pending = updateDirectory / ("y4hrware-launcher-" + manifest.launcherVersion + ".exe");
    fs::remove(pending, ec);
    const std::string launcherDownloadUrl = manifest.launcherExe + "?version=" + manifest.launcherVersion + "&sha=" + manifest.launcherSha256;
    if (!downloadFile(launcherDownloadUrl, pending)) {
        appendLauncherSelfCheckLog("update decision: app=launcher decision=skip reason=launcher download failed");
        return false;
    }
    if (_stricmp(sha256File(pending).c_str(), manifest.launcherSha256.c_str()) != 0) {
        fs::remove(pending, ec);
        return false;
    }
    if (!IsWindow(launcherWindow)) {
        fs::remove(pending, ec);
        return false;
    }
    std::ostringstream args;
    args << "--apply-update \"" << current << "\" " << GetCurrentProcessId()
         << " \"" << manifest.launcherSha256 << "\"";
    return reinterpret_cast<INT_PTR>(ShellExecuteA(
        nullptr, "open", pending.string().c_str(), args.str().c_str(),
        fs::path(current).parent_path().string().c_str(), SW_SHOWNORMAL)) > 32;
#endif
}

std::string canonicalDisabledModules(const std::string& value) {
    const char* allowed[] = {
        "fastflags", "robloxversion", "lagswitch", "servertools", "presets",
        "marketplace", "clips", "macros", "tech",
        "performance", "hotkeys", "backup", "systemtools", "accounts", "center"
    };
    std::string result;
    for (const char* module : allowed) {
        const std::string name(module);
        size_t pos = value.find(name);
        const bool leftOk = pos == 0 || (pos != std::string::npos && value[pos - 1] == ',');
        const size_t end = pos == std::string::npos ? 0 : pos + name.size();
        const bool rightOk = pos != std::string::npos && (end == value.size() || value[end] == ',');
        if (pos != std::string::npos && leftOk && rightOk) {
            if (!result.empty()) result += ',';
            result += name;
        }
    }
    return result;
}

bool writeInstalledModuleSelection(const fs::path& installDir, const std::string& requested) {
    const std::string disabled = canonicalDisabledModules(requested);
    const fs::path settingsPath = sharedSettingsPath();
    std::string settings = fileRead(settingsPath.string());
    if (settings.empty()) {
        return fileWrite(settingsPath.string(), "{\"disabledModules\":\"" + disabled + "\"}");
    }

    const std::string key = "\"disabledModules\"";
    size_t keyPos = settings.find(key);
    if (keyPos != std::string::npos) {
        size_t colon = settings.find(':', keyPos + key.size());
        size_t quoteStart = colon == std::string::npos ? std::string::npos : settings.find('"', colon + 1);
        size_t quoteEnd = quoteStart == std::string::npos ? std::string::npos : settings.find('"', quoteStart + 1);
        if (quoteStart == std::string::npos || quoteEnd == std::string::npos) return false;
        settings.replace(quoteStart + 1, quoteEnd - quoteStart - 1, disabled);
    } else {
        size_t objectEnd = settings.find_last_of('}');
        if (objectEnd == std::string::npos) return false;
        const size_t firstContent = settings.find_first_not_of(" \t\r\n", settings.find('{') + 1);
        const bool hasFields = firstContent != std::string::npos && firstContent < objectEnd;
        settings.insert(objectEnd, std::string(hasFields ? "," : "") +
            "\"disabledModules\":\"" + disabled + "\"");
    }
    return fileWrite(settingsPath.string(), settings);
}

bool moduleRequested(const std::string& disabledModules, const std::string& module) {
    const std::string disabled = canonicalDisabledModules(disabledModules);
    const std::string padded = "," + disabled + ",";
    return padded.find("," + module + ",") == std::string::npos;
}

std::string readResourceHtml() {
    std::string decoded(LAUNCHER_UI_HTML_DATA_SIZE, '\0');
    for (size_t index = 0; index < decoded.size(); ++index)
        decoded[index] = static_cast<char>(
            LAUNCHER_UI_HTML_DATA[index] ^ ((index * 131u + 90u) & 0xFFu));
    return decoded;
}

std::string readEmbeddedAppsCatalog() {
    std::string decoded(LAUNCHER_APPS_DATA_SIZE, '\0');
    for (size_t index = 0; index < decoded.size(); ++index)
        decoded[index] = static_cast<char>(
            LAUNCHER_APPS_DATA[index] ^ ((index * 131u + 90u) & 0xFFu));
    return decoded;
}

const nlohmann::json& appCatalog() {
    static const nlohmann::json catalog = nlohmann::json::parse(readEmbeddedAppsCatalog());
    return catalog;
}

const nlohmann::json* appProfile(std::string_view id) {
    const auto& apps = appCatalog().at("apps");
    for (const auto& app : apps) {
        if (app.value("id", std::string{}) == id) return &app;
    }
    return nullptr;
}

std::string catalogVersion(std::string_view id) {
    const nlohmann::json* profile = appProfile(id);
    return profile ? profile->value("version", std::string{}) : std::string{};
}

bool fetchSignedManifest(nlohmann::json& manifest, std::string& error) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    manifest = nlohmann::json::object();
    error = "Updates are disabled in this test build.";
    return false;
#else
    static std::atomic<unsigned long long> manifestSequence{0};
#ifdef NDEBUG
    const std::string manifestUrl = "https://y4hrware.vercel.app/updates/latest.json?cache=" +
        std::to_string(GetTickCount64());
#else
    const std::string manifestUrl = getEnvOrDefault(
        "Y4H_UPDATE_MANIFEST_URL", "https://y4hrware.vercel.app/updates/latest.json");
#endif
    const fs::path path = fs::temp_directory_path() /
        ("y4hrware_apps_manifest_" + std::to_string(GetCurrentProcessId()) + "_" +
         std::to_string(++manifestSequence) + ".json");
    if (!downloadFile(manifestUrl, path)) {
        error = "Could not download the signed update manifest.";
        return false;
    }
    try {
        manifest = nlohmann::json::parse(fileRead(path.string()));
        std::error_code ignored;
        fs::remove(path, ignored);
        const std::string rollback = manifest.value("rollbackFromVersion", std::string{});
        const auto payload = y4h_update_security::canonicalPayload(
            manifest.value("version", std::string{}), manifest.value("y4hrwareExe", std::string{}),
            manifest.value("sha256", std::string{}), manifest.value("clipExe", std::string{}),
            manifest.value("clipSha256", std::string{}), manifest.value("launcherVersion", std::string{}),
            manifest.value("launcherExe", std::string{}), manifest.value("launcherSha256", std::string{}),
            rollback);
        if (!y4h_update_security::verifyManifestSignature(payload,
                manifest.value("signatureAlgorithm", std::string{}),
                manifest.value("signature", std::string{}))) {
            error = "The update manifest signature is invalid.";
            return false;
        }
        if (manifest.contains("clipVersion") &&
            !y4h_update_security::validClipManifest(
                manifest.value("clipVersion", std::string{}),
                manifest.value("clipExe", std::string{}),
                manifest.value("clipSha256", std::string{}),
                manifest.value("clipVersionSignatureAlgorithm", std::string{}),
                manifest.value("clipVersionSignature", std::string{}))) {
            error = "The Clip version signature is invalid.";
            return false;
        }
        std::array<std::uint64_t, 3> releaseVersion{};
        const std::string version = manifest.value("version", std::string{});
        if (!y4h_update_security::parseSemanticVersion(version, releaseVersion) ||
            manifest.value("y4hrwareExe", std::string{}) !=
                "https://y4hrware.vercel.app/updates/y4hrware.exe" ||
            manifest.value("clipExe", std::string{}) !=
                "https://y4hrware.vercel.app/updates/y4hrware-clip.exe" ||
            manifest.value("launcherExe", std::string{}) !=
                "https://y4hrware.vercel.app/updates/y4hrware-launcher.exe") {
            error = "The signed manifest contains an invalid version or app-specific asset URL.";
            return false;
        }
        if (!manifest.value("assetProxySignature", std::string{}).empty() &&
            !y4h_update_security::validAssetProxyManifest(
                manifest.value("assetProxyVersion", std::string{}),
                manifest.value("assetProxyExe", std::string{}),
                manifest.value("assetProxySha256", std::string{}),
                manifest.value("assetProxySignatureAlgorithm", std::string{}),
                manifest.value("assetProxySignature", std::string{}))) {
            error = "The asset proxy signature is invalid.";
            return false;
        }
        for (const auto& profile : appCatalog().at("apps")) {
            const std::string id = profile.value("id", std::string{});
            if (id == "full" || id == "clip") continue;
            const auto entry = manifest.find(id);
            if (entry == manifest.end()) continue;
            const std::string version = entry->value("version", std::string{});
            const std::string url = entry->value("exe", std::string{});
            const std::string hash = entry->value("sha256", std::string{});
            const auto algorithm = entry->value("signatureAlgorithm", std::string{});
            const auto signature = entry->value("signature", std::string{});
            const bool valid = id == "macro"
                ? y4h_update_security::validMacroManifest(version, url, hash, algorithm, signature)
                : y4h_update_security::validProfileManifest(
                    id, profile.value("updateAssetName", std::string{}),
                    version, url, hash, algorithm, signature);
            if (!valid) {
                error = "The " + id + " update signature is invalid.";
                return false;
            }
        }
        return true;
    } catch (const std::exception& exception) {
        std::error_code ignored;
        fs::remove(path, ignored);
        error = std::string("Could not read the signed update manifest: ") + exception.what();
        return false;
    }
#endif
}

fs::path findAppSource();
bool copyFromSource(const fs::path& destination);

fs::path findAppSource() {
    fs::path base = exeDirectory();
    std::vector<fs::path> candidates = {
        base,
        base.parent_path(),
        base / "..",
        base / "../build/bin/Release",
        base.parent_path() / "build/bin/Release",
        base.parent_path() / "Release",
        base.parent_path() / "bin/Release"
    };
    for (auto& candidate : candidates) {
        fs::path normalized = fs::weakly_canonical(candidate);
        if (fs::exists(normalized / "y4hrware.exe")) {
            return normalized;
        }
    }
    return fs::path();
}

bool copyFromSource(const fs::path& destination) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)destination;
    return false;
#else
    if (fs::exists(destination / "y4hrware.exe")) return false;
    fs::path source = findAppSource();
    if (source.empty()) return false;

    std::error_code ec;
    fs::create_directories(destination, ec);
    if (ec) return false;

    fs::copy_file(
        source / "y4hrware.exe",
        destination / "y4hrware.exe",
        fs::copy_options::overwrite_existing,
        ec
    );
    if (ec) return false;

    fs::create_directories(destination / "presets");
    fs::create_directories(destination / "offsets");
    return fileWrite((destination / "version.txt").string(), catalogVersion("full"));
#endif
}

std::string getLocalVersion() {
    std::string versionFile = localInstallDir() + "/version.txt";
    return fileRead(versionFile);
}

bool runInstalledApp() {
    fs::path appPath = fs::path(localInstallDir()) / "y4hrware.exe";
    if (!fs::exists(appPath)) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteA(nullptr, "open", appPath.string().c_str(),
        nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

std::string getLocalClipVersion() {
    return fileRead((fs::path(localInstallDir()) / "clip-version.txt").string());
}

bool runInstalledClipApp() {
    const fs::path appPath = fs::path(localInstallDir()) / "Y4hrware Clip.exe";
    if (!fs::exists(appPath)) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteA(nullptr, "open", appPath.string().c_str(),
        nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

fs::path appInstallDirectory(const std::string& id) {
    const fs::path root(localInstallDir());
    if (id == "full") return root;
    if (id == "clip") return root / "clip";
    return root / id;
}

fs::path appExecutablePath(const std::string& id, const nlohmann::json& profile) {
    if (id == "full") return fs::path(localInstallDir()) / "y4hrware.exe";
    if (id == "clip") {
        const fs::path isolated = appInstallDirectory(id) / "Y4hrware Clip.exe";
        const fs::path legacy = fs::path(localInstallDir()) / "Y4hrware Clip.exe";
        return fs::exists(isolated) || !fs::exists(legacy) ? isolated : legacy;
    }
    return appInstallDirectory(id) / profile.value("executableName", std::string{});
}

std::string localAppVersion(const std::string& id) {
    const nlohmann::json* profile = appProfile(id);
    if (profile) {
        const std::string version = executableFileVersion(appExecutablePath(id, *profile));
        if (!version.empty()) return version;
    }
    if (id == "full") return getLocalVersion();
    if (id == "clip") {
        const fs::path isolatedVersion = appInstallDirectory(id) / "clip-version.txt";
        return fs::exists(isolatedVersion) ? fileRead(isolatedVersion.string()) : getLocalClipVersion();
    }
    return fileRead((appInstallDirectory(id) / "version.txt").string());
}

bool isAppRunning(const std::string& executableName) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            const std::wstring expected(executableName.begin(), executableName.end());
            if (_wcsicmp(entry.szExeFile, expected.c_str()) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

bool stopAppProcesses(const std::string& executableName, const std::string& windowTitle) {
    const std::wstring expected(executableName.begin(), executableName.end());
    const std::wstring expectedWindowTitle(windowTitle.begin(), windowTitle.end());
    if (expectedWindowTitle.empty()) return false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::vector<DWORD> processIds;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, expected.c_str()) == 0)
                processIds.push_back(entry.th32ProcessID);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    bool requestedClose = false;
    for (DWORD processId : processIds) {
        struct WindowSearch {
            DWORD processId;
            const std::wstring* expectedWindowTitle;
            bool postedClose;
        } search{processId, &expectedWindowTitle, false};
        EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
            auto* state = reinterpret_cast<WindowSearch*>(parameter);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != state->processId || !IsWindowVisible(window) || GetWindow(window, GW_OWNER))
                return TRUE;
            wchar_t title[512]{};
            if (GetWindowTextW(window, title, 512) <= 0 ||
                _wcsicmp(title, state->expectedWindowTitle->c_str()) != 0)
                return TRUE;
            state->postedClose = PostMessageW(window, WM_CLOSE, 0, 0) != FALSE ||
                state->postedClose;
            return TRUE;
        }, reinterpret_cast<LPARAM>(&search));
        requestedClose = requestedClose || search.postedClose;
    }
    return requestedClose;
}

bool installOrUpdateStandaloneApp(const std::string& id, bool updateOnly, std::string& error) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)id;
    (void)updateOnly;
    error = "Updates are disabled in this test build.";
    return false;
#else
    const nlohmann::json* profile = appProfile(id);
    if (!profile || id == "full" || id == "clip") {
        error = "Unknown standalone application.";
        return false;
    }
    const fs::path executable = appExecutablePath(id, *profile);
    const bool installed = fs::exists(executable);
    if (updateOnly && !installed) {
        error = "This app is not installed yet.";
        return false;
    }
    if (installed && isAppRunning(profile->value("executableName", std::string{}))) {
        error = "Close this app before updating it.";
        return false;
    }
    nlohmann::json manifest;
    if (!fetchSignedManifest(manifest, error)) return false;
    const auto entry = manifest.find(id);
    if (entry == manifest.end() || !entry->is_object()) {
        error = "No signed update is available for this app yet.";
        return false;
    }
    const std::string version = entry->value("version", std::string{});
    const std::string url = entry->value("exe", std::string{});
    const std::string expectedHash = entry->value("sha256", std::string{});
    const std::string currentVersion = localAppVersion(id);
    const std::string installedHash = installed ? sha256File(executable) : std::string{};
    std::array<std::uint64_t, 3> parsedVersion{};
    if (!y4h_update_security::parseSemanticVersion(version, parsedVersion)) {
        error = "The signed update has an invalid semantic version.";
        return false;
    }
    const bool shouldUpdate = !installed || y4h_update_security::shouldInstallVersion(
        version, currentVersion, installedHash, expectedHash);
    appendLauncherSelfCheckLog("update decision: app=" + id +
        " installedVersion=" + (installed ? currentVersion : "not installed") +
        " installedVersionSource=" +
        (installed && !executableFileVersion(executable).empty()
            ? "Windows file-version resource"
            : "legacy version.txt fallback") +
        " remoteVersion=" + version +
        " installedHash=" + (installedHash.empty() ? "unavailable" : installedHash) +
        " expectedHash=" + expectedHash +
        " decision=" + (shouldUpdate ? "update" : "skip") +
        " reason=" + (!installed ? "app is not installed"
            : !installedHash.empty() && _stricmp(installedHash.c_str(), expectedHash.c_str()) == 0
                ? "installed executable already matches manifest hash"
                : isVersionNewer(version, currentVersion)
                    ? "remote version is strictly newer"
                    : "remote version is not strictly newer"));
    if (!shouldUpdate) {
        error = "The signed app is not newer; same-version and downgrade replacements are disabled.";
        return false;
    }
    std::error_code filesystemError;
    fs::create_directories(executable.parent_path(), filesystemError);
    if (filesystemError) {
        error = "Could not create this app's installation folder.";
        return false;
    }
    const fs::path pending = executable.string() + ".download-" +
        std::to_string(GetCurrentProcessId());
    fs::remove(pending, filesystemError);
    const std::string downloadUrl = url + "?version=" + version + "&sha=" + expectedHash;
    if (!downloadFile(downloadUrl, pending)) {
        fs::remove(pending, filesystemError);
        error = "Could not download the signed app update.";
        return false;
    }
    if (_stricmp(sha256File(pending).c_str(), expectedHash.c_str()) != 0) {
        fs::remove(pending, filesystemError);
        error = "The downloaded app failed SHA-256 verification.";
        return false;
    }
    if (!MoveFileExA(pending.string().c_str(), executable.string().c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(pending, filesystemError);
        error = "Could not install the downloaded app executable.";
        return false;
    }
    if (!fileWrite((appInstallDirectory(id) / "version.txt").string(), version)) {
        error = "The app was installed, but its version file could not be saved.";
        return false;
    }
    return true;
#endif
}

bool installOrUpdateApp(const std::string& id, bool updateOnly, std::string& error) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)id;
    (void)updateOnly;
    error = "Updates are disabled in this test build.";
    return false;
#else
    if (id != "full" && id != "clip")
        return installOrUpdateStandaloneApp(id, updateOnly, error);
    const fs::path root(localInstallDir());
    if (updateOnly) {
        const nlohmann::json* profile = appProfile(id);
        if (!profile) {
            error = "Unknown app id.";
            return false;
        }
        const fs::path installed = appExecutablePath(id, *profile);
        if (!fs::exists(installed)) {
            error = "This app is not installed yet.";
            return false;
        }
    }
    if (id == "full") return installRemoteOrSource(root, false, error);
    const fs::path legacyClip = root / "Y4hrware Clip.exe";
    return installRemoteClip(fs::exists(legacyClip) ? root : appInstallDirectory(id), error);
#endif
}

nlohmann::json collectAppsState() {
    nlohmann::json manifest;
    std::string manifestError;
    bool manifestAvailable = false;
#ifdef Y4H_DISABLE_AUTO_UPDATE
    manifestError = "Updates are disabled in this test build.";
#else
    manifestAvailable = fetchSignedManifest(manifest, manifestError);
#endif
    nlohmann::json apps = nlohmann::json::array();
    for (const auto& profile : appCatalog().at("apps")) {
        const std::string id = profile.at("id").get<std::string>();
        const fs::path executable = appExecutablePath(id, profile);
        const std::string exeName = profile.at("executableName").get<std::string>();
        const std::string localVersion = localAppVersion(id);
        std::string remoteVersion;
        if (manifestAvailable) {
            if (id == "full") remoteVersion = manifest.value("version", std::string{});
            else if (id == "clip") remoteVersion =
                manifest.value("clipVersion", manifest.value("version", std::string{}));
            else if (manifest.contains(id) && manifest[id].is_object())
                remoteVersion = manifest[id].value("version", std::string{});
        }
        std::uintmax_t size = 0;
        std::error_code sizeError;
        if (fs::exists(executable)) size = fs::file_size(executable, sizeError);
        if (size == 0 && manifestAvailable) {
            if (id == "full") size = manifest.value("fullSizeBytes", std::uintmax_t{0});
            else if (id == "clip") size = manifest.value("clipSizeBytes", std::uintmax_t{0});
            else if (manifest.contains(id) && manifest[id].is_object())
                size = manifest[id].value("sizeBytes", std::uintmax_t{0});
        }
        const std::string iconUrl = "data:image/x-icon;base64," +
            std::string(launcher_app_icons::get(id));
        apps.push_back({
            {"id", id},
            {"displayName", profile.at("displayName")},
            {"windowTitle", profile.at("windowTitle")},
            {"executableName", exeName},
            {"icon", profile.at("icon")},
            {"iconUrl", iconUrl},
            {"version", profile.at("version")},
            {"remoteVersion", remoteVersion},
            {"modules", profile.at("enabledModules")},
            {"accentColor", profile.at("accentColor")},
            {"installed", fs::exists(executable)},
            {"running", isAppRunning(exeName)},
            {"localVersion", localVersion},
            {"sizeBytes", size}
        });
    }
    return {
        {"apps", std::move(apps)},
        {"manifestAvailable", manifestAvailable},
        {"manifestError", manifestAvailable ? "" : manifestError},
#ifdef Y4H_DISABLE_AUTO_UPDATE
        {"updatesDisabled", true}
#else
        {"updatesDisabled", false}
#endif
    };
}

int main(int argc, char** argv) {
    if (applyLauncherUpdateMode(argc, argv)) return 0;
    try {
        std::string installerHtml = readResourceHtml();
#ifdef Y4H_TEMPORARY_OFFLINE_MODE
        g_launcherAuthorized.store(true, std::memory_order_release);
        appendLauncherSelfCheckLog("OFFLINE LICENSE MODE ENABLED");
        appendLauncherSelfCheckLog("Y4H_TEMPORARY_OFFLINE_MODE=1");
        const std::string offlinePlaceholder =
            "window.__Y4HRWARE_TEMPORARY_OFFLINE_MODE__ = false;";
        const size_t offlinePosition = installerHtml.find(offlinePlaceholder);
        if (offlinePosition == std::string::npos)
            throw std::runtime_error("The embedded launcher UI is missing its offline-mode setting.");
        installerHtml.replace(offlinePosition, offlinePlaceholder.size(),
            "window.__Y4HRWARE_TEMPORARY_OFFLINE_MODE__ = true;");
#endif
#ifdef Y4H_LOCAL_NO_LICENSE_MODE
        g_launcherAuthorized.store(true, std::memory_order_release);
        appendLauncherSelfCheckLog("Y4H_LOCAL_NO_LICENSE_MODE=1 network=enabled");
        const std::string noLicensePlaceholder =
            "window.__Y4HRWARE_NO_LICENSE_MODE__ = false;";
        const size_t noLicensePosition = installerHtml.find(noLicensePlaceholder);
        if (noLicensePosition == std::string::npos)
            throw std::runtime_error("The embedded launcher UI is missing its no-license mode setting.");
        installerHtml.replace(noLicensePosition, noLicensePlaceholder.size(),
            "window.__Y4HRWARE_NO_LICENSE_MODE__ = true;");
#endif
#ifdef Y4H_DISABLE_AUTO_UPDATE
        appendLauncherSelfCheckLog("Y4H_DISABLE_AUTO_UPDATE=1");
#endif
        nlohmann::json startupApps = appCatalog().at("apps");
        for (auto& app : startupApps) {
            const std::string id = app.value("id", std::string{});
            app["iconUrl"] = "data:image/x-icon;base64," +
                std::string(launcher_app_icons::get(id));
        }
        const std::string catalogScript =
            "<script>window.__Y4HRWARE_APPS__=" + startupApps.dump() + ";</script>";
        const size_t headEnd = installerHtml.find("</head>");
        if (headEnd == std::string::npos)
            throw std::runtime_error("The embedded launcher UI has no head element.");
        installerHtml.insert(headEnd, catalogScript);
        SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", nullptr);
        webview::webview w(false, nullptr);
        w.set_title("Y4hrware Launcher");
        w.set_size(1280, 760, WEBVIEW_HINT_NONE);

#ifdef _WIN32
        HWND launcherWindow = nullptr;
        auto hwndResult = w.window();
        if (!hwndResult.ok()) {
            throw std::runtime_error("Could not create the launcher window.");
        }
        launcherWindow = static_cast<HWND>(hwndResult.value());
        if (!launcherWindow || !IsWindow(launcherWindow)) {
            throw std::runtime_error("Could not create the launcher window.");
        }
        g_launcherWindow = launcherWindow;
        hideNativeTitleBar(launcherWindow);

        RECT windowRect{};
        MONITORINFO monitorInfo{ sizeof(monitorInfo) };
        HMONITOR monitor = MonitorFromWindow(launcherWindow, MONITOR_DEFAULTTOPRIMARY);
        if (GetWindowRect(launcherWindow, &windowRect) && GetMonitorInfoW(monitor, &monitorInfo)) {
            const RECT& workArea = monitorInfo.rcWork;
            const int x = workArea.left + ((workArea.right - workArea.left) - (windowRect.right - windowRect.left)) / 2;
            const int y = workArea.top + ((workArea.bottom - workArea.top) - (windowRect.bottom - windowRect.top)) / 2;
            SetWindowPos(launcherWindow, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
#endif

        w.bind("appClose", [&w](const std::string&) -> std::string {
            w.terminate();
            return "true";
        });

        w.bind("nativeStartDrag", [&w](const std::string&) -> std::string {
#ifdef _WIN32
            auto hwndResult = w.window();
            if (hwndResult.ok()) {
                HWND hwnd = static_cast<HWND>(hwndResult.value());
                ReleaseCapture();
                SendMessage(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            }
#endif
            return "true";
        });
        w.bind("nativeMinimize", [](const std::string&) -> std::string {
            minimizeLauncherWindow();
            return "true";
        });

        w.bind(Y4H_OBF("nativeAuthorize"), [](const std::string& req) -> std::string {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
            (void)req;
            g_launcherAuthorized.store(true, std::memory_order_release);
            return "true";
#else
            const std::string token = stripJsonStringArg(req);
            std::string refreshedToken;
            std::string verifiedRole;
            const bool verified = validateLicenseSession(token, &refreshedToken, &verifiedRole);
            const std::string sessionToken = refreshedToken.empty() ? token : refreshedToken;
            const bool persisted = verified &&
                (verifiedRole == "member" || verifiedRole == "crew" || verifiedRole == "owner") &&
                saveSharedLicenseSession(sessionToken, verifiedRole);
            g_launcherAuthorized.store(persisted, std::memory_order_release);
            if (persisted && !refreshedToken.empty()) saveRememberedLicense(refreshedToken);
            return g_launcherAuthorized ? "true" : "false";
#endif
        });
        w.bind("nativeLoadRememberedLicense", [](const std::string&) -> std::string {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
            return "\"\"";
#else
            return std::string("\"") + jsonEscape(loadRememberedLicense()) + "\"";
#endif
        });
        w.bind("nativeSaveRememberedLicense", [](const std::string& req) -> std::string {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
            (void)req;
            return "false";
#else
            return saveRememberedLicense(stripJsonStringArg(req)) ? "true" : "false";
#endif
        });
        w.bind("nativeClearRememberedLicense", [](const std::string&) -> std::string {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
            return "false";
#else
            std::error_code ec;
            fs::remove(launcherAuthPath(), ec);
            return "true";
#endif
        });
        w.bind("nativeGetLauncherSettings", [](const std::string& req) -> std::string {
            appendLauncherSelfCheckLog("settings bridge: nativeGetLauncherSettings payload=" + req);
            std::string error;
            if (!y4h_launcher_settings::validateSettingsReadRequest(req, error))
                return nlohmann::json{{"success", false}, {"message", error}}.dump();
            return loadLauncherSettings().dump();
        });
        w.bind("nativeSetLauncherSetting", [](const std::string& req) -> std::string {
            appendLauncherSelfCheckLog("settings bridge: nativeSetLauncherSetting payload=" + req);
            std::string key;
            std::string error;
            nlohmann::json settingValue;
            if (!y4h_launcher_settings::parseSettingRequest(req, key, settingValue, error))
                return nlohmann::json{{"success", false}, {"message", error}}.dump();
            if (!y4h_launcher_settings::validateSetting(key, settingValue, error))
                return nlohmann::json{{"success", false}, {"message", error}}.dump();
            if (!saveLauncherSetting(key, settingValue, error))
                return nlohmann::json{{"success", false}, {"message", error}}.dump();
            return R"({"success":true})";
        });
        w.bind("nativeGetApps", [](const std::string&) -> std::string {
            try {
                return collectAppsState().dump();
            } catch (const std::exception& error) {
                return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
            }
        });
        w.bind("nativeInstallApp", [](const std::string& req) -> std::string {
            if (!g_launcherAuthorized)
                return R"({"success":false,"message":"Native license verification required"})";
            const std::string id = stripJsonStringArg(req);
            std::string error;
            if (!installOrUpdateApp(id, false, error))
                return nlohmann::json{{"success", false}, {"message", error}}.dump();
            return nlohmann::json{{"success", true}, {"message", "App installed"}}.dump();
        });
        w.bind("nativeUpdateApp", [](const std::string& req) -> std::string {
            if (!g_launcherAuthorized)
                return R"({"success":false,"message":"Native license verification required"})";
            const std::string id = stripJsonStringArg(req);
            std::string error;
            if (!installOrUpdateApp(id, true, error))
                return nlohmann::json{{"success", false}, {"message", error}}.dump();
            return nlohmann::json{{"success", true},
                {"message", error.empty() ? "App updated" : error}}.dump();
        });
        w.bind("nativeLaunchApp", [](const std::string& req) -> std::string {
            if (!g_launcherAuthorized)
                return R"({"success":false,"message":"Sign in with Discord before launching apps"})";
            const std::string id = stripJsonStringArg(req);
            const nlohmann::json* profile = appProfile(id);
            if (!profile)
                return R"({"success":false,"message":"Unknown app id"})";
            const fs::path executable = appExecutablePath(id, *profile);
            if (!fs::exists(executable))
                return R"({"success":false,"message":"App is not installed"})";
            const bool launched = reinterpret_cast<INT_PTR>(ShellExecuteA(
                nullptr, "open", executable.string().c_str(), nullptr,
                executable.parent_path().string().c_str(), SW_SHOWNORMAL)) > 32;
            return nlohmann::json{{"success", launched},
                {"message", launched ? "App launched" : "Could not launch the app"}}.dump();
        });
        w.bind("nativeStopApp", [](const std::string& req) -> std::string {
            const std::string id = stripJsonStringArg(req);
            const nlohmann::json* profile = appProfile(id);
            if (!profile)
                return R"({"success":false,"message":"Unknown app id"})";
            const std::string exeName = profile->value("executableName", std::string{});
            if (!isAppRunning(exeName))
                return R"({"success":true,"message":"App is not running"})";
            const std::string windowTitle = profile->value("windowTitle", std::string{});
            const bool requested = stopAppProcesses(exeName, windowTitle);
            return nlohmann::json{{"success", requested},
                {"message", requested ? "Close requested" : "Could not find the app window"}}.dump();
        });

        w.bind("nativeGetInstallInfo", [](const std::string&) -> std::string {
            std::ostringstream oss;
            std::string localVersion = getLocalVersion();
            bool installed = fs::exists(fs::path(localInstallDir()) / "y4hrware.exe");
            bool clipInstalled = fs::exists(fs::path(localInstallDir()) / "Y4hrware Clip.exe");
            oss << "{";
            oss << "\"installDir\":\"" << jsonEscape(localInstallDir()) << "\",";
            oss << "\"installed\":" << (installed ? "true" : "false") << ",";
            oss << "\"clipInstalled\":" << (clipInstalled ? "true" : "false") << ",";
            oss << "\"localVersion\":\"" << jsonEscape(localVersion) << "\",";
            oss << "\"clipLocalVersion\":\"" << jsonEscape(getLocalClipVersion()) << "\",";
            oss << "\"disabledModules\":\""
                << jsonEscape(extractJsonString(
                    fileRead(sharedSettingsPath().string()),
                    "disabledModules")) << "\",";
            oss << "\"sourceVersion\":\"" << jsonEscape(catalogVersion("full")) << "\"";
            oss << "}";
            return oss.str();
        });

        w.bind("nativeCheckUpdate", [](const std::string&) -> std::string {
            UpdateManifest manifest;
            bool ok = fetchRemoteManifest(manifest);
            std::ostringstream oss;
            oss << "{";
            oss << "\"ok\":" << (ok ? "true" : "false") << ",";
#ifdef Y4H_DISABLE_AUTO_UPDATE
            oss << "\"updatesDisabled\":true,";
#else
            oss << "\"updatesDisabled\":false,";
#endif
            oss << "\"remoteVersion\":\"" << jsonEscape(ok ? manifest.version : "") << "\"";
            oss << "}";
            return oss.str();
        });

        w.bind(Y4H_OBF("nativeInstall"), [](const std::string& req) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            fs::path installDir = localInstallDir();
            const std::string disabledModules = stripJsonStringArg(req);
            std::string errorMessage;
            if (!installRemoteOrSource(installDir, moduleRequested(disabledModules, "clips"), errorMessage)) {
                return std::string("{\"success\":false,\"message\":\"") + jsonEscape(errorMessage) + "\"}";
            }
            if (!writeInstalledModuleSelection(installDir, disabledModules)) {
                return "{\"success\":false,\"message\":\"Installed, but module selection could not be saved\"}";
            }
            return "{\"success\":true,\"message\":\"Installed\"}";
        });

        w.bind(Y4H_OBF("nativeInstallMain"), [](const std::string& req) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            const std::string disabled = stripJsonStringArg(req);
            std::string error;
            if (!installRemoteOrSource(localInstallDir(), false, error))
                return std::string("{\"success\":false,\"message\":\"") + jsonEscape(error) + "\"}";
            if (!writeInstalledModuleSelection(localInstallDir(), disabled))
                return R"({"success":false,"message":"Installed, but module selection could not be saved"})";
            return R"({"success":true,"message":"Y4hrware installed"})";
        });

        w.bind(Y4H_OBF("nativeInstallClip"), [](const std::string&) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            std::string error;
            if (!installRemoteClip(localInstallDir(), error))
                return std::string("{\"success\":false,\"message\":\"") + jsonEscape(error) + "\"}";
            return R"({"success":true,"message":"Y4hrware Clip installed"})";
        });

        w.bind(Y4H_OBF("nativeUpdate"), [](const std::string& req) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            fs::path installDir = localInstallDir();
            if (!fs::exists(installDir / "y4hrware.exe")) {
                return "{\"success\":false,\"message\":\"Not installed\"}";
            }
            std::string errorMessage;
            const std::string disabledModules = stripJsonStringArg(req);
            if (!installRemoteOrSource(installDir, moduleRequested(disabledModules, "clips"), errorMessage)) {
                return std::string("{\"success\":false,\"message\":\"") + jsonEscape(errorMessage) + "\"}";
            }
            if (!writeInstalledModuleSelection(installDir, disabledModules)) {
                return "{\"success\":false,\"message\":\"Updated, but module selection could not be saved\"}";
            }
            return "{\"success\":true,\"message\":\"Updated\"}";
        });

        w.bind(Y4H_OBF("nativeUpdateMain"), [](const std::string& req) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            const fs::path dir = localInstallDir();
            if (!fs::exists(dir / "y4hrware.exe")) return R"({"success":false,"message":"Y4hrware is not installed"})";
            std::string error;
            if (!installRemoteOrSource(dir, false, error))
                return std::string("{\"success\":false,\"message\":\"") + jsonEscape(error) + "\"}";
            if (!writeInstalledModuleSelection(dir, stripJsonStringArg(req)))
                return R"({"success":false,"message":"Updated, but module selection could not be saved"})";
            return R"({"success":true,"message":"Y4hrware updated"})";
        });

        w.bind(Y4H_OBF("nativeUpdateClip"), [](const std::string&) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            const fs::path dir = localInstallDir();
            if (!fs::exists(dir / "Y4hrware Clip.exe")) return R"({"success":false,"message":"Y4hrware Clip is not installed"})";
            std::string error;
            if (!installRemoteClip(dir, error))
                return std::string("{\"success\":false,\"message\":\"") + jsonEscape(error) + "\"}";
            return R"({"success":true,"message":"Y4hrware Clip updated"})";
        });

        w.bind(Y4H_OBF("nativeApplyModules"), [](const std::string& req) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            const fs::path installDir = localInstallDir();
            if (!fs::exists(installDir / "y4hrware.exe")) {
                return "{\"success\":false,\"message\":\"App not installed\"}";
            }
            if (!writeInstalledModuleSelection(installDir, stripJsonStringArg(req))) {
                return "{\"success\":false,\"message\":\"Module selection could not be saved\"}";
            }
            return "{\"success\":true,\"message\":\"Modules updated\"}";
        });

        w.bind("nativeUninstall", [](const std::string&) -> std::string {
            std::error_code ec;
            fs::remove_all(localInstallDir(), ec);
            if (ec) {
                return "{\"success\":false,\"message\":\"Failed to uninstall\"}";
            }
            return "{\"success\":true,\"message\":\"Uninstalled\"}";
        });

        w.bind(Y4H_OBF("nativeLaunch"), [](const std::string&) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            if (!runInstalledApp()) {
                return "{\"success\":false,\"message\":\"App not installed\"}";
            }
            return "{\"success\":true,\"message\":\"Launching\"}";
        });

        w.bind(Y4H_OBF("nativeLaunchClips"), [](const std::string&) -> std::string {
            if (!g_launcherAuthorized) return Y4H_OBF(R"({"success":false,"message":"Native license verification required"})");
            if (!runInstalledClipApp()) return R"({"success":false,"message":"Y4hrware Clip is not installed"})";
            return R"({"success":true,"message":"Launching Y4hrware Clip"})";
        });

        w.bind("nativeOpenUrl", [](const std::string& req) -> std::string {
            std::string arg = stripJsonStringArg(req);
            std::error_code ec;
            const bool officialDiscord = arg.rfind("https://discord.gg/", 0) == 0;
            const bool discordOAuth = arg.rfind("https://discord.com/oauth2/authorize?", 0) == 0;
            const bool installFolder = fs::equivalent(fs::path(arg), fs::path(localInstallDir()), ec);
            if (!officialDiscord && !discordOAuth && !installFolder) return "false";
            ShellExecuteA(nullptr, "open", arg.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return "true";
        });

        w.set_html(installerHtml);
#ifdef _WIN32
        ShowWindow(launcherWindow, SW_SHOW);
        UpdateWindow(launcherWindow);
#ifndef Y4H_DISABLE_AUTO_UPDATE
        if (launcherWindow) {
            try {
                std::thread([launcherWindow]() {
                    try {
                        if (startLauncherSelfUpdate(launcherWindow))
                            PostMessageW(launcherWindow, WM_CLOSE, 0, 0);
                    } catch (const std::exception& error) {
                        OutputDebugStringA((std::string("Launcher self-update failed: ") + error.what() + "\n").c_str());
                    } catch (...) {
                        OutputDebugStringA("Launcher self-update failed with an unknown error.\n");
                    }
                }).detach();
            } catch (const std::exception& error) {
                OutputDebugStringA((std::string("Could not start launcher self-update: ") + error.what() + "\n").c_str());
            }
        }
#else
        appendLauncherSelfCheckLog("startup: launcher self-update disabled for test build");
#endif
#endif
        w.run();
    } catch (const std::exception& e) {
        MessageBoxA(nullptr, e.what(), "Launcher Error", MB_ICONERROR | MB_OK);
        return 1;
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    return main(__argc, __argv);
}
