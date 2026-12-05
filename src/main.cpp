#include "webview/webview.h"
#include "settings_store.hpp"
#include "macro_document.hpp"
#include "injector.hpp"
#include "clip_recorder.hpp"
#include "roblox_appearance.hpp"
#include "roblox_bootstrapper.hpp"
#include "roblox_startup_policy.hpp"
#include "roblox_cache_cleaner.hpp"
#include "discord_rpc.hpp"
#include "roblox_matchmaking.hpp"
#include "roblox_rpc.hpp"
#include "roblox_deployment.hpp"
#include "license_heartbeat.hpp"
#include "music_controller.hpp"
#ifdef Y4H_APP_PROFILE_STANDALONE
#include "app_profile_selected.hpp"
#elif defined(Y4H_APP_PROFILE_FULL)
#include "app_profile_full.hpp"
#endif
#include "ui_embedded.hpp"
#ifdef Y4H_CLIP_MANAGER_ONLY
#include "clip_manager_embedded.hpp"
#endif
#include "amcache_parser_embedded.hpp"
#include "macro_overlay_embedded.hpp"
#include "music_overlay_embedded.hpp"
#include "changelog_embedded.hpp"
#include "obfuscated_string.hpp"
#include "../update_security.hpp"

#include <iostream>
#include <string>
#include <vector>
#include <array>
#include <mutex>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <chrono>
#include <atomic>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <cstdint>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cwctype>
#include <iomanip>
#include <limits>
#include <deque>
#include <condition_variable>
#include <future>
#include <functional>
#include <memory>
#include <ctime>
#include <cstring>
#include <cstdlib>
#include <string_view>
#include <system_error>
#include <optional>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <dbghelp.h>
#include <gdiplus.h>
#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "gdiplus.lib")
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include "license_state_lock.hpp"
#include <cmath>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <winver.h>
#include <mmsystem.h>
#undef max
#undef min
#include <shellapi.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <winternl.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <psapi.h>
#include <comdef.h>
#pragma comment(lib, "winmm.lib")

#define SystemHandleInformation 16
#define STATUS_INFO_LENGTH_MISMATCH ((NTSTATUS)0xC0000004L)

typedef struct _SYSTEM_HANDLE_TABLE_ENTRY_INFO {
    USHORT UniqueProcessId;
    USHORT CreatorBackTraceIndex;
    UCHAR ObjectTypeIndex;
    UCHAR HandleAttributes;
    USHORT HandleValue;
    PVOID Object;
    ULONG GrantedAccess;
} SYSTEM_HANDLE_TABLE_ENTRY_INFO, *PSYSTEM_HANDLE_TABLE_ENTRY_INFO;

typedef struct _SYSTEM_HANDLE_INFORMATION {
    ULONG NumberOfHandles;
    SYSTEM_HANDLE_TABLE_ENTRY_INFO Handles[1];
} SYSTEM_HANDLE_INFORMATION, *PSYSTEM_HANDLE_INFORMATION;

typedef NTSTATUS (NTAPI *NtQuerySystemInformation_t)(
    ULONG SystemInformationClass,
    PVOID SystemInformation,
    ULONG SystemInformationLength,
    PULONG ReturnLength
);
typedef NTSTATUS (NTAPI *NtQueryObject_t)(
    HANDLE ObjectHandle,
    ULONG ObjectInformationClass,
    PVOID ObjectInformation,
    ULONG ObjectInformationLength,
    PULONG ReturnLength
);

// Global settings
std::atomic<int> g_lagHotkey{0x42};
std::atomic<bool> g_multiInstance{false};
std::atomic<bool> g_macroSystemEnabled{true};
std::atomic<int> g_macroSystemHotkey{0};
std::atomic<bool> g_macroSystemHotkeyEnabled{true};
std::atomic<int> g_replayHotkey{VK_F10};
std::atomic<int> g_replaySeconds{30};

static bool isRobloxForegroundWindow() {
    const HWND foreground = GetForegroundWindow();
    if (!foreground) return false;
    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    if (!processId) return false;

    struct VerifiedRobloxProcess {
        DWORD processId = 0;
        HANDLE process = nullptr;
        ~VerifiedRobloxProcess() {
            if (process) CloseHandle(process);
        }
    };
    static thread_local VerifiedRobloxProcess verified;
    if (verified.processId == processId && verified.process &&
        WaitForSingleObject(verified.process, 0) == WAIT_TIMEOUT) {
        return true;
    }
    if (verified.process) {
        CloseHandle(verified.process);
        verified.process = nullptr;
        verified.processId = 0;
    }

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, processId);
    const bool canCacheProcess = process != nullptr;
    if (!process) process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return false;
    std::wstring path(32768, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    const bool queried = QueryFullProcessImageNameW(process, 0, path.data(), &length) != FALSE;
    if (!queried) {
        CloseHandle(process);
        return false;
    }
    path.resize(length);
    if (_wcsicmp(std::filesystem::path(path).filename().c_str(), L"RobloxPlayerBeta.exe") != 0) {
        CloseHandle(process);
        return false;
    }
    if (canCacheProcess) {
        verified.processId = processId;
        verified.process = process;
    } else {
        CloseHandle(process);
    }
    return true;
}

void closeRobloxMutexes() {
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (!ntdll) return;
    auto pNtQuerySystemInformation = (NtQuerySystemInformation_t)GetProcAddress(ntdll, "NtQuerySystemInformation");
    auto pNtQueryObject = (NtQueryObject_t)GetProcAddress(ntdll, "NtQueryObject");
    if (!pNtQuerySystemInformation || !pNtQueryObject) return;

    std::unordered_set<DWORD> robloxPids;
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe;
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(hSnap, &pe)) {
            do {
                if (wcscmp(pe.szExeFile, L"RobloxPlayerBeta.exe") == 0) {
                    robloxPids.insert(pe.th32ProcessID);
                }
            } while (Process32NextW(hSnap, &pe));
        }
        CloseHandle(hSnap);
    }
    if (robloxPids.empty()) return;

    ULONG size = 1 << 20; // 1 MB
    std::vector<UCHAR> buffer(size);
    NTSTATUS status;
    while ((status = pNtQuerySystemInformation(SystemHandleInformation, buffer.data(), size, nullptr)) == STATUS_INFO_LENGTH_MISMATCH) {
        size *= 2;
        buffer.resize(size);
    }
    if (status != 0) return;

    auto info = reinterpret_cast<PSYSTEM_HANDLE_INFORMATION>(buffer.data());

    struct ProcessHandleCache {
        std::unordered_map<DWORD, HANDLE> handles;
        ~ProcessHandleCache() {
            for (const auto& entry : handles) {
                if (entry.second) CloseHandle(entry.second);
            }
        }
    } processHandleCache;
    processHandleCache.handles.reserve(robloxPids.size());
    std::vector<UCHAR> nameBuffer(8192);
    const HANDLE currentProcess = GetCurrentProcess();

    for (ULONG i = 0; i < info->NumberOfHandles; ++i) {
        auto& handleEntry = info->Handles[i];
        const DWORD processId = static_cast<DWORD>(handleEntry.UniqueProcessId);
        if (!robloxPids.count(processId)) continue;

        auto process = processHandleCache.handles.find(processId);
        if (process == processHandleCache.handles.end()) {
            HANDLE handle = OpenProcess(PROCESS_DUP_HANDLE, FALSE, processId);
            process = processHandleCache.handles.emplace(processId, handle).first;
        }
        const HANDLE hProcess = process->second;
        if (!hProcess) continue;

        HANDLE hDup = nullptr;
        if (DuplicateHandle(hProcess, (HANDLE)(uintptr_t)handleEntry.HandleValue, currentProcess, &hDup, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
            ULONG retLen = 0;
            NTSTATUS nameStatus = pNtQueryObject(hDup, 1, nameBuffer.data(), nameBuffer.size(), &retLen);
            if (nameStatus == 0) {
                UNICODE_STRING* us = reinterpret_cast<UNICODE_STRING*>(nameBuffer.data());
                if (us->Buffer && us->Length > 0) {
                    const std::wstring_view name(us->Buffer, us->Length / sizeof(WCHAR));
                    if (name.find(L"ROBLOX_singletonEvent") != std::wstring_view::npos) {
                        HANDLE hClose = nullptr;
                        DuplicateHandle(hProcess, (HANDLE)(uintptr_t)handleEntry.HandleValue, currentProcess, &hClose, 0, FALSE, DUPLICATE_CLOSE_SOURCE);
                        if (hClose) CloseHandle(hClose);
                    }
                }
            }
            CloseHandle(hDup);
        }
    }
}

#if defined(Y4H_APP_PROFILE_STANDALONE)
namespace y4h_current_app_profile = Y4H_APP_PROFILE_NAMESPACE;
#elif defined(Y4H_APP_PROFILE_FULL)
namespace y4h_current_app_profile = y4h_app_profile_full;
#endif



std::atomic<bool> g_multiInstanceThreadRunning{true};

void multiInstanceThreadFunc() {
    while (g_multiInstanceThreadRunning) {
        if (g_multiInstance) {
            closeRobloxMutexes();
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
}
std::atomic<bool> g_lagThreadRunning{true};
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

static std::vector<std::uint8_t> decodeBase64Strict(const std::string& encoded) {
    if (encoded.empty() || encoded.size() > 28U * 1024U * 1024U || encoded.size() % 4 != 0) {
        throw std::runtime_error("The selected file data is invalid or too large.");
    }

    std::array<int, 256> values{};
    values.fill(-1);
    const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::size_t i = 0; i < alphabet.size(); ++i) {
        values[static_cast<unsigned char>(alphabet[i])] = static_cast<int>(i);
    }

    std::size_t padding = 0;
    if (!encoded.empty() && encoded.back() == '=') ++padding;
    if (encoded.size() > 1 && encoded[encoded.size() - 2] == '=') ++padding;
    std::vector<std::uint8_t> decoded;
    decoded.reserve(encoded.size() / 4 * 3 - padding);
    for (std::size_t offset = 0; offset < encoded.size(); offset += 4) {
        const bool lastBlock = offset + 4 == encoded.size();
        const int a = values[static_cast<unsigned char>(encoded[offset])];
        const int b = values[static_cast<unsigned char>(encoded[offset + 1])];
        const int c = encoded[offset + 2] == '=' ? -2 : values[static_cast<unsigned char>(encoded[offset + 2])];
        const int d = encoded[offset + 3] == '=' ? -2 : values[static_cast<unsigned char>(encoded[offset + 3])];
        if (a < 0 || b < 0 || c == -1 || d == -1 || (!lastBlock && (c == -2 || d == -2)) ||
            (c == -2 && d != -2) || (c == -2 && (b & 0x0f) != 0) ||
            (d == -2 && c >= 0 && (c & 0x03) != 0)) {
            throw std::runtime_error("The selected file data is not valid base64.");
        }
        decoded.push_back(static_cast<std::uint8_t>((a << 2) | (b >> 4)));
        if (c >= 0) {
            decoded.push_back(static_cast<std::uint8_t>((b << 4) | (c >> 2)));
            if (d >= 0) decoded.push_back(static_cast<std::uint8_t>((c << 6) | d));
        }
    }
    return decoded;
}

static std::string encodeBase64(const std::vector<std::uint8_t>& bytes) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    encoded.reserve(((bytes.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::uint32_t block = static_cast<std::uint32_t>(bytes[i]) << 16 |
            (i + 1 < bytes.size() ? static_cast<std::uint32_t>(bytes[i + 1]) << 8 : 0) |
            (i + 2 < bytes.size() ? static_cast<std::uint32_t>(bytes[i + 2]) : 0);
        encoded.push_back(alphabet[(block >> 18) & 0x3f]);
        encoded.push_back(alphabet[(block >> 12) & 0x3f]);
        encoded.push_back(i + 1 < bytes.size() ? alphabet[(block >> 6) & 0x3f] : '=');
        encoded.push_back(i + 2 < bytes.size() ? alphabet[block & 0x3f] : '=');
    }
    return encoded;
}

// Y4hrware — desktop app shell
// --------------------------------
// This opens a native window with the UI (ui.html) rendered via a webview
// control (WebView2 on Windows, WebKitGTK on Linux, WKWebView on macOS).
//
// The native functionality exposed to the UI is limited to:
//   - settings persistence (background image, toggle states)
//   - preset files: named .json snapshots of the Fast Flags table, saved
//     in a "presets" folder next to the exe, listed/applied/deleted from
//     the Presets tab, and reachable via "Open Preset Folder"
//   - opening URLs/folders in the OS's default browser/file explorer
//
// There is no process/memory access, no injection, nothing beyond reading
// and writing small local JSON files.

namespace {

#ifndef Y4H_APP_VERSION
#error Y4H_APP_VERSION must be generated from apps/apps.json.
#endif
static constexpr const char* kY4hrwareVersion = Y4H_APP_VERSION;
static constexpr const char kY4hrwareVersionMarker[] =
    "Y4H_EMBEDDED_APP_VERSION=" Y4H_APP_VERSION;
static constexpr const wchar_t* kUpdateHost = L"y4hrware.vercel.app";
static constexpr const char* kTrustedUpdatePrefix = "https://y4hrware.vercel.app/updates/";
static std::atomic<long long> g_uiStartupDurationMs{-1};

static InjectResult runInjectWithMessagePumping(const std::function<InjectResult()>& worker) {
#ifdef _WIN32
    std::promise<InjectResult> promise;
    auto future = promise.get_future();

    std::thread workerThread([&]() {
        try {
            promise.set_value(worker());
        } catch (...) {
            InjectResult failure;
            failure.fail = 1;
            failure.lastError = "Injection thread crashed";
            promise.set_value(failure);
        }
    });

    HANDLE hThread = workerThread.native_handle();
    while (workerThread.joinable()) {
        DWORD waitResult = MsgWaitForMultipleObjects(1, &hThread, FALSE, 100, QS_ALLINPUT);
        if (waitResult == WAIT_OBJECT_0) {
            workerThread.join();
            return future.get();
        }

        if (waitResult == WAIT_OBJECT_0 + 1) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    workerThread.join();
    return future.get();
#else
    return worker();
#endif
}

const std::string kSettingsFile = "settings.json";
const std::string kLicenseFile  = "license.json";
const std::string kFFlagsFile   = "offsets/fflags.json";
Settings g_current;
std::mutex g_currentSettingsMutex;

Settings currentSettingsSnapshot() {
    std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
    return g_current;
}

void currentDisabledModulesSnapshot(std::string& disabledModules) {
    std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
    disabledModules = g_current.disabledModules;
}

template <typename Update>
Settings updateCurrentSettings(Update&& update) {
    std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
    update(g_current);
    return g_current;
}
std::string exeDirectory();
License  g_license;
std::mutex g_licenseMutex;
std::atomic<bool> g_licenseAuthorized{false};
static std::atomic<unsigned> g_usageFlagsApplied{0};
static std::atomic<unsigned> g_usageMacrosRun{0};
std::string g_settingsPath;
std::string g_licensePath;
fs::path g_appStateDirectory;
fs::path g_sharedUserDataDirectory;
fs::path g_sharedLocalDataPath;
static void appendStartupLog(const std::string& msg);
struct ModuleProcessLock {
    std::string module;
#ifdef _WIN32
    HANDLE handle = nullptr;
    fs::path ownerFile;
    DWORD ownerPid = 0;
    ~ModuleProcessLock() {
        if (!handle) return;
        std::error_code error;
        if (!ownerFile.empty() && fs::is_regular_file(ownerFile, error)) {
            try {
                std::ifstream input(ownerFile, std::ios::binary);
                nlohmann::json owner;
                if (input && (input >> owner) && owner.value("pid", 0UL) == ownerPid)
                    fs::remove(ownerFile, error);
            } catch (const nlohmann::json::exception&) {
                appendStartupLog("module lock owner record could not be parsed during cleanup");
            }
        }
        ReleaseMutex(handle);
        CloseHandle(handle);
    }
#endif
};
std::mutex g_moduleProcessLocksMutex;
std::vector<std::unique_ptr<ModuleProcessLock>> g_moduleProcessLocks;
std::unordered_map<std::string, std::string> g_moduleLockConflicts;
std::wstring g_pendingRobloxLaunchUri;
std::mutex g_fastFlagOperationMutex;
std::atomic_bool g_autoInjectionWorkerActive{false};

static bool hasNativeLicense() {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
    return true;
#else
    return g_licenseAuthorized.load(std::memory_order_acquire);
#endif
}

static bool hasOwnerNativeLicense() {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
    return false;
#else
    if (!hasNativeLicense()) return false;
    std::lock_guard<std::mutex> lock(g_licenseMutex);
    std::string role = g_license.role;
    std::transform(role.begin(), role.end(), role.begin(),
        [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    return role == "owner";
#endif
}

static std::string decodeEmbeddedUi(const unsigned char* data, size_t size) {
    std::string decoded(size, '\0');
    for (size_t index = 0; index < size; ++index)
        decoded[index] = static_cast<char>(data[index] ^ ((index * 131u + 90u) & 0xFFu));
    return decoded;
}

static bool isModuleDisabled(std::string_view value, std::string_view module) {
    size_t start = 0;
    while (start <= value.size()) {
        size_t end = value.find(',', start);
        if (end == std::string::npos) end = value.size();
        if (value.substr(start, end - start) == module) return true;
        if (end == value.size()) break;
        start = end + 1;
    }
    return false;
}

static bool isModuleDisabled(const Settings& settings, std::string_view module) {
    return isModuleDisabled(settings.disabledModules, module);
}

// Macro hotkey system (Windows only)
#ifdef _WIN32
static bool applyOverlayCaptureProtection(HWND window, bool enabled) {
    if (!window || !IsWindow(window)) return false;
    if (!enabled) return SetWindowDisplayAffinity(window, WDA_NONE) != FALSE;
    if (SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE)) return true;
    SetWindowDisplayAffinity(window, WDA_NONE);
    return false;
}

static bool applyOverlayCaptureProtection(HWND window) {
    return applyOverlayCaptureProtection(
        window, currentSettingsSnapshot().overlayCaptureProtection);
}

struct MacroHotkey {
    std::string name;
    std::string command;
    int trigger_key;
    std::string execution_mode;
    std::string base_layout;
    std::string user_layout;
    bool owner_macro = false;
};

struct OwnerMacroOverride {
    int trigger_key = 0;
    bool enabled = true;
    std::string keyboard_layout = "qwerty";
};

std::unordered_map<int, MacroHotkey> g_macroHotkeys;
std::unordered_map<std::string, OwnerMacroOverride> g_ownerMacroOverrides;
// Virtual-key codes are bounded to 0..255. A fixed atomic table avoids map
// rehashes while macro worker threads are reading their stop flags.
std::array<std::atomic<bool>, 256> g_macroThreadFlags{};
std::mutex g_macroHotkeys_mutex;
std::array<std::atomic<unsigned char>, 256> g_physicalKeyState{};
struct MacroRuntimeState {
    bool active = false;
    bool triggerPressed = false;
};
std::mutex g_macroRuntimeState_mutex;
std::unordered_map<int, MacroRuntimeState> g_macroRuntimeStates;
std::atomic<bool> g_macroHotkeysThreadRunning{false};
std::atomic<bool> g_macroHotkeysThreadReady{false};
std::atomic<bool> g_macroOverlayVisible{false};
std::atomic<int> g_macroOverlayX{54};
std::atomic<int> g_macroOverlayY{54};
std::atomic<bool> g_macroMergeRepeatedSendKeys{false};
static void updateMacroOverlayWindow();
static void syncMacroOverlayFromSettings(const Settings& settings) {
    g_macroOverlayVisible.store(settings.macroOverlayEnabled);
    g_macroOverlayX.store(settings.macroOverlayX);
    g_macroOverlayY.store(settings.macroOverlayY);
    updateMacroOverlayWindow();
}
HWND g_macroOverlayWindow = nullptr;
std::unique_ptr<webview::webview> g_macroOverlayWebview;
std::atomic<bool> g_macroOverlayReady{false};
bool g_macroOverlayDragging = false;
POINT g_macroOverlayDragOrigin{};
HWND g_musicOverlayWindow = nullptr;
std::unique_ptr<webview::webview> g_musicOverlayWebview;
std::atomic<bool> g_musicOverlayVisible{false};
std::atomic<bool> g_musicOverlayReady{false};
int g_musicOverlayX = -1;
int g_musicOverlayY = -1;
int g_musicOverlayWidth = 360;
int g_musicOverlayHeight = 144;
bool g_musicOverlayCompact = false;
std::uint64_t g_musicOverlayArtworkVersion = 0;
HWND g_musicLyricsOverlayWindow = nullptr;
std::unique_ptr<webview::webview> g_musicLyricsOverlayWebview;
std::atomic<bool> g_musicLyricsOverlayVisible{false};
std::atomic<bool> g_musicLyricsOverlayReady{false};
int g_musicLyricsOverlayX = -1;
int g_musicLyricsOverlayY = -1;
int g_musicLyricsOverlayWidth = 900;
int g_musicLyricsOverlayHeight = 148;
HWND g_musicLyricsCloseHitWindow = nullptr;
std::mutex g_musicLyricsOverlayStateMutex;
nlohmann::json g_musicLyricsOverlayState{
    {"text", "Waiting for synchronized lyrics…"},
    {"available", false}
};
static nlohmann::json toggleMusicOverlay();
static nlohmann::json toggleMusicLyricsOverlay();
static bool setMusicLyricsOverlayVisible(bool visible, std::string* errorMessage = nullptr);
HHOOK g_macroKeyboardHook = nullptr;
constexpr auto kMacroPollInterval = std::chrono::milliseconds(5);
constexpr auto kMacroRepeatDelay = std::chrono::milliseconds(10);

std::atomic<bool> g_primaryWebviewReady{false};
static webview::webview* g_primaryWebviewInstance = nullptr;
static bool shouldUseCompactOverlay(const Settings& settings, HWND window) {
    if (settings.overlayDensity == "compact") return true;
    HMONITOR monitor = window && IsWindow(window)
        ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
    const int workWidth = info.rcWork.right - info.rcWork.left;
    const int workHeight = info.rcWork.bottom - info.rcWork.top;
    return workWidth < 1440 || workHeight < 900;
}
static POINT snapOverlayPosition(HWND window, int x, int y, int width, int height) {
    x = std::clamp(x, -32768, 32767);
    y = std::clamp(y, -32768, 32767);
    const int centerX = x + width / 2;
    const int centerY = y + height / 2;
    HMONITOR monitor = window && IsWindow(window)
        ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(POINT{centerX, centerY}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return POINT{x, y};

    constexpr int snapDistance = 24;
    const RECT& work = info.rcWork;
    const int workLeft = static_cast<int>(work.left);
    const int workTop = static_cast<int>(work.top);
    const int workRight = static_cast<int>(work.right);
    const int workBottom = static_cast<int>(work.bottom);
    const int maxX = std::max(workLeft, workRight - width);
    const int maxY = std::max(workTop, workBottom - height);
    x = std::clamp(x, workLeft, maxX);
    y = std::clamp(y, workTop, maxY);
    if (std::abs(x - workLeft) <= snapDistance) x = workLeft;
    if (std::abs((x + width) - workRight) <= snapDistance) x = maxX;
    if (std::abs(y - workTop) <= snapDistance) y = workTop;
    if (std::abs((y + height) - workBottom) <= snapDistance) y = maxY;
    return POINT{x, y};
}
// Forward declarations for macro execution functions
static std::string runMacroAsync(const std::string& commandText, const std::string& baseLayout = "", const std::string& userLayout = "");
static void runMacroSequence(const std::string& commandText, const std::string& baseLayout = "",
                             const std::string& userLayout = "", bool ownerMacro = false);
static bool sendInputKey(WORD vk, bool down, bool extended = false);
static std::optional<std::string> validateMacroCommandText(const std::string& commandText);

static std::string getTriggerKeyLabel(int triggerKey);

// Forward declarations

static std::string toFileUrl(const std::filesystem::path&);
void macroHotkeysThreadFunc();
#endif

// The webview library wraps each JS-side call's arguments in a JSON array,
// e.g. calling nativeSaveSettings({...}) on the JS side arrives here as
// the string "[{...}]". We only ever bind functions with 0 or 1 argument,
// so stripping the outer [ ] is enough to get back the plain JSON object.
std::string stripArrayWrapper(const std::string& req) {
    if (req.size() >= 2 && req.front() == '[' && req.back() == ']') {
        return req.substr(1, req.size() - 2);
    }
    return req;
}

static nlohmann::json submitMusicControlRequest(const std::string& req) {
    try {
        auto payload = nlohmann::json::parse(stripArrayWrapper(req));
        if (payload.is_string()) {
            payload = nlohmann::json::parse(payload.get<std::string>());
        }
        if (!payload.is_object() || !payload.contains("action") ||
            !payload["action"].is_string()) {
            throw std::runtime_error("Invalid music control request.");
        }

        const auto action = payload["action"].get<std::string>();
        double value = 0.0;
        std::string sessionId;
        if (action == "seek") {
            if (!payload.contains("positionMs") || !payload["positionMs"].is_number()) {
                throw std::runtime_error("Playback position must be a number.");
            }
            value = payload["positionMs"].get<double>();
        } else if (action == "volume") {
            if (!payload.contains("value") || !payload["value"].is_number()) {
                throw std::runtime_error("System volume must be a number between 0 and 1.");
            }
            value = payload["value"].get<double>();
        } else if (action == "selectSession") {
            if (!payload.contains("sessionId") || !payload["sessionId"].is_string()) {
                throw std::runtime_error("A Windows media session must be selected.");
            }
            sessionId = payload["sessionId"].get<std::string>();
        }
        return y4hrware::music::submitCommand(action, value, std::move(sessionId));
    } catch (const std::exception& error) {
        return {{"success", false}, {"error", error.what()}};
    }
}

// Extracts a single quoted string argument from a webview-bound call,
// e.g. openExternalUrl("https://...") arrives here as the raw request
// string `["https://..."]`. This just strips the array + quotes.
std::string extractSingleStringArg(const std::string& req) {
    std::string inner = stripArrayWrapper(req);
    if (inner.size() >= 2 && inner.front() == '"' && inner.back() == '"') {
        return inner.substr(1, inner.size() - 2);
    }
    return inner;
}

// Opens a URL in the user's default browser. Purely a convenience action
// (e.g. the Discord button) — no process/memory access involved.
void openExternalUrl(const std::string& url) {
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif __APPLE__
    std::string cmd = "open \"" + url + "\"";
    std::system(cmd.c_str());
#else
    std::string cmd = "xdg-open \"" + url + "\"";
    std::system(cmd.c_str());
#endif
}

static std::string toFileUrl(const std::filesystem::path& p) {
    // Convert filesystem path to a file URL (basic implementation)
    std::string pathStr = p.generic_u8string();
    std::replace(pathStr.begin(), pathStr.end(), '\\', '/');
    if (pathStr.size() >= 2 && pathStr[1] == ':') {
        // Windows drive letter, prepend an extra slash per file URL spec
        return "file:///" + pathStr;
    }
    return "file://" + pathStr;
}


#ifdef _WIN32
static std::wstring safeRobloxProfileId(const std::string& value) {
    std::wstring result;
    for (unsigned char ch : value) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_') {
            result.push_back(static_cast<wchar_t>(ch));
        }
    }
    if (result.size() > 48) result.resize(48);
    return result;
}

static fs::path robloxAccountProfilesRoot() {
    wchar_t localAppData[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localAppData)))
        return fs::current_path() / "RobloxAccounts";
    return fs::path(localAppData) / "Y4hrware" / "RobloxAccounts";
}

static fs::path findEdgeExecutable() {
    const wchar_t* registryPaths[] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\msedge.exe",
        L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\App Paths\\msedge.exe"
    };
    for (const wchar_t* registryPath : registryPaths) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, registryPath, 0, KEY_READ, &key) != ERROR_SUCCESS) continue;
        wchar_t value[32768]{};
        DWORD bytes = sizeof(value);
        const LONG read = RegQueryValueExW(key, nullptr, nullptr, nullptr,
                                           reinterpret_cast<BYTE*>(value), &bytes);
        RegCloseKey(key);
        if (read == ERROR_SUCCESS && value[0] && fs::exists(value)) return fs::path(value);
    }
    const wchar_t* programFilesX86 = _wgetenv(L"ProgramFiles(x86)");
    if (programFilesX86) {
        const fs::path candidate = fs::path(programFilesX86) / "Microsoft" / "Edge" / "Application" / "msedge.exe";
        if (fs::exists(candidate)) return candidate;
    }
    const wchar_t* programFiles = _wgetenv(L"ProgramFiles");
    if (programFiles) {
        const fs::path candidate = fs::path(programFiles) / "Microsoft" / "Edge" / "Application" / "msedge.exe";
        if (fs::exists(candidate)) return candidate;
    }
    return {};
}

static nlohmann::json openRobloxAccountProfile(const std::string& profileId,
                                               const std::string& placeId) {
    const std::wstring safeId = safeRobloxProfileId(profileId);
    if (safeId.empty()) return {{"success", false}, {"error", "Invalid account profile."}};
    if (!placeId.empty() && !std::all_of(placeId.begin(), placeId.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; }))
        return {{"success", false}, {"error", "Place ID must contain digits only."}};
    const fs::path edge = findEdgeExecutable();
    if (edge.empty()) return {{"success", false}, {"error", "Microsoft Edge is required for isolated Roblox sessions."}};
    const fs::path profile = robloxAccountProfilesRoot() / safeId;
    std::error_code error;
    fs::create_directories(profile, error);
    if (error) return {{"success", false}, {"error", "Unable to create the isolated account profile."}};
    const std::wstring url = placeId.empty()
        ? L"https://www.roblox.com/home"
        : L"https://www.roblox.com/games/" + std::wstring(placeId.begin(), placeId.end());
    const std::wstring arguments = L"--user-data-dir=\"" + profile.wstring() +
        L"\" --no-first-run --disable-sync --app=\"" + url + L"\"";
    const auto launched = reinterpret_cast<INT_PTR>(ShellExecuteW(
        nullptr, L"open", edge.c_str(), arguments.c_str(), nullptr, SW_SHOWNORMAL));
    return {{"success", launched > 32},
            {"error", launched > 32 ? "" : "Unable to open the isolated Roblox session."}};
}
#endif

#ifdef _WIN32
std::string exeDirectory() {
    wchar_t pathBuf[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, pathBuf, MAX_PATH);
    std::wstring wpath(pathBuf, len);
    size_t slash = wpath.find_last_of(L"\\/");
    std::wstring wdir = (slash == std::wstring::npos) ? L"." : wpath.substr(0, slash);

    int size = WideCharToMultiByte(CP_UTF8, 0, wdir.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string dir(size > 0 ? size - 1 : 0, '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, wdir.c_str(), -1, &dir[0], size, nullptr, nullptr);
    }
    return dir;
}

#ifdef _WIN32
static WNDPROC g_originalWndProc = nullptr;
static HWND g_mainWindow = nullptr;
static NOTIFYICONDATAW g_trayIcon{};
static bool g_trayIconAdded = false;

static HWND g_replayToastWindow = nullptr;
static std::wstring g_replayToastTitle = L"Clip saved";
static std::wstring g_replayToastFilename;
static ULONGLONG g_replayToastStartedAt = 0;
static ULONGLONG g_replayToastDurationMs = 2750;
static constexpr UINT_PTR kReplayToastTimer = 73;
static constexpr int kReplayToastWidth = 420;
static constexpr int kReplayToastHeight = 88;
static constexpr int kMainWindowExpandedWidth = 1180;
static constexpr int kMainWindowExpandedHeight = 760;
static constexpr int kMainWindowStartupWidth = (kMainWindowExpandedWidth * 2 + 1) / 3;
static constexpr int kMainWindowStartupHeight = (kMainWindowExpandedHeight * 2 + 1) / 3;
static constexpr UINT_PTR kMainWindowExpansionTimer = 74;
static constexpr UINT kMainWindowExpansionFrameIntervalMs = 1;

struct MainWindowExpansion {
    bool active = false;
    bool highResolutionTimerActive = false;
    LONGLONG startedAtTicks = 0;
    LONGLONG ticksPerSecond = 0;
    UINT durationMs = 0;
    double centerX = 0.0;
    double centerY = 0.0;
    int startWidth = 0;
    int startHeight = 0;
    int targetWidth = 0;
    int targetHeight = 0;
    int lastAppliedWidth = 0;
    int lastAppliedHeight = 0;
};

static MainWindowExpansion g_mainWindowExpansion;

static bool centerMainWindowOnPrimaryMonitor(HWND hwnd, std::string& error) {
    RECT windowBounds{};
    if (!GetWindowRect(hwnd, &windowBounds)) {
        error = "Could not read the main window bounds for startup centering (error " +
            std::to_string(GetLastError()) + ").";
        return false;
    }

    const HMONITOR primaryMonitor =
        MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!primaryMonitor || !GetMonitorInfoW(primaryMonitor, &monitorInfo)) {
        error = "Could not read the primary monitor bounds for startup centering (error " +
            std::to_string(GetLastError()) + ").";
        return false;
    }

    const RECT& screen = monitorInfo.rcMonitor;
    const int width = windowBounds.right - windowBounds.left;
    const int height = windowBounds.bottom - windowBounds.top;
    const int x = screen.left + ((screen.right - screen.left) - width) / 2;
    const int y = screen.top + ((screen.bottom - screen.top) - height) / 2;

    SetLastError(ERROR_SUCCESS);
    if (!SetWindowPos(hwnd, nullptr, x, y, 0, 0,
            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)) {
        error = "Could not center the main window on the primary monitor (error " +
            std::to_string(GetLastError()) + ").";
        return false;
    }
    return true;
}

static void stopMainWindowExpansion(HWND hwnd) {
    KillTimer(hwnd, kMainWindowExpansionTimer);
    if (g_mainWindowExpansion.highResolutionTimerActive) {
        const MMRESULT result = timeEndPeriod(1);
        g_mainWindowExpansion.highResolutionTimerActive = false;
        if (result != TIMERR_NOERROR) {
            appendStartupLog("window opening: could not restore the system timer resolution (error " +
                std::to_string(result) + ").");
        }
    }
    g_mainWindowExpansion.active = false;
}

static int interpolateWindowDimension(int start, int target, double progress) {
    const double clampedProgress = std::clamp(progress, 0.0, 1.0);
    const double easedProgress =
        clampedProgress * clampedProgress * (3.0 - 2.0 * clampedProgress);
    const int interpolated = start +
        static_cast<int>((target - start) * easedProgress + 0.5);
    return std::clamp(interpolated + interpolated % 2, start, target);
}

static void updateMainWindowExpansion(HWND hwnd) {
    if (!g_mainWindowExpansion.active) {
        stopMainWindowExpansion(hwnd);
        return;
    }

    LARGE_INTEGER currentTicks{};
    if (!QueryPerformanceCounter(&currentTicks)) {
        stopMainWindowExpansion(hwnd);
        appendStartupLog("window opening: high-resolution animation clock is unavailable.");
        return;
    }

    const double elapsedMs = static_cast<double>(
        currentTicks.QuadPart - g_mainWindowExpansion.startedAtTicks) * 1000.0 /
        static_cast<double>(g_mainWindowExpansion.ticksPerSecond);
    const double progress = g_mainWindowExpansion.durationMs == 0 ? 1.0 :
        std::min(1.0, elapsedMs / g_mainWindowExpansion.durationMs);
    const int width = interpolateWindowDimension(g_mainWindowExpansion.startWidth,
        g_mainWindowExpansion.targetWidth, progress);
    const int height = interpolateWindowDimension(g_mainWindowExpansion.startHeight,
        g_mainWindowExpansion.targetHeight, progress);

    if (width != g_mainWindowExpansion.lastAppliedWidth ||
        height != g_mainWindowExpansion.lastAppliedHeight) {
        SetLastError(ERROR_SUCCESS);
        if (!SetWindowPos(hwnd, nullptr,
                static_cast<int>(std::lround(g_mainWindowExpansion.centerX - width / 2.0)),
                static_cast<int>(std::lround(g_mainWindowExpansion.centerY - height / 2.0)),
                width, height, SWP_NOZORDER | SWP_NOACTIVATE)) {
            const DWORD resizeError = GetLastError();
            stopMainWindowExpansion(hwnd);
            appendStartupLog("window opening: could not resize the main window (error " +
                std::to_string(resizeError) + ").");
            return;
        }
        g_mainWindowExpansion.lastAppliedWidth = width;
        g_mainWindowExpansion.lastAppliedHeight = height;
    }

    if (progress >= 1.0) {
        stopMainWindowExpansion(hwnd);
    }
}

static bool expandMainWindow(UINT durationMs, std::string& error) {
    const HWND hwnd = g_mainWindow;
    if (!hwnd || !IsWindow(hwnd)) {
        error = "Main application window is unavailable.";
        return false;
    }

    RECT rect{};
    if (!GetWindowRect(hwnd, &rect)) {
        error = "Could not read the main application window bounds.";
        return false;
    }

    const int currentWidth = rect.right - rect.left;
    const int currentHeight = rect.bottom - rect.top;
    const double centerX = rect.left + currentWidth / 2.0;
    const double centerY = rect.top + currentHeight / 2.0;
    const int startWidth = currentWidth & ~1;
    const int startHeight = currentHeight & ~1;
    int targetWidth = currentWidth < kMainWindowExpandedWidth
        ? kMainWindowExpandedWidth : currentWidth;
    int targetHeight = currentHeight < kMainWindowExpandedHeight
        ? kMainWindowExpandedHeight : currentHeight;
    if (targetWidth % 2 != 0) ++targetWidth;
    if (targetHeight % 2 != 0) ++targetHeight;
    if (currentWidth == targetWidth && currentHeight == targetHeight) return true;

    stopMainWindowExpansion(hwnd);
    if (durationMs >= 2 && IsWindowVisible(hwnd)) {
        LARGE_INTEGER timerFrequency{};
        LARGE_INTEGER startedAtTicks{};
        if (!QueryPerformanceFrequency(&timerFrequency) ||
            !QueryPerformanceCounter(&startedAtTicks)) {
            error = "Could not initialize the high-resolution window animation clock.";
            return false;
        }

        if ((currentWidth != startWidth || currentHeight != startHeight) &&
            !SetWindowPos(hwnd, nullptr,
                static_cast<int>(std::lround(centerX - startWidth / 2.0)),
                static_cast<int>(std::lround(centerY - startHeight / 2.0)),
                startWidth, startHeight, SWP_NOZORDER | SWP_NOACTIVATE)) {
            error = "Could not align the main window for its opening animation (error " +
                std::to_string(GetLastError()) + ").";
            return false;
        }

        g_mainWindowExpansion = {
            true,
            false,
            startedAtTicks.QuadPart,
            timerFrequency.QuadPart,
            durationMs,
            centerX,
            centerY,
            startWidth,
            startHeight,
            targetWidth,
            targetHeight,
            startWidth,
            startHeight
        };
        const MMRESULT timerResolutionResult = timeBeginPeriod(1);
        g_mainWindowExpansion.highResolutionTimerActive =
            timerResolutionResult == TIMERR_NOERROR;
        const UINT frameInterval = g_mainWindowExpansion.highResolutionTimerActive
            ? kMainWindowExpansionFrameIntervalMs : 16;
        if (!g_mainWindowExpansion.highResolutionTimerActive) {
            appendStartupLog("window opening: high-resolution timer unavailable (error " +
                std::to_string(timerResolutionResult) + "); using the standard timer.");
        }
        if (!SetTimer(hwnd, kMainWindowExpansionTimer, frameInterval, nullptr)) {
            stopMainWindowExpansion(hwnd);
            error = "Could not start the main window opening animation.";
            return false;
        }
        return true;
    }

    SetLastError(ERROR_SUCCESS);
    if (!SetWindowPos(hwnd, nullptr,
            static_cast<int>(std::lround(rect.left + currentWidth / 2.0 - targetWidth / 2.0)),
            static_cast<int>(std::lround(rect.top + currentHeight / 2.0 - targetHeight / 2.0)),
            targetWidth, targetHeight, SWP_NOZORDER | SWP_NOACTIVATE)) {
        const DWORD resizeError = GetLastError();
        error = "Could not resize the main application window (error " +
            std::to_string(resizeError) + ").";
        return false;
    }
    return true;
}

static void addReplayToastRoundedRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& rect,
                                      Gdiplus::REAL radius) {
    const Gdiplus::REAL diameter = radius * 2.0f;
    path.StartFigure();
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter, 270.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter,
                diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter, 90.0f, 90.0f);
    path.CloseFigure();
}

static void renderReplayToast(HWND hwnd, BYTE windowAlpha) {
    static ULONG_PTR gdiplusToken = 0;
    if (!gdiplusToken) {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&gdiplusToken, &input, nullptr) != Gdiplus::Ok) return;
    }

    Gdiplus::Bitmap bitmap(kReplayToastWidth, kReplayToastHeight, PixelFormat32bppPARGB);
    Gdiplus::Graphics graphics(&bitmap);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    graphics.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

    const Gdiplus::RectF cardRect(6.0f, 5.0f, 408.0f, 78.0f);
    Gdiplus::GraphicsPath cardPath;
    addReplayToastRoundedRect(cardPath, cardRect, 7.0f);
    Gdiplus::SolidBrush card(Gdiplus::Color(246, 27, 30, 35));
    graphics.FillPath(&card, &cardPath);
    Gdiplus::Pen border(Gdiplus::Color(105, 112, 119, 128), 1.0f);
    graphics.DrawPath(&border, &cardPath);

    Gdiplus::GraphicsPath accentPath;
    addReplayToastRoundedRect(accentPath, Gdiplus::RectF(7.0f, 17.0f, 3.0f, 54.0f), 1.5f);
    Gdiplus::SolidBrush accent(Gdiplus::Color(255, 102, 177, 118));
    graphics.FillPath(&accent, &accentPath);

    Gdiplus::FontFamily family(L"Segoe UI");
    Gdiplus::Font titleFont(&family, 15.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font detailFont(&family, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush titleBrush(Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::SolidBrush detailBrush(Gdiplus::Color(255, 184, 187, 198));
    Gdiplus::StringFormat format;
    format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::StringFormat detailFormat;
    detailFormat.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    detailFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    const Gdiplus::RectF titleBounds(22.0f, 10.0f, 378.0f, 24.0f);
    const Gdiplus::RectF detailBounds(22.0f, 35.0f, 378.0f, 42.0f);
    graphics.DrawString(g_replayToastTitle.c_str(), -1, &titleFont, titleBounds, &format, &titleBrush);
    const std::wstring detail = g_replayToastFilename.empty()
        ? L"Saved to Clip Manager" : g_replayToastFilename;
    graphics.DrawString(detail.c_str(), -1, &detailFont, detailBounds, &detailFormat, &detailBrush);

    HBITMAP rendered = nullptr;
    if (bitmap.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &rendered) != Gdiplus::Ok || !rendered) return;
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    HGDIOBJ oldBitmap = SelectObject(memory, rendered);
    RECT windowRect{};
    GetWindowRect(hwnd, &windowRect);
    POINT destination{windowRect.left, windowRect.top};
    POINT source{0, 0};
    SIZE size{kReplayToastWidth, kReplayToastHeight};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, windowAlpha, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd, screen, &destination, &size, memory, &source, 0, &blend, ULW_ALPHA);
    SelectObject(memory, oldBitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    DeleteObject(rendered);
}

static LRESULT CALLBACK replayToastWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER: {
        if (wParam != kReplayToastTimer) break;
        const ULONGLONG elapsed = GetTickCount64() - g_replayToastStartedAt;
        constexpr ULONGLONG fadeInMs = 150;
        const ULONGLONG finishMs = g_replayToastDurationMs;
        const ULONGLONG holdUntilMs = finishMs > 300 ? finishMs - 300 : finishMs;
        BYTE alpha = 242;
        if (elapsed < fadeInMs) {
            alpha = static_cast<BYTE>(std::max<ULONGLONG>(1, (242 * elapsed) / fadeInMs));
        } else if (elapsed > holdUntilMs && elapsed < finishMs) {
            alpha = static_cast<BYTE>(std::max<ULONGLONG>(1, (242 * (finishMs - elapsed)) / (finishMs - holdUntilMs)));
        } else if (elapsed >= finishMs) {
            KillTimer(hwnd, kReplayToastTimer);
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        renderReplayToast(hwnd, alpha);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void showOverlayNotification(const std::wstring& title, const std::wstring& detail,
                                    ULONGLONG durationMs, bool topCenter) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = replayToastWndProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = L"Y4hrwareReplayToast";
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        registered = RegisterClassExW(&windowClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
    if (!registered) return;

    if (!g_replayToastWindow || !IsWindow(g_replayToastWindow)) {
        g_replayToastWindow = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            L"Y4hrwareReplayToast", L"", WS_POPUP,
            0, 0, kReplayToastWidth, kReplayToastHeight,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!g_replayToastWindow) return;
        applyOverlayCaptureProtection(g_replayToastWindow);
    }

    g_replayToastTitle = title;
    g_replayToastFilename = detail;
    g_replayToastDurationMs = (std::max<ULONGLONG>)(durationMs, 1000);
    g_replayToastStartedAt = GetTickCount64();
    HMONITOR monitor = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    GetMonitorInfoW(monitor, &monitorInfo);
    const int x = topCenter
        ? monitorInfo.rcWork.left + ((monitorInfo.rcWork.right - monitorInfo.rcWork.left) - kReplayToastWidth) / 2
        : monitorInfo.rcWork.right - kReplayToastWidth - 20;
    const int y = topCenter ? monitorInfo.rcWork.top + 28
        : monitorInfo.rcWork.bottom - kReplayToastHeight - 20;
    SetWindowRgn(g_replayToastWindow, nullptr, FALSE);
    SetWindowPos(g_replayToastWindow, HWND_TOPMOST, x, y,
        kReplayToastWidth, kReplayToastHeight,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
    renderReplayToast(g_replayToastWindow, 1);
    KillTimer(g_replayToastWindow, kReplayToastTimer);
    SetTimer(g_replayToastWindow, kReplayToastTimer, 16, nullptr);
}

static void showReplaySavedNotification(const std::wstring& filename) {
    showOverlayNotification(L"Clip saved",
        filename.empty() ? L"Saved to Clip Manager" : filename, 2750, false);
}

static void showRobloxServerNotification(const std::wstring& location, const std::wstring& ping) {
    const std::wstring detail = L"Location: " + location + L"\nPing: " + ping;
    showOverlayNotification(L"Server joined", detail, 7000, false);
}

static std::string extractWebviewJsonPayload(const std::string& req) {
    try {
        const auto args = nlohmann::json::parse(req);
        if (args.is_array() && !args.empty() && args[0].is_string()) {
            return args[0].get<std::string>();
        }
    } catch (...) {
    }
    return extractSingleStringArg(req);
}

static void showLicenseRevokedNotification() {
    if (!g_trayIconAdded) return;
    g_trayIcon.uFlags = NIF_INFO;
    wcscpy_s(g_trayIcon.szInfoTitle, L"Y4hrware license revoked");
    wcscpy_s(g_trayIcon.szInfo, L"You were kicked by an administrator and your license has been revoked.");
    g_trayIcon.dwInfoFlags = NIIF_WARNING;
    g_trayIcon.uTimeout = 4500;
    Shell_NotifyIconW(NIM_MODIFY, &g_trayIcon);
    g_trayIcon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
}
static constexpr UINT kTrayCallbackMessage = WM_APP + 42;
static constexpr UINT kTrayOpenCommand = 41001;
static constexpr UINT kTrayExitCommand = 41002;
static constexpr UINT kTrayBootstrapperCommand = 41003;
static constexpr UINT kTraySplashCommand = 41004;
static constexpr UINT kTrayMenuActionMessage = WM_APP + 43;
static HWND g_robloxBootstrapSplashWindow = nullptr;
static HWND g_trayMenuWindow = nullptr;
static std::vector<UINT> g_trayMenuCommands;
static int g_trayMenuHoveredRow = -1;
static bool g_trayMenuHasFocus = false;
static constexpr int kTrayMenuWidth = 300;
static constexpr int kTrayMenuRowHeight = 46;
static void appendStartupLog(const std::string& msg);

static void showMainWindowFromTray() {
    if (!g_mainWindow) return;
    ShowWindow(g_mainWindow, SW_RESTORE);
    SetForegroundWindow(g_mainWindow);
}

static void showRobloxLauncherFromTray() {
    showMainWindowFromTray();
    if (g_primaryWebviewReady.load() && g_primaryWebviewInstance) {
        g_primaryWebviewInstance->eval(
            "if(typeof window.switchTab==='function')window.switchTab('bootstrapper');");
    } else {
        appendStartupLog("Roblox Launcher could not be opened because the main WebView is not ready.");
    }
}

static COLORREF trayMenuColor(const std::string& value, COLORREF fallback);
static COLORREF blendTrayMenuColors(COLORREF first, COLORREF second, unsigned secondWeight);

static const wchar_t* trayMenuItemText(UINT itemId) {
    switch (itemId) {
    case kTrayOpenCommand: return L"Open Y4hrware";
    case kTrayBootstrapperCommand: return L"Roblox Launcher";
    case kTraySplashCommand:
        return IsWindowVisible(g_robloxBootstrapSplashWindow)
            ? L"Hide launch splash" : L"Show launch splash";
    case kTrayExitCommand: return L"Quit Y4hrware";
    default: return L"";
    }
}

static int trayMenuRowTop(size_t index) {
    int top = 66;
    for (size_t row = 0; row < index; ++row) {
        top += kTrayMenuRowHeight;
        if (g_trayMenuCommands[row] == kTrayBootstrapperCommand)
            top += 10;
    }
    if (index < g_trayMenuCommands.size() &&
        g_trayMenuCommands[index] == kTrayExitCommand) top += 10;
    return top;
}

static int trayMenuHeight() {
    if (g_trayMenuCommands.empty()) return 100;
    return trayMenuRowTop(g_trayMenuCommands.size() - 1) + kTrayMenuRowHeight + 10;
}

static void drawTrayMenuGlyph(Gdiplus::Graphics& graphics, UINT command,
                              const Gdiplus::RectF& bounds, Gdiplus::Color accent) {
    Gdiplus::SolidBrush iconBackground(Gdiplus::Color(28, accent.GetR(), accent.GetG(), accent.GetB()));
    graphics.FillEllipse(&iconBackground, bounds);
    Gdiplus::Pen iconPen(Gdiplus::Color(235, accent.GetR(), accent.GetG(), accent.GetB()), 1.7f);
    iconPen.SetStartCap(Gdiplus::LineCapRound);
    iconPen.SetEndCap(Gdiplus::LineCapRound);
    iconPen.SetLineJoin(Gdiplus::LineJoinRound);
    const float cx = bounds.X + bounds.Width / 2.0f;
    const float cy = bounds.Y + bounds.Height / 2.0f;
    if (command == kTrayOpenCommand) {
        graphics.DrawRectangle(&iconPen, cx - 6.5f, cy - 5.0f, 13.0f, 10.0f);
        graphics.DrawLine(&iconPen, cx - 6.0f, cy - 2.0f, cx + 6.0f, cy - 2.0f);
    } else if (command == kTrayBootstrapperCommand) {
        Gdiplus::PointF diamond[] = {
            {cx, cy - 7.0f}, {cx + 7.0f, cy}, {cx, cy + 7.0f}, {cx - 7.0f, cy}
        };
        graphics.DrawPolygon(&iconPen, diamond, 4);
    } else if (command == kTraySplashCommand) {
        Gdiplus::GraphicsPath windowPath;
        addReplayToastRoundedRect(windowPath,
            Gdiplus::RectF(cx - 7.0f, cy - 5.0f, 14.0f, 10.0f), 2.0f);
        graphics.DrawPath(&iconPen, &windowPath);
        graphics.DrawLine(&iconPen, cx - 4.0f, cy + 2.0f, cx + 4.0f, cy + 2.0f);
    } else {
        graphics.DrawArc(&iconPen, cx - 5.5f, cy - 5.5f, 11.0f, 11.0f, 42.0f, 276.0f);
        graphics.DrawLine(&iconPen, cx, cy - 8.0f, cx, cy - 1.0f);
    }
}

static void renderTrayMenu(HWND hwnd) {
    static ULONG_PTR gdiplusToken = 0;
    if (!gdiplusToken) {
        Gdiplus::GdiplusStartupInput startup;
        if (Gdiplus::GdiplusStartup(&gdiplusToken, &startup, nullptr) != Gdiplus::Ok) {
            appendStartupLog("GDI+ could not initialize the tray menu.");
            return;
        }
    }

    const int width = kTrayMenuWidth;
    const int height = trayMenuHeight();
    Gdiplus::Bitmap bitmap(width, height, PixelFormat32bppARGB);
    Gdiplus::Graphics graphics(&bitmap);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

    const Settings settings = currentSettingsSnapshot();
    const COLORREF surfaceRef = trayMenuColor(settings.uiSurfaceColor, RGB(18, 18, 18));
    const COLORREF accentRef = trayMenuColor(settings.uiAccentColor, RGB(74, 222, 128));
    const COLORREF textRef = trayMenuColor(settings.uiTextColor, RGB(238, 241, 250));
    const Gdiplus::Color surface(255, GetRValue(surfaceRef), GetGValue(surfaceRef), GetBValue(surfaceRef));
    const Gdiplus::Color accent(255, GetRValue(accentRef), GetGValue(accentRef), GetBValue(accentRef));
    const Gdiplus::Color foreground(255, GetRValue(textRef), GetGValue(textRef), GetBValue(textRef));
    const Gdiplus::Color muted(155, GetRValue(textRef), GetGValue(textRef), GetBValue(textRef));
    const Gdiplus::RectF panel(7.0f, 7.0f, static_cast<float>(width - 14), static_cast<float>(height - 14));

    for (int layer = 5; layer >= 1; --layer) {
        const float expand = static_cast<float>(layer);
        Gdiplus::GraphicsPath shadowPath;
        addReplayToastRoundedRect(shadowPath,
            Gdiplus::RectF(panel.X - expand, panel.Y - expand + 2.0f,
                panel.Width + expand * 2, panel.Height + expand * 2), 15.0f + expand);
        Gdiplus::SolidBrush shadow(Gdiplus::Color(static_cast<BYTE>(4 + (6 - layer) * 3), 0, 0, 0));
        graphics.FillPath(&shadow, &shadowPath);
    }
    Gdiplus::GraphicsPath panelPath;
    addReplayToastRoundedRect(panelPath, panel, 15.0f);
    Gdiplus::SolidBrush panelBrush(surface);
    graphics.FillPath(&panelBrush, &panelPath);
    Gdiplus::Pen border(Gdiplus::Color(36, foreground.GetR(), foreground.GetG(), foreground.GetB()), 1.0f);
    graphics.DrawPath(&border, &panelPath);

    Gdiplus::FontFamily family(L"Segoe UI");
    Gdiplus::Font titleFont(&family, 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font subtitleFont(&family, 10.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font itemFont(&family, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat textFormat;
    textFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    textFormat.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush foregroundBrush(foreground);
    Gdiplus::SolidBrush mutedBrush(muted);
    Gdiplus::SolidBrush accentBrush(accent);
    Gdiplus::RectF logo(20.0f, 19.0f, 34.0f, 34.0f);
    Gdiplus::SolidBrush logoBrush(Gdiplus::Color(34, accent.GetR(), accent.GetG(), accent.GetB()));
    graphics.FillEllipse(&logoBrush, logo);
    Gdiplus::Font logoFont(&family, 15.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    graphics.DrawString(L"Y", 1, &logoFont, Gdiplus::RectF(logo.X, logo.Y - 0.5f,
        logo.Width, logo.Height), &textFormat, &accentBrush);
    graphics.DrawString(L"Y4hrware", -1, &titleFont, Gdiplus::RectF(64.0f, 18.0f, 205.0f, 19.0f),
        &textFormat, &foregroundBrush);
    graphics.DrawString(L"Running in background", -1, &subtitleFont,
        Gdiplus::RectF(64.0f, 36.0f, 205.0f, 15.0f), &textFormat, &mutedBrush);

    Gdiplus::Pen divider(Gdiplus::Color(24, foreground.GetR(), foreground.GetG(), foreground.GetB()), 1.0f);
    graphics.DrawLine(&divider, 20.0f, 62.0f, static_cast<float>(width - 20), 62.0f);
    for (size_t index = 0; index < g_trayMenuCommands.size(); ++index) {
        const UINT command = g_trayMenuCommands[index];
        const int top = trayMenuRowTop(index);
        Gdiplus::RectF row(14.0f, static_cast<float>(top),
            static_cast<float>(width - 28), static_cast<float>(kTrayMenuRowHeight - 2));
        if (static_cast<int>(index) == g_trayMenuHoveredRow) {
            Gdiplus::GraphicsPath hoverPath;
            addReplayToastRoundedRect(hoverPath, row, 9.0f);
            Gdiplus::SolidBrush hover(Gdiplus::Color(22, accent.GetR(), accent.GetG(), accent.GetB()));
            graphics.FillPath(&hover, &hoverPath);
        }
        if (command == kTrayExitCommand) {
            graphics.DrawLine(&divider, 22.0f, static_cast<float>(top - 7),
                static_cast<float>(width - 22), static_cast<float>(top - 7));
        }
        drawTrayMenuGlyph(graphics, command,
            Gdiplus::RectF(25.0f, static_cast<float>(top + 7), 28.0f, 28.0f), accent);
        const Gdiplus::Color itemColor = command == kTrayExitCommand
            ? Gdiplus::Color(225, foreground.GetR(), foreground.GetG(), foreground.GetB())
            : foreground;
        Gdiplus::SolidBrush itemBrush(itemColor);
        graphics.DrawString(trayMenuItemText(command), -1, &itemFont,
            Gdiplus::RectF(66.0f, static_cast<float>(top), 205.0f,
                static_cast<float>(kTrayMenuRowHeight - 2)), &textFormat, &itemBrush);
    }

    HBITMAP rendered = nullptr;
    if (bitmap.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &rendered) != Gdiplus::Ok || !rendered) {
        appendStartupLog("GDI+ could not render the tray menu.");
        return;
    }
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    HGDIOBJ previous = SelectObject(memory, rendered);
    RECT windowRect{};
    GetWindowRect(hwnd, &windowRect);
    POINT destination{windowRect.left, windowRect.top};
    POINT source{0, 0};
    SIZE size{width, height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    const BOOL updated = UpdateLayeredWindow(hwnd, screen, &destination, &size, memory,
        &source, 0, &blend, ULW_ALPHA);
    SelectObject(memory, previous);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    DeleteObject(rendered);
    if (!updated) appendStartupLog("Windows could not update the layered tray menu.");
}

static LRESULT CALLBACK trayMenuWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tracking);
        const int y = static_cast<short>(HIWORD(lParam));
        int hovered = -1;
        for (size_t index = 0; index < g_trayMenuCommands.size(); ++index) {
            const int top = trayMenuRowTop(index);
            if (y >= top && y < top + kTrayMenuRowHeight - 2) {
                hovered = static_cast<int>(index);
                break;
            }
        }
        if (hovered != g_trayMenuHoveredRow) {
            g_trayMenuHoveredRow = hovered;
            renderTrayMenu(hwnd);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_trayMenuHoveredRow = -1;
        renderTrayMenu(hwnd);
        return 0;
    case WM_LBUTTONUP: {
        const int y = static_cast<short>(HIWORD(lParam));
        for (size_t index = 0; index < g_trayMenuCommands.size(); ++index) {
            const int top = trayMenuRowTop(index);
            if (y >= top && y < top + kTrayMenuRowHeight - 2) {
                PostMessageW(g_mainWindow, kTrayMenuActionMessage,
                    g_trayMenuCommands[index], 0);
                DestroyWindow(hwnd);
                return 0;
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (wParam == VK_DOWN || wParam == VK_UP) {
            const int count = static_cast<int>(g_trayMenuCommands.size());
            if (count > 0) {
                const int direction = wParam == VK_DOWN ? 1 : -1;
                g_trayMenuHoveredRow = (g_trayMenuHoveredRow + direction + count) % count;
                renderTrayMenu(hwnd);
            }
            return 0;
        }
        if (wParam == VK_RETURN && g_trayMenuHoveredRow >= 0 &&
            g_trayMenuHoveredRow < static_cast<int>(g_trayMenuCommands.size())) {
            PostMessageW(g_mainWindow, kTrayMenuActionMessage,
                g_trayMenuCommands[g_trayMenuHoveredRow], 0);
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_SETFOCUS:
        g_trayMenuHasFocus = true;
        return 0;
    case WM_KILLFOCUS:
        if (g_trayMenuHasFocus) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_trayMenuWindow = nullptr;
        g_trayMenuCommands.clear();
        g_trayMenuHoveredRow = -1;
        g_trayMenuHasFocus = false;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void showTrayPopupMenu(POINT cursor) {
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        appendStartupLog("Could not create the tray context menu.");
        return;
    }

    bool menuReady = AppendMenuW(menu, MF_STRING, kTrayOpenCommand, L"Open Y4hrware") &&
        AppendMenuW(menu, MF_STRING, kTrayBootstrapperCommand, L"Roblox Launcher");
    if (menuReady && g_robloxBootstrapSplashWindow) {
        menuReady = AppendMenuW(menu, MF_STRING, kTraySplashCommand,
            IsWindowVisible(g_robloxBootstrapSplashWindow)
                ? L"Hide launch splash" : L"Show launch splash") != FALSE;
    }
    menuReady = menuReady && AppendMenuW(menu, MF_SEPARATOR, 0, nullptr) &&
        AppendMenuW(menu, MF_STRING, kTrayExitCommand, L"Quit Y4hrware");
    if (!menuReady) {
        appendStartupLog("Could not populate the tray context menu.");
        DestroyMenu(menu);
        return;
    }

    SetForegroundWindow(g_mainWindow);
    const UINT command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, g_mainWindow, nullptr);
    PostMessageW(g_mainWindow, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (command) PostMessageW(g_mainWindow, kTrayMenuActionMessage, command, 0);
}

static void removeTrayIcon() {
    if (!g_trayIconAdded) return;
    Shell_NotifyIconW(NIM_DELETE, &g_trayIcon);
    g_trayIconAdded = false;
}

static void addTrayIcon(HWND hwnd) {
    g_mainWindow = hwnd;
    g_trayIcon = {};
    g_trayIcon.cbSize = sizeof(g_trayIcon);
    g_trayIcon.hWnd = hwnd;
    g_trayIcon.uID = 1;
    g_trayIcon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_trayIcon.uCallbackMessage = kTrayCallbackMessage;
    g_trayIcon.hIcon = static_cast<HICON>(
        LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE)
    );
    if (!g_trayIcon.hIcon) {
        g_trayIcon.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512)); // IDI_APPLICATION
    }
    wcscpy_s(g_trayIcon.szTip, L"Y4hrware");
    g_trayIconAdded = Shell_NotifyIconW(NIM_ADD, &g_trayIcon) == TRUE;
    if (g_trayIconAdded) {
        g_trayIcon.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &g_trayIcon);
    }
}

static std::unique_ptr<webview::webview> g_robloxBootstrapSplashWebview;
static std::wstring g_robloxBootstrapSplashStatus = L"Starting Roblox through Y4hrstrap...";
static ULONGLONG g_robloxBootstrapSplashStartedAt = 0;
static ULONGLONG g_robloxBootstrapSplashCloseAt = 0;
static bool g_robloxBootstrapSplashReady = false;
static bool g_robloxBootstrapSplashTimedOut = false;
static bool g_robloxCloseAppWhenGameExits = false;
static bool g_robloxBootstrapSawGameWindow = false;
static ULONGLONG g_robloxBootstrapMonitorDeadline = 0;
static std::unordered_set<DWORD> g_robloxBootstrapPreexistingProcesses;
static constexpr UINT_PTR kRobloxBootstrapSplashTimer = 1;
static void appendStartupLog(const std::string& msg);

static std::string robloxSplashWideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        result.data(), size, nullptr, nullptr);
    return result;
}

static std::string robloxSplashColor(const std::string& value, const char* fallback) {
    if (value.size() == 7 && value.front() == '#' &&
        std::all_of(value.begin() + 1, value.end(), [](unsigned char character) {
            return std::isxdigit(character) != 0;
        })) {
        return value;
    }
    return fallback;
}

static std::string robloxSplashRgba(const std::string& hex, double alpha) {
    const unsigned long color = std::stoul(hex.substr(1), nullptr, 16);
    return "rgba(" + std::to_string((color >> 16) & 0xff) + "," +
        std::to_string((color >> 8) & 0xff) + "," +
        std::to_string(color & 0xff) + "," + std::to_string(alpha) + ")";
}

static COLORREF trayMenuColor(const std::string& value, COLORREF fallback) {
    if (value.size() != 7 || value.front() != '#') return fallback;
    try {
        const unsigned long color = std::stoul(value.substr(1), nullptr, 16);
        return RGB((color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff);
    } catch (const std::exception&) {
        return fallback;
    }
}

static COLORREF blendTrayMenuColors(COLORREF first, COLORREF second, unsigned secondWeight) {
    const unsigned firstWeight = 100 - secondWeight;
    return RGB(
        (GetRValue(first) * firstWeight + GetRValue(second) * secondWeight) / 100,
        (GetGValue(first) * firstWeight + GetGValue(second) * secondWeight) / 100,
        (GetBValue(first) * firstWeight + GetBValue(second) * secondWeight) / 100);
}

static std::unordered_set<DWORD> snapshotRobloxProcessIds() {
    std::unordered_set<DWORD> processIds;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return processIds;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") == 0)
                processIds.insert(entry.th32ProcessID);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return processIds;
}

static std::string buildRobloxBootstrapSplashHtml(const Settings& settings) {
    const std::string accent = robloxSplashColor(settings.uiAccentColor, "#4ade80");
    const std::string surface = robloxSplashColor(settings.uiSurfaceColor, "#121212");
    const std::string background = robloxSplashColor(settings.uiBackgroundColor, "#0a1224");
    const std::string text = robloxSplashColor(settings.uiTextColor, "#eef1fa");
    const double opacity = std::clamp(settings.uiSurfaceOpacity, 10, 100) / 100.0;
    const int radius = std::clamp(settings.uiCornerRadius, 0, 24);
    const int blur = std::clamp(settings.uiBlurStrength, 0, 24);
    const std::string solidSurface = robloxSplashRgba(surface, (std::min)(1.0, opacity + 0.16));
    const std::string surfaceBorder = settings.highContrast
        ? "rgba(255,255,255,.2)" : "rgba(255,255,255,.075)";
    const std::string bodyClasses = std::string(settings.reduceMotion ? "reduce-motion" : "") +
        (settings.reduceTransparency ? " reduce-transparency" : "");
    return "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<style>"
        "*{box-sizing:border-box}html,body{width:100%;height:100%;margin:0;overflow:hidden}"
        "body{position:relative;isolation:isolate;display:grid;place-items:center;padding:0;"
        "background:var(--custom-surface-color);"
        "color:var(--text-main);font-family:'Segoe UI',sans-serif}"
        ".bootstrapper-launch-panel{display:grid;width:100%;height:100%;justify-items:center;align-content:center;"
        "gap:15px;padding:38px 32px;"
        "border:1px solid var(--surface-border);border-radius:20px;"
        "background:var(--custom-surface-color);text-align:center}"
        ".bootstrapper-launch-brand{display:flex;align-items:center;gap:8px;color:var(--text-main);font-size:10px;"
        "cursor:move;user-select:none;-webkit-user-select:none}"
        ".bootstrapper-launch-brand span{display:grid;width:27px;height:27px;place-items:center;border-radius:9px;"
        "background:color-mix(in srgb,var(--accent) 24%,transparent);color:var(--accent);font-weight:900}"
        ".bootstrapper-launch-spinner{width:30px;height:30px;border:3px solid color-mix(in srgb,var(--accent) 20%,transparent);"
        "border-top-color:var(--accent);border-radius:50%;animation:spin .8s linear infinite}"
        ".bootstrapper-label{color:color-mix(in srgb,var(--accent) 68%,white);font-size:8px;font-weight:850;letter-spacing:.13em}"
        "h2{margin:0;color:var(--text-main);font-size:17px;font-weight:700}"
        "p{max-width:310px;margin:0;color:var(--text-muted);font-size:9px;line-height:1.6}"
        ".bootstrapper-launch-progress{overflow:hidden;width:min(250px,100%);height:4px;border-radius:999px;"
        "background:color-mix(in srgb,var(--accent) 16%,transparent)}"
        ".bootstrapper-launch-progress i{display:block;width:38%;height:100%;border-radius:inherit;"
        "background:var(--accent);animation:progress 1.5s ease-in-out infinite}"
        ".bootstrapper-launch-progress.complete i{width:100%;animation:none}"
        "button{margin-top:3px;padding:7px 12px;border:1px solid var(--surface-border);border-radius:8px;"
        "background:color-mix(in srgb,var(--custom-background) 35%,transparent);color:var(--text-main);"
        "font:600 8px 'Segoe UI',sans-serif;cursor:pointer}button:hover{border-color:var(--accent)}"
        "@keyframes spin{to{transform:rotate(360deg)}}"
        "@keyframes progress{0%{transform:translateX(-110%)}100%{transform:translateX(280%)}}"
        "@media(prefers-reduced-motion:reduce){.bootstrapper-launch-spinner,.bootstrapper-launch-progress i{animation:none}}"
        "body.reduce-motion .bootstrapper-launch-spinner,body.reduce-motion .bootstrapper-launch-progress i{animation:none}"
        "body.reduce-motion .bootstrapper-launch-progress i{width:38%;transform:none}"
        "body.reduce-transparency .bootstrapper-launch-panel{background:var(--custom-surface-color)}"
        "</style><style>:root{--accent:" + accent + ";--custom-background:" + background +
        ";--custom-surface-solid:" + solidSurface + ";--surface-border:" + surfaceBorder +
        ";--custom-surface-color:" + surface + ";--text-main:" + text +
        ";--text-muted:#b1b8c9;--custom-blur:" +
        std::to_string(blur) + "px;--radius-md:" + std::to_string(radius) +
        "px}</style></head><body class=\"" + bodyClasses + "\">"
        "<main class=\"bootstrapper-launch-panel\">"
        "<div class=\"bootstrapper-launch-brand\" onmousedown=\"window.nativeStartRobloxSplashDrag()\">"
        "<span>Y</span><b>Y4hrware</b></div>"
        "<div class=\"bootstrapper-launch-spinner\" aria-hidden=\"true\"></div>"
        "<span class=\"bootstrapper-label\">ROBLOX LAUNCHER</span>"
        "<h2 id=\"bootstrapperLaunchTitle\">Starting Roblox</h2>"
        "<p id=\"bootstrapperLaunchMessage\">Y4hrware is opening Roblox. This screen will stay here until the game window appears.</p>"
        "<div class=\"bootstrapper-launch-progress\" id=\"bootstrapperLaunchProgress\" role=\"progressbar\" "
        "aria-label=\"Waiting for Roblox to start\"><i></i></div>"
        "<button type=\"button\" onclick=\"window.nativeHideRobloxSplash()\">Hide this screen</button>"
        "</main><script>window.setRobloxSplashStatus=function(title,message,complete){"
        "document.getElementById('bootstrapperLaunchTitle').textContent=title;"
        "document.getElementById('bootstrapperLaunchMessage').textContent=message;"
        "document.getElementById('bootstrapperLaunchProgress').classList.toggle('complete',!!complete);};"
        "</script></body></html>";
}

static bool isRobloxGameWindowReady(const std::unordered_set<DWORD>& processIds) {
    if (processIds.empty()) return false;

    struct WindowSearch {
        const std::unordered_set<DWORD>* processIds;
        bool found = false;
    } search{&processIds};
    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto* state = reinterpret_cast<WindowSearch*>(parameter);
        if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
        DWORD processId = 0;
        GetWindowThreadProcessId(window, &processId);
        if (state->processIds->find(processId) != state->processIds->end()) {
            RECT client{};
            if (!GetClientRect(window, &client) ||
                client.right - client.left < 320 || client.bottom - client.top < 200) {
                return TRUE;
            }
            state->found = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

static void setRobloxBootstrapSplashStatus(std::wstring status, DWORD closeDelayMs = 0) {
    if (!g_robloxBootstrapSplashWindow) return;
    g_robloxBootstrapSplashStatus = std::move(status);
    if (g_robloxBootstrapSplashWebview) {
        const std::string message = robloxSplashWideToUtf8(g_robloxBootstrapSplashStatus);
        const std::string title = g_robloxBootstrapSplashReady
            ? "Roblox is ready"
            : (message.find("could not") != std::string::npos
                ? "Could not start Roblox" : "Starting Roblox");
        g_robloxBootstrapSplashWebview->eval(
            "if(typeof window.setRobloxSplashStatus==='function')window.setRobloxSplashStatus(" +
            nlohmann::json(title).dump() + "," + nlohmann::json(message).dump() + "," +
            (g_robloxBootstrapSplashReady ? "true" : "false") + ");");
    }
    if (closeDelayMs) {
        KillTimer(g_robloxBootstrapSplashWindow, kRobloxBootstrapSplashTimer);
        g_robloxBootstrapSplashCloseAt = GetTickCount64() + closeDelayMs;
        SetTimer(g_robloxBootstrapSplashWindow, kRobloxBootstrapSplashTimer, 100, nullptr);
    }
}

static LRESULT CALLBACK robloxBootstrapSplashWndProc(HWND hwnd, UINT message,
                                                      WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_SIZE:
        if (g_robloxBootstrapSplashWebview) {
            const auto widget = g_robloxBootstrapSplashWebview->widget();
            if (widget.ok()) {
                SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                    LOWORD(lParam), HIWORD(lParam), SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        return 0;
    case WM_TIMER:
        if (wParam == kRobloxBootstrapSplashTimer) {
            const ULONGLONG now = GetTickCount64();
            if (g_robloxBootstrapSplashCloseAt && now >= g_robloxBootstrapSplashCloseAt) {
                g_robloxBootstrapSplashCloseAt = 0;
                ShowWindow(hwnd, SW_HIDE);
                if (!g_robloxCloseAppWhenGameExits)
                    KillTimer(hwnd, kRobloxBootstrapSplashTimer);
                return 0;
            }

            const auto runningProcesses = snapshotRobloxProcessIds();
            std::unordered_set<DWORD> launchedProcesses;
            for (const DWORD processId : runningProcesses) {
                if (g_robloxBootstrapPreexistingProcesses.find(processId) ==
                    g_robloxBootstrapPreexistingProcesses.end()) {
                    launchedProcesses.insert(processId);
                }
            }

            if (!g_robloxBootstrapSawGameWindow &&
                isRobloxGameWindowReady(launchedProcesses)) {
                g_robloxBootstrapSawGameWindow = true;
                g_robloxBootstrapSplashReady = true;
                setRobloxBootstrapSplashStatus(
                    L"The Roblox game window is open. You can continue using Y4hrware.", 1400);
                return 0;
            }
            if (g_robloxCloseAppWhenGameExits && g_robloxBootstrapSawGameWindow &&
                launchedProcesses.empty()) {
                g_robloxCloseAppWhenGameExits = false;
                KillTimer(hwnd, kRobloxBootstrapSplashTimer);
                if (g_mainWindow) PostMessageW(g_mainWindow, WM_CLOSE, 0, 0);
                return 0;
            }
            if (g_robloxCloseAppWhenGameExits &&
                now >= g_robloxBootstrapMonitorDeadline &&
                !g_robloxBootstrapSawGameWindow) {
                g_robloxCloseAppWhenGameExits = false;
                KillTimer(hwnd, kRobloxBootstrapSplashTimer);
                return 0;
            }
            if (!g_robloxBootstrapSplashTimedOut &&
                !g_robloxBootstrapSawGameWindow &&
                now - g_robloxBootstrapSplashStartedAt >= 90000) {
                g_robloxBootstrapSplashTimedOut = true;
                setRobloxBootstrapSplashStatus(
                    L"The game window has not appeared yet. You can hide this screen and keep using Y4hrware.",
                    5000);
                return 0;
            }
        }
        return 0;
    case WM_CLOSE:
        g_robloxBootstrapSplashCloseAt = 0;
        ShowWindow(hwnd, SW_HIDE);
        if (!g_robloxCloseAppWhenGameExits)
            KillTimer(hwnd, kRobloxBootstrapSplashTimer);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kRobloxBootstrapSplashTimer);
        g_robloxBootstrapSplashWindow = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static HWND createRobloxBootstrapSplashWindow() {
    if (g_robloxBootstrapSplashWindow) return g_robloxBootstrapSplashWindow;
    constexpr wchar_t className[] = L"Y4hrwareRobloxBootstrapSplash";
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = robloxBootstrapSplashWndProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
            MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
        windowClass.hbrBackground = nullptr;
        windowClass.lpszClassName = className;
        classRegistered = RegisterClassExW(&windowClass) != 0;
        if (!classRegistered && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    }
    constexpr int width = 460;
    constexpr int height = 320;
    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int x = workArea.left + ((workArea.right - workArea.left) - width) / 2;
    const int y = workArea.top + ((workArea.bottom - workArea.top) - height) / 2;
    g_robloxBootstrapSplashStartedAt = GetTickCount64();
    g_robloxBootstrapSplashCloseAt = 0;
    g_robloxBootstrapSplashReady = false;
    g_robloxBootstrapSplashTimedOut = false;
    g_robloxCloseAppWhenGameExits = false;
    g_robloxBootstrapSawGameWindow = false;
    g_robloxBootstrapMonitorDeadline = 0;
    g_robloxBootstrapPreexistingProcesses = snapshotRobloxProcessIds();
    g_robloxBootstrapSplashStatus = L"Starting Roblox through Y4hrstrap...";
    g_robloxBootstrapSplashWindow = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW, className, L"Y4hrstrap",
        WS_POPUP, x, y, width, height,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_robloxBootstrapSplashWindow) return nullptr;
    HRGN splashRegion = CreateRoundRectRgn(0, 0, width + 1, height + 1, 40, 40);
    if (!splashRegion || !SetWindowRgn(g_robloxBootstrapSplashWindow, splashRegion, TRUE)) {
        if (splashRegion) DeleteObject(splashRegion);
        DestroyWindow(g_robloxBootstrapSplashWindow);
        g_robloxBootstrapSplashWindow = nullptr;
        return nullptr;
    }
    try {
        const Settings splashSettings = currentSettingsSnapshot();
        g_robloxBootstrapSplashWebview =
            std::make_unique<webview::webview>(false, g_robloxBootstrapSplashWindow);
        if (auto controllerResult = g_robloxBootstrapSplashWebview->browser_controller();
            controllerResult.ok()) {
            auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
            ICoreWebView2Controller2* controller2 = nullptr;
            if (controller && SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&controller2))) &&
                controller2) {
                const std::string surface =
                    robloxSplashColor(splashSettings.uiSurfaceColor, "#121212");
                const unsigned long color = std::stoul(surface.substr(1), nullptr, 16);
                const COREWEBVIEW2_COLOR solidBackground{
                    255,
                    static_cast<BYTE>((color >> 16) & 0xff),
                    static_cast<BYTE>((color >> 8) & 0xff),
                    static_cast<BYTE>(color & 0xff)
                };
                const HRESULT result =
                    controller2->put_DefaultBackgroundColor(solidBackground);
                controller2->Release();
                if (FAILED(result))
                    appendStartupLog("Could not set the Roblox splash WebView surface color.");
            }
        }
        g_robloxBootstrapSplashWebview->bind("nativeHideRobloxSplash", [](const std::string&) {
            if (g_robloxBootstrapSplashWindow) {
                g_robloxBootstrapSplashCloseAt = 0;
                ShowWindow(g_robloxBootstrapSplashWindow, SW_HIDE);
                if (!g_robloxCloseAppWhenGameExits)
                    KillTimer(g_robloxBootstrapSplashWindow, kRobloxBootstrapSplashTimer);
            }
            return "true";
        });
        g_robloxBootstrapSplashWebview->bind("nativeStartRobloxSplashDrag",
            [](const std::string&) {
                if (g_robloxBootstrapSplashWindow) {
                    ReleaseCapture();
                    SendMessageW(g_robloxBootstrapSplashWindow, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                }
                return "true";
            });
        g_robloxBootstrapSplashWebview->set_html(
                buildRobloxBootstrapSplashHtml(splashSettings));
        const auto widget = g_robloxBootstrapSplashWebview->widget();
        if (!widget.ok()) {
            g_robloxBootstrapSplashWebview.reset();
            DestroyWindow(g_robloxBootstrapSplashWindow);
            return nullptr;
        }
        RECT client{};
        GetClientRect(g_robloxBootstrapSplashWindow, &client);
        SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
            client.right, client.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
    } catch (const std::exception& error) {
        appendStartupLog(std::string("Roblox launch splash WebView initialization failed: ") + error.what());
        g_robloxBootstrapSplashWebview.reset();
        DestroyWindow(g_robloxBootstrapSplashWindow);
        return nullptr;
    }
    SetTimer(g_robloxBootstrapSplashWindow, kRobloxBootstrapSplashTimer, 500, nullptr);
    ShowWindow(g_robloxBootstrapSplashWindow, SW_SHOWNORMAL);
    UpdateWindow(g_robloxBootstrapSplashWindow);
    SetForegroundWindow(g_robloxBootstrapSplashWindow);
    return g_robloxBootstrapSplashWindow;
}

static LRESULT CALLBACK FramelessWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TIMER && wParam == kMainWindowExpansionTimer) {
        updateMainWindowExpansion(hwnd);
        return 0;
    }
    if (msg == WM_CLOSE && g_primaryWebviewReady.load() && g_primaryWebviewInstance) {
        g_primaryWebviewInstance->eval(
            "if(typeof window.requestAppClose==='function')window.requestAppClose();"
            "else if(typeof window.appClose==='function')window.appClose();");
        return 0;
    }
    if (msg == kTrayMenuActionMessage) {
        const UINT command = static_cast<UINT>(wParam);
        if (command == kTrayOpenCommand) showMainWindowFromTray();
        if (command == kTrayBootstrapperCommand) showRobloxLauncherFromTray();
        if (command == kTraySplashCommand && g_robloxBootstrapSplashWindow) {
            if (IsWindowVisible(g_robloxBootstrapSplashWindow)) {
                ShowWindow(g_robloxBootstrapSplashWindow, SW_HIDE);
            } else {
                ShowWindow(g_robloxBootstrapSplashWindow, SW_SHOWNOACTIVATE);
                SetForegroundWindow(g_robloxBootstrapSplashWindow);
            }
        }
        if (command == kTrayExitCommand) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
    }
    if (msg == WM_SYSCOMMAND && (wParam & 0xFFF0) == SC_MINIMIZE) {
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    if (msg == kTrayCallbackMessage) {
        const UINT event = LOWORD(lParam);
        if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
            showMainWindowFromTray();
            return 0;
        }
        if (event == WM_CONTEXTMENU || event == WM_RBUTTONUP) {
            POINT cursor{};
            GetCursorPos(&cursor);
            showTrayPopupMenu(cursor);
            return 0;
        }
    }
    if (msg == WM_DESTROY) {
        stopMainWindowExpansion(hwnd);
        removeTrayIcon();
        g_mainWindow = nullptr;
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    // Intercept WM_NCCALCSIZE to completely eliminate the native non-client area
    // (including the 1px white border from WS_THICKFRAME).
    if (msg == WM_NCCALCSIZE && wParam == TRUE) {
        return 0;
    }
    if (msg == WM_NCPAINT) {
        return 0;
    }
    if (msg == WM_NCACTIVATE) {
        return TRUE;
    }
    return CallWindowProc(g_originalWndProc, hwnd, msg, wParam, lParam);
}

static HWND g_speedDialWindow = nullptr;
static HWND g_speedDialOwner = nullptr;
static RECT g_speedDialRestoreRect{0, 0, 800, 640};
static bool g_speedDialExpanded = false;
static bool g_speedDialPointerDown = false;
static bool g_speedDialDragging = false;
static POINT g_speedDialPointerOrigin{};
static std::function<void(int)> g_speedDialSelectAction;

static void updateExistingOverlayCaptureProtection(bool enabled) {
    const HWND overlayWindows[] = {
        g_replayToastWindow,
        g_speedDialWindow,
        g_macroOverlayWindow,
        g_musicOverlayWindow,
        g_musicLyricsOverlayWindow,
        g_musicLyricsCloseHitWindow,
    };
    for (const HWND window : overlayWindows) {
        if (window && IsWindow(window) &&
            !applyOverlayCaptureProtection(window, enabled)) {
            appendStartupLog("Could not update screen-capture protection for an existing overlay.");
        }
    }
}

static POINT speedDialActionCenter(int index) {
    constexpr double pi = 3.14159265358979323846;
    const double angle = (-90.0 + index * 40.0) * pi / 180.0;
    return {195 + static_cast<LONG>(std::cos(angle) * 142.0),
            195 + static_cast<LONG>(std::sin(angle) * 142.0)};
}

static void resizeNativeSpeedDial(bool expanded) {
    if (!g_speedDialWindow) return;
    RECT current{}; GetWindowRect(g_speedDialWindow, &current);
    const int oldSize = current.right - current.left;
    const int size = expanded ? 390 : 86;
    const int centerX = current.left + oldSize / 2;
    const int centerY = current.top + oldSize / 2;
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int x = std::clamp(centerX - size / 2, static_cast<int>(work.left), static_cast<int>(work.right) - size);
    const int y = std::clamp(centerY - size / 2, static_cast<int>(work.top), static_cast<int>(work.bottom) - size);
    g_speedDialExpanded = expanded;
    SetWindowPos(g_speedDialWindow, HWND_TOPMOST, x, y, size, size, SWP_SHOWWINDOW);
    InvalidateRect(g_speedDialWindow, nullptr, TRUE);
}

static void drawSpeedDialCircle(HDC dc, int x, int y, int radius, COLORREF fill, const wchar_t* text, int fontSize, const wchar_t* fontName) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(128, 145, 178));
    auto oldBrush = SelectObject(dc, brush);
    auto oldPen = SelectObject(dc, pen);
    Ellipse(dc, x-radius, y-radius, x+radius, y+radius);
    SelectObject(dc, oldBrush); SelectObject(dc, oldPen);
    DeleteObject(brush); DeleteObject(pen);
    HFONT font = CreateFontW(fontSize, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH, fontName);
    auto oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(242, 245, 255));
    RECT textRect{x-radius,y-radius,x+radius,y+radius};
    DrawTextW(dc, text, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, oldFont); DeleteObject(font);
}

static LRESULT CALLBACK SpeedDialWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{}; HDC dc = BeginPaint(hwnd, &paint);
        RECT client{}; GetClientRect(hwnd, &client);
        HBRUSH keyBrush = CreateSolidBrush(RGB(1, 2, 3));
        FillRect(dc, &client, keyBrush); DeleteObject(keyBrush);
        const int center = g_speedDialExpanded ? 195 : 43;
        if (g_speedDialExpanded) {
            static const wchar_t* labels[] = {
                L"\uE80F", L"\uE7C1", L"\uE8B7", L"\uE714", L"\uE945",
                L"\uECA5", L"\uE823", L"\uE713", L"\uE77B"
            };
            for (int i=0;i<9;++i) {
                const POINT point = speedDialActionCenter(i);
                drawSpeedDialCircle(dc, point.x, point.y, 23, RGB(23, 28, 40), labels[i], 19, L"Segoe MDL2 Assets");
            }
        }
        drawSpeedDialCircle(dc, center, center, 30, RGB(104, 92, 224), L"Y", 28, L"Segoe UI");
        EndPaint(hwnd, &paint); return 0;
    }
    case WM_LBUTTONDOWN: {
        const int x=static_cast<short>(LOWORD(lParam)), y=static_cast<short>(HIWORD(lParam));
        const int center=g_speedDialExpanded?195:43;
        if ((x-center)*(x-center)+(y-center)*(y-center) <= 34*34) {
            g_speedDialPointerDown=true; g_speedDialDragging=false;
            GetCursorPos(&g_speedDialPointerOrigin); SetCapture(hwnd);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_speedDialPointerDown && (wParam & MK_LBUTTON)) {
            POINT now{}; GetCursorPos(&now);
            if (!g_speedDialDragging && (std::abs(now.x-g_speedDialPointerOrigin.x)>4 || std::abs(now.y-g_speedDialPointerOrigin.y)>4)) {
                g_speedDialDragging=true; ReleaseCapture();
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            }
        }
        return 0;
    case WM_LBUTTONUP: {
        const bool wasClick=g_speedDialPointerDown && !g_speedDialDragging;
        g_speedDialPointerDown=false; g_speedDialDragging=false; ReleaseCapture();
        if (wasClick) resizeNativeSpeedDial(!g_speedDialExpanded);
        else if (g_speedDialExpanded) {
            const int x=static_cast<short>(LOWORD(lParam)), y=static_cast<short>(HIWORD(lParam));
            for (int i=0;i<9;++i) {
                const POINT point=speedDialActionCenter(i);
                if ((x-point.x)*(x-point.x)+(y-point.y)*(y-point.y)<=27*27 && g_speedDialSelectAction) {
                    g_speedDialSelectAction(i); break;
                }
            }
        }
        return 0;
    }
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_DESTROY:
        g_speedDialWindow=nullptr; return 0;
    }
    return DefWindowProcW(hwnd,msg,wParam,lParam);
}

static bool createNativeSpeedDial(HWND owner) {
    static bool registered=false;
    if (!registered) {
        WNDCLASSW wc{}; wc.hInstance=GetModuleHandleW(nullptr); wc.lpfnWndProc=SpeedDialWndProc;
        wc.lpszClassName=L"Y4hrwareSpeedDial"; wc.hCursor=LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        registered=RegisterClassW(&wc)!=0 || GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
    }
    if (!registered) return false;
    g_speedDialOwner=owner; g_speedDialExpanded=false;
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    g_speedDialWindow=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOPMOST|WS_EX_TOOLWINDOW,
        L"Y4hrwareSpeedDial",L"",WS_POPUP,work.right-104,work.bottom-104,86,86,
        nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!g_speedDialWindow) return false;
    applyOverlayCaptureProtection(g_speedDialWindow);
    SetLayeredWindowAttributes(g_speedDialWindow,RGB(1,2,3),255,LWA_COLORKEY);
    ShowWindow(g_speedDialWindow,SW_SHOW); UpdateWindow(g_speedDialWindow);
    return true;
}
#endif

// Removes the native Windows title bar while keeping resize handles.
void hideNativeTitleBar(HWND hwnd) {
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style &= ~WS_CAPTION;
    style |= WS_THICKFRAME;
    SetLastError(ERROR_SUCCESS);
    const LONG_PTR previousStyle = SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    if (previousStyle == 0 && GetLastError() != ERROR_SUCCESS) {
        appendStartupLog("startup: could not set the borderless window style (error " +
            std::to_string(GetLastError()) + ").");
        return;
    }

    if (!g_originalWndProc) {
        SetLastError(ERROR_SUCCESS);
        const LONG_PTR previousWndProc = SetWindowLongPtrW(
            hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(FramelessWndProc));
        if (previousWndProc == 0 && GetLastError() != ERROR_SUCCESS) {
            appendStartupLog("startup: could not install the frameless window procedure (error " +
                std::to_string(GetLastError()) + ").");
            return;
        }
        g_originalWndProc = reinterpret_cast<WNDPROC>(previousWndProc);
    }

    if (!SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED)) {
        appendStartupLog("startup: could not recalculate the frameless window (error " +
            std::to_string(GetLastError()) + ").");
    }
}

bool updateWindowsAutoStart(bool enabled) {
#ifdef Y4H_APP_PROFILE_STANDALONE
    std::wstring valueName;
    for (const char* character = y4h_current_app_profile::displayName; *character; ++character)
        valueName.push_back(static_cast<wchar_t>(*character));
#else
    const std::wstring valueName = L"Y4hrware";
#endif
    HKEY runKey = nullptr;
    const LONG openResult = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, nullptr, 0, KEY_SET_VALUE, nullptr, &runKey, nullptr
    );
    if (openResult != ERROR_SUCCESS) return false;

    LONG result = ERROR_SUCCESS;
    if (enabled) {
        std::vector<wchar_t> exePath(32768);
        const DWORD length = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
        if (length == 0 || length >= exePath.size()) {
            RegCloseKey(runKey);
            return false;
        }
        const std::wstring command = L"\"" + std::wstring(exePath.data(), length) + L"\" --startup";
        result = RegSetValueExW(
            runKey, valueName.c_str(), 0, REG_SZ,
            reinterpret_cast<const BYTE*>(command.c_str()),
            static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))
        );
    } else {
        result = RegDeleteValueW(runKey, valueName.c_str());
        if (result == ERROR_FILE_NOT_FOUND) result = ERROR_SUCCESS;
    }
    RegCloseKey(runKey);
    return result == ERROR_SUCCESS;
}
#else
std::string exeDirectory() {
    return "."; // fine for local dev/testing on Linux/macOS
}
#endif

static fs::path appStateDirectory() {
#ifdef Y4H_APP_PROFILE_STANDALONE
    const char* localAppData = std::getenv("LOCALAPPDATA");
    if (!localAppData || !*localAppData)
        throw std::runtime_error("LOCALAPPDATA is not available for this app's data folder.");
    return fs::path(localAppData) / "Y4hrware" / y4h_current_app_profile::dataFolderName;
#else
    return fs::path(exeDirectory());
#endif
}

static fs::path sharedUserDataDirectory() {
#ifdef _WIN32
    if (const char* localAppData = std::getenv("LOCALAPPDATA"); localAppData && *localAppData)
        return fs::path(localAppData) / "Y4hrware";
#endif
    return appStateDirectory();
}

static std::string currentProfileDisplayName() {
#ifdef Y4H_CLIP_MANAGER_ONLY
    return "Y4hrware Clip";
#elif defined(Y4H_APP_PROFILE_STANDALONE)
    return y4h_current_app_profile::displayName;
#else
    return "Y4hrware";
#endif
}

static bool acquireModuleProcessLock(const std::string& module) {
#ifdef _WIN32
    std::lock_guard<std::mutex> processLock(g_moduleProcessLocksMutex);
    for (const auto& held : g_moduleProcessLocks) {
        if (held->module == module) return true;
    }

    std::wstring mutexName = L"Local\\Y4hrware.Module.";
    for (const unsigned char character : module) mutexName.push_back(static_cast<wchar_t>(character));
    HANDLE handle = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (!handle) {
        g_moduleLockConflicts[module] = module + " could not acquire its cross-process lock.";
        return false;
    }
    const DWORD waitResult = WaitForSingleObject(handle, 0);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        std::string ownerName = "another Y4hrware app";
        const fs::path ownerFile = g_sharedUserDataDirectory / "module-locks" /
            (module + ".json");
        try {
            std::ifstream input(ownerFile, std::ios::binary);
            nlohmann::json owner;
            if (input && (input >> owner) && owner.contains("name") && owner["name"].is_string())
                ownerName = owner["name"].get<std::string>();
        } catch (const nlohmann::json::exception&) {
            ownerName = "another Y4hrware app (owner details unavailable)";
        }
        CloseHandle(handle);
        g_moduleLockConflicts[module] = module + " is active in " + ownerName + ".";
        return false;
    }

    const fs::path ownerDirectory = g_sharedUserDataDirectory / "module-locks";
    std::error_code directoryError;
    fs::create_directories(ownerDirectory, directoryError);
    if (directoryError) {
        ReleaseMutex(handle);
        CloseHandle(handle);
        g_moduleLockConflicts[module] = module + " could not create its owner record.";
        return false;
    }
    const DWORD processId = GetCurrentProcessId();
    const fs::path ownerFile = ownerDirectory / (module + ".json");
    const fs::path temporaryFile = ownerFile.wstring() + L"." +
        std::to_wstring(processId) + L".tmp";
    {
        std::ofstream output(temporaryFile, std::ios::binary | std::ios::trunc);
        if (!output) {
            ReleaseMutex(handle);
            CloseHandle(handle);
            g_moduleLockConflicts[module] = module + " could not write its owner record.";
            return false;
        }
        output << nlohmann::json({
            {"module", module}, {"name", currentProfileDisplayName()},
            {"pid", processId}
        }).dump() << '\n';
        output.close();
        if (!output || !MoveFileExW(temporaryFile.c_str(), ownerFile.c_str(),
                                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::error_code ignored;
            fs::remove(temporaryFile, ignored);
            ReleaseMutex(handle);
            CloseHandle(handle);
            g_moduleLockConflicts[module] = module + " could not publish its owner record.";
            return false;
        }
    }
    auto lock = std::make_unique<ModuleProcessLock>();
    lock->module = module;
    lock->handle = handle;
    lock->ownerFile = ownerFile;
    lock->ownerPid = processId;
    g_moduleProcessLocks.push_back(std::move(lock));
    g_moduleLockConflicts.erase(module);
    return true;
#else
    (void)module;
    return true;
#endif
}

static void reserveProfileModuleLock(const std::string& module) {
    const bool acquired = acquireModuleProcessLock(module);
    const auto conflict = g_moduleLockConflicts.find(module);
    if (acquired) appendStartupLog("module lock acquired: " + module);
    else if (conflict != g_moduleLockConflicts.end())
        appendStartupLog("module lock unavailable: " + conflict->second);
}

static bool moduleProcessLockAvailable(const std::string& module) {
    return g_moduleLockConflicts.find(module) == g_moduleLockConflicts.end();
}

static bool ownsModuleProcessLock(const std::string& module) {
    std::lock_guard<std::mutex> processLock(g_moduleProcessLocksMutex);
    return std::any_of(g_moduleProcessLocks.begin(), g_moduleProcessLocks.end(),
        [&module](const auto& held) { return held->module == module; });
}

static void migrateSharedUserContent() {
    if (g_sharedUserDataDirectory.empty())
        throw std::runtime_error("The shared user-data folder is not configured.");
    std::vector<fs::path> legacyRoots{fs::path(exeDirectory())};
#ifdef _WIN32
    if (const char* localAppData = std::getenv("LOCALAPPDATA"); localAppData && *localAppData) {
        const fs::path appRoot = fs::path(localAppData) / "Y4hrware";
        for (const char* profile : {"macro", "flags", "strap", "accounts", "server", "clip", "Y4hrware"})
            legacyRoots.push_back(appRoot / profile);
    }
    if (const char* appData = std::getenv("APPDATA"); appData && *appData)
        legacyRoots.push_back(fs::path(appData) / "Y4hrware");
#endif
    for (const auto& root : legacyRoots) {
        for (const char* name : {"macros", "presets", "owner_macros"}) {
            const fs::path source = root / name;
            std::error_code error;
            if (!fs::is_directory(source, error)) {
                if (error && error != std::errc::no_such_file_or_directory)
                    throw std::runtime_error("Could not inspect legacy user data at " +
                                             source.string() + ": " + error.message());
                continue;
            }
            const fs::path destination = g_sharedUserDataDirectory / name;
            if (fs::equivalent(source, destination, error)) continue;
            error.clear();
            fs::create_directories(destination, error);
            if (error)
                throw std::runtime_error("Could not create shared user data at " +
                                         destination.string() + ": " + error.message());
            fs::copy(source, destination, fs::copy_options::recursive | fs::copy_options::skip_existing, error);
            if (error)
                throw std::runtime_error("Could not migrate user data from " + source.string() +
                                         ": " + error.message());
        }
    }
}

static bool appProfileHasModule(std::string_view module) {
#if defined(Y4H_APP_PROFILE_STANDALONE) || defined(Y4H_APP_PROFILE_FULL)
    if (module == "shared") return true;
    std::string_view enabled = y4h_current_app_profile::enabledModules;
    size_t start = 0;
    while (start <= enabled.size()) {
        const size_t end = enabled.find(',', start);
        const std::string_view candidate = enabled.substr(
            start, end == std::string_view::npos ? enabled.size() - start : end - start);
        if (candidate == module) return true;
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return false;
#else
    (void)module;
    return true;
#endif
}

static std::string appProfileModuleForBinding(const std::string& bindingName) {
    using BindingModule = std::pair<std::string_view, std::string_view>;
    static constexpr BindingModule bindingModules[] = {
        {"appClose", "shared"}, {"appMinimize", "shared"},
        {"nativeAcknowledgeAntiCheatReport", "tech"},
        {"nativeApiMonitorCheckBloxPresence", "blox-fruits-monitor"},
        {"nativeApiMonitorLoadWebhook", "blox-fruits-monitor"},
        {"nativeApiMonitorSaveWebhook", "blox-fruits-monitor"},
        {"nativeApiMonitorSendWebhook", "blox-fruits-monitor"},
        {"nativeAppendDebugLog", "shared"}, {"nativeAppendProfileSelfCheck", "shared"},
        {"nativeApplyFlags", "fastflags"},
        {"nativeApplyRobloxAppearance", "roblox-appearance"},
        {"nativeApplyRobloxWindowCustomization", "bootstrapper"},
        {"nativeCleanRobloxCache", "bootstrapper"},
        {"nativeClearDebugLogs", "shared"}, {"nativeClearDiscordActivity", "discord"},
        {"nativeClearLicense", "shared"}, {"nativeClipImportStatus", "clips"},
        {"nativeClipRecordingStatus", "clips"}, {"nativeClipShareStatus", "clips"},
        {"nativeGetClipStorageStatus", "clips"},
        {"nativeConsumePendingRobloxLaunchUri", "bootstrapper"},
        {"nativeCreateClipFolder", "clips"}, {"nativeCreateForensicPackage", "tech"},
        {"nativeDeleteClip", "clips"}, {"nativeDeleteMacro", "macro"},
        {"nativeDeleteOwnerMacro", "macro"}, {"nativeDeletePreset", "presets"},
        {"nativeDeleteRobloxAccountProfile", "accounts"},
        {"nativeDownloadCurrentRoblox", "bootstrapper"},
        {"nativeExpandAppWindow", "shared"},
        {"nativeExportBackup", "profile"}, {"nativeExportSafeDiagnostic", "tech"},
        {"nativeFetchOffsets", "roblox-version"},
        {"nativeFindBloxFruitsServer", "server-tools"},
        {"nativeGetChangelog", "changelog"},
        {"nativeGetClipShareAuthorization", "clips"},
        {"nativeGetClipManagerStatus", "shared"},
        {"nativeGetDebugLogs", "settings"}, {"nativeGetFastFlagCatalog", "fastflags"},
        {"nativeGetFastFlagCatalogAsync", "fastflags"},
        {"nativeGetMacroStartupStatus", "macro"},
        {"nativeGetMacroOverlayPosition", "macro"},
        {"nativeGetMusicState", "music"}, {"nativeControlMusic", "music"},
        {"nativeToggleMusicOverlay", "music"},
        {"nativeToggleMusicLyricsOverlay", "music"},
        {"nativeUpdateMusicLyricsOverlay", "music"},
        {"nativeGetOffsetInfo", "roblox-version"}, {"nativeGetPerformanceSnapshot", "settings"},
        {"nativeGetRobloxAppearanceStatus", "roblox-appearance"},
        {"nativeGetRobloxClassicDeathSound", "roblox-appearance"},
        {"nativeGetRobloxLiveInstallStatus", "bootstrapper"},
        {"nativeGetRobloxProtocolHandler", "bootstrapper"},
        {"nativeGetRobloxServerDetails", "server-tools"},
        {"nativeGetRobloxServerStatus", "server-tools"},
        {"nativeGetRobloxVersions", "roblox-version"},
        {"nativeGetRobloxVersionsAsync", "roblox-version"},
        {"nativeGetSystemToolsStatus", "systemtools"},
        {"nativeImportClip", "clips"}, {"nativeImportClipFromBase64", "clips"},
        {"nativeInstallRobloxLive", "bootstrapper"},
        {"nativeIsRobloxRunning", "shared"}, {"nativeIsRobloxWindowReady", "shared"},
        {"nativeKillRoblox", "bootstrapper"},
        {"nativeLaunchRobloxCompanions", "multi-instance"},
        {"nativeLaunchRobloxUri", "bootstrapper"},
        {"nativeLaunchRobloxVersion", "roblox-version"},
        {"nativeLaunchClipManager", "shared"},
        {"nativeListClips", "clips"}, {"nativeListMacros", "macro"},
        {"nativeListMacrosAsync", "macro"},
        {"nativeListOwnerMacros", "macro"}, {"nativeListPresets", "presets"},
        {"nativeLoadClipSettings", "clips"}, {"nativeLoadLicense", "shared"},
        {"nativeLoadMacro", "macro"}, {"nativeLoadMacroAsync", "macro"},
        {"nativeLoadMacroDisplayState", "macro"},
        {"nativeLoadOwnerMacro", "macro"}, {"nativeLoadPreset", "presets"},
        {"nativeLoadPresetMetadata", "presets"},
        {"nativeLoadRobloxAppearanceSelection", "roblox-appearance"},
        {"nativeLoadSettings", "settings"}, {"nativeLoadSharedLocalData", "shared"},
        {"nativeVerifyLicenseAsync", "shared"},
        {"nativeMergeOwnerMacros", "macro"},
        {"nativeMoveClip", "clips"}, {"nativeOpenClipsFolder", "clips"},
        {"nativeOpenMacroFolder", "macro"},
        {"nativeOpenCursorFolder", "presets"},
        {"nativeOpenPresetsFolder", "presets"},
        {"nativeOpenRobloxAccountProfile", "accounts"},
        {"nativeOpenUrl", "shared"},
        {"nativePickBackgroundFile", "settings"},
        {"nativePickClips", "clips"},
        {"nativePickRobloxCompanionPrograms", "multi-instance"},
        {"nativePickRobloxIcon", "bootstrapper"},
        {"nativePlayMacroSystemToggleSound", "macro"},
        {"nativeReadAntiCheatReport", "tech"},
        {"nativeRefreshFastFlagAllowlist", "fastflags"},
        {"nativeEnsureMacroEngine", "macro"},
        {"nativeRefreshMacroHotkeys", "macro"}, {"nativeRenameClip", "clips"},
        {"nativeReportRobloxLaunchError", "bootstrapper"},
        {"nativeResolveRobloxAccount", "accounts"},
        {"nativeResolveRobloxAssetThumbnail", "marketplace"},
        {"nativeResolveRobloxPlayerServer", "server-tools"},
        {"nativeRestoreBackup", "profile"}, {"nativeRestoreRobloxAppearance", "roblox-appearance"},
        {"nativeRunMacro", "macro"}, {"nativeRunRobloxRepair", "bootstrapper"},
        {"nativeSaveClipSettings", "clips"}, {"nativeSaveLicense", "shared"},
        {"nativeSaveMacro", "macro"}, {"nativeSaveMacroDisplayState", "macro"},
        {"nativeSaveOwnerMacro", "macro"}, {"nativeSaveOwnerMacroOverride", "macro"},
        {"nativeSavePreset", "presets"}, {"nativeSavePresetMetadata", "presets"},
        {"nativeSaveReplayClip", "clips"},
        {"nativeSaveRobloxAppearanceSelection", "roblox-appearance"},
        {"nativeSaveSettings", "settings"},
        {"nativeSaveSharedLocalData", "shared"},
        {"nativeSetDiscordActivity", "discord"}, {"nativeSetLagHotkey", "lagswitch"},
        {"nativeSetMacroOverlayEnabled", "macro"}, {"nativeSetMacroOverlayPosition", "macro"},
        {"nativeSetMacroSystemEnabled", "macro"}, {"nativeSetMacroSystemHotkey", "macro"},
        {"nativeSetRobloxProtocolHandler", "bootstrapper"},
        {"nativeSetRobloxStaticDirectory", "bootstrapper"},
        {"nativeSetUiStartupDuration", "shared"},
        {"nativeSetWindowsTweak", "systemtools"},
        {"nativeShowRobloxServerOverlay", "server-tools"},
        {"nativeStartAntiCheatScan", "tech"}, {"nativeStartAutoInject", "fastflags"},
        {"nativeStartClipImport", "clips"}, {"nativeStartClipRecording", "clips"},
        {"nativeStartClipShare", "clips"}, {"nativeStartDrag", "shared"},
        {"nativeStopClipRecording", "clips"},
        {"nativeWriteRobloxClientSettings", "fastflags"}
    };
    for (const auto& [name, module] : bindingModules) {
        if (bindingName == name) return std::string(module);
    }
    return {};
}

class ProfileWebview : public webview::webview {
public:
    using Base = webview::webview;
    using Base::Base;

    template <typename Function, typename... Args>
    webview::noresult bind(const std::string& name, Function&& callback, Args&&... args) {
#if defined(Y4H_APP_PROFILE_FULL)
        return Base::bind(name, std::forward<Function>(callback), std::forward<Args>(args)...);
#else
        const std::string module = appProfileModuleForBinding(name);
        if (module.empty() || !appProfileHasModule(module)) {
            const std::string message = module.empty()
                ? "This native binding is not mapped for this app profile."
                : "This module is not enabled in this app profile.";
            return Base::bind(name, [message](const std::string&) {
                return nlohmann::json({{"success", false}, {"error", message}}).dump();
            });
        }
        return Base::bind(name, std::forward<Function>(callback), std::forward<Args>(args)...);
#endif
    }
};

static void appendStartupLog(const std::string& msg) {
    appendAppDebugLog("[startup] " + msg);
    try {
        const fs::path logDirectory = appStateDirectory();
        std::error_code directoryError;
        fs::create_directories(logDirectory, directoryError);
        if (directoryError) return;
        const std::string p = (logDirectory / "y4hrware_crash_log.txt").string();
        static std::once_flag trimLogOnce;
        std::call_once(trimLogOnce, [&]() {
            std::error_code ec;
            if (fs::exists(p, ec) && fs::file_size(p, ec) > 1024 * 1024) {
                std::ofstream reset(p, std::ios::trunc);
                if (reset) reset << "Previous oversized diagnostic log was cleared.\n";
            }
        });
        std::ofstream f(p, std::ios::app);
        if (f) f << msg << "\n";
    } catch (...) {}
}

static std::mutex g_appDebugLogMutex;
static std::deque<std::string> g_appDebugLog;
static constexpr size_t kAppDebugLogCapacity = 2000;

static void appendAppDebugLogImpl(const std::string& message) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm localTime{};
#ifdef _WIN32
    localtime_s(&localTime, &time);
#else
    localtime_r(&time, &localTime);
#endif
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count() % 1000;
    std::ostringstream line;
    line << std::put_time(&localTime, "%H:%M:%S") << '.'
         << std::setfill('0') << std::setw(3) << millis << " " << message;
    {
        std::lock_guard<std::mutex> lock(g_appDebugLogMutex);
        g_appDebugLog.push_back(line.str());
        if (g_appDebugLog.size() > kAppDebugLogCapacity)
            g_appDebugLog.pop_front();
    }
}

static std::string appDebugLogJson() {
    std::lock_guard<std::mutex> lock(g_appDebugLogMutex);
    return nlohmann::json(g_appDebugLog).dump();
}

static void clearAppDebugLog() {
    std::lock_guard<std::mutex> lock(g_appDebugLogMutex);
    g_appDebugLog.clear();
}

template <typename Function>
static std::thread makeGuardedThread(const std::string& name, Function&& function) {
    return std::thread([name, task = std::forward<Function>(function)]() mutable {
        try {
            task();
        } catch (const std::exception& error) {
            appendStartupLog(name + " failed: " + error.what());
        } catch (...) {
            appendStartupLog(name + " failed with an unknown exception");
        }
    });
}

class ShutdownGuard {
public:
    explicit ShutdownGuard(std::function<void()> shutdown) : shutdown_(std::move(shutdown)) {}
    ~ShutdownGuard() { run(); }

    void run() noexcept {
        if (!shutdown_) return;
        auto shutdown = std::move(shutdown_);
        try {
            shutdown();
        } catch (const std::exception& error) {
            appendStartupLog(std::string("worker shutdown failed: ") + error.what());
        } catch (...) {
            appendStartupLog("worker shutdown failed with an unknown exception");
        }
    }

private:
    std::function<void()> shutdown_;
};

// Auto-load the fflags offset table from the 'offsets' folder next to the exe.
// Defined here (after exeDirectory) so the identifier is visible.
static void autoLoadOffsets() {
#ifdef _WIN32
    std::string path = exeDirectory() + "/" + kFFlagsFile;
    std::lock_guard<std::mutex> offsetLock(g_fastFlagOperationMutex);
    FastFlagInjector& inj = getInjector();
    if (inj.loadOffsets(path)) {
        std::cerr << "[Y4hrware] Loaded " << inj.offsetCount()
                  << " flag offsets from " << path << "\n";
    } else {
        appendStartupLog("Fast Flag offsets were not loaded: " + inj.lastError());
    }
#endif
}

// ---- presets: named .json snapshots of the Fast Flags table ----

std::string presetsDir() {
    return (g_sharedUserDataDirectory / "presets").string();
}

std::string macrosDir() {
    return (g_sharedUserDataDirectory / "macros").string();
}

std::string ownerMacrosDir() {
    return (g_sharedUserDataDirectory / "owner_macros").string();
}

// Keeps preset names filesystem-safe (strips path separators and other
// characters that aren't allowed in filenames on Windows.
std::string sanitizeFilename(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        if (c < 32 || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') {
            out += '_';
        } else {
            out += static_cast<char>(c);
        }
    }
    // trim leading/trailing spaces and dots (Windows dislikes trailing dots)
    size_t start = out.find_first_not_of(" .");
    size_t end = out.find_last_not_of(" .");
    if (start == std::string::npos) return "preset";
    out = out.substr(start, end - start + 1);
    if (out.size() > 120) out.resize(120);
    static const std::set<std::string> reserved = {
        "con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
        "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"
    };
    std::string base = fs::path(out).stem().string();
    std::transform(base.begin(), base.end(), base.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (reserved.find(base) != reserved.end()) out.insert(out.begin(), '_');
    return out;
}

static fs::path macroFilePath(const std::string& name, const char* extension) {
    return fs::path(macrosDir()) / (sanitizeFilename(name) + extension);
}

static bool readMacroDocument(const fs::path& path, std::string& content, bool migrateLegacy) {
    const auto result = y4hr::macro::readDocument(path, migrateLegacy, kY4hrwareVersion);
    if (!result.error.empty()) appendStartupLog(result.error + ": " + path.string());
    content = result.content;
    return result.success;
}

static bool hasValidY4hrMacro(const fs::path& legacyPath) {
    std::string ignoredContent;
    return readMacroDocument(legacyPath.parent_path() / (legacyPath.stem().string() + ".y4hr"),
        ignoredContent, false);
}

static std::optional<std::string> findMacroTriggerConflict(const std::string& name, int triggerKey) {
    if (triggerKey <= 0) return std::nullopt;
    auto normalizeName = [](std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    };
    const std::string normalizedName = normalizeName(name);
    std::error_code ec;
    const fs::path directory(macrosDir());
    if (!fs::exists(directory, ec) || ec) return std::nullopt;
    for (const auto& entry : fs::directory_iterator(directory, ec)) {
        if (ec || !entry.is_regular_file()) continue;
        const auto extension = entry.path().extension();
        if (extension != ".y4hr" && extension != ".json") continue;
        if (extension == ".json" && hasValidY4hrMacro(entry.path())) continue;
        if (normalizeName(entry.path().stem().string()) == normalizedName) continue;
        std::string contents;
        if (!readMacroDocument(entry.path(), contents, extension == ".json")) continue;
        try {
            const auto document = nlohmann::json::parse(contents);
            if (document.value("enabled", false) && document.value("trigger_key", 0) == triggerKey) {
                return document.value("name", entry.path().stem().string());
            }
        } catch (const nlohmann::json::exception&) {
            continue;
        }
    }
    for (const auto& [ownerName, override] : g_ownerMacroOverrides) {
        if (override.enabled && override.trigger_key == triggerKey)
            return "owner macro \"" + ownerName + "\"";
    }
    if (g_current.macroSystemHotkeyEnabled && g_current.macroSystemHotkey == triggerKey)
        return "Macro System shortcut";
    if (g_current.clipHotkey == triggerKey) return "Replay save shortcut";
    return std::nullopt;
}

// Minimal escape for putting a plain name or command into a JSON string literal.
std::string jsonEscapeSimple(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

#ifdef _WIN32
std::string utf8FromWide(const std::wstring& input) {
    if (input.empty()) return {};
    int sizeNeeded = WideCharToMultiByte(CP_UTF8, 0, input.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (sizeNeeded <= 0) return {};
    std::string output(static_cast<size_t>(sizeNeeded), '\0');
    WideCharToMultiByte(CP_UTF8, 0, input.c_str(), -1, output.data(), sizeNeeded, nullptr, nullptr);
    output.resize(static_cast<size_t>(sizeNeeded - 1));
    return output;
}

std::string detectBackgroundKind(const std::wstring& path) {
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(::towlower(c));
    });
    static const std::vector<std::wstring> videoExts = {L".mp4", L".mov", L".m4v", L".webm", L".avi", L".mkv", L".wmv"};
    for (const auto& ext : videoExts) {
        if (lower.size() >= ext.size() && lower.compare(lower.size() - ext.size(), ext.size(), ext) == 0) {
            return "video";
        }
    }
    return "image";
}

std::string openBackgroundFilePickerNative() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return "";
    }
    const bool initializedCom = SUCCEEDED(hr);

    IFileOpenDialog* dialog = nullptr;
    hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(hr)) {
        if (initializedCom) CoUninitialize();
        return "";
    }

    const COMDLG_FILTERSPEC filters[] = {
        {L"Images", L"*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.webp"},
        {L"Videos", L"*.mp4;*.mov;*.m4v;*.webm;*.avi;*.mkv;*.wmv"},
        {L"All supported files", L"*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.webp;*.mp4;*.mov;*.m4v;*.webm;*.avi;*.mkv;*.wmv"}
    };
    dialog->SetFileTypes(3, filters);
    dialog->SetTitle(L"Choose a background image or video");

    IShellItem* resultItem = nullptr;
    hr = dialog->Show(nullptr);
    if (SUCCEEDED(hr)) {
        hr = dialog->GetResult(&resultItem);
        if (SUCCEEDED(hr) && resultItem) {
            PWSTR path = nullptr;
            hr = resultItem->GetDisplayName(SIGDN_FILESYSPATH, &path);
            if (SUCCEEDED(hr) && path) {
                std::wstring widePath(path);
                CoTaskMemFree(path);
                std::string utf8Path = utf8FromWide(widePath);
                std::string uri = "file:///" + utf8Path;
                for (char& ch : uri) {
                    if (ch == '\\') ch = '/';
                }
                std::string kind = detectBackgroundKind(widePath);
                std::string payload = "{\"src\":\"" + jsonEscapeSimple(uri) + "\",\"kind\":\"" + jsonEscapeSimple(kind) + "\"}";
                resultItem->Release();
                dialog->Release();
                if (initializedCom) CoUninitialize();
                return payload;
            }
        }
    }

    if (resultItem) resultItem->Release();
    if (dialog) dialog->Release();
    if (initializedCom) CoUninitialize();
    return "";
}

std::string openRobloxIconPickerNative() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return nlohmann::json({{"success", false}, {"error", "Windows could not open the file picker."}}).dump();
    }
    const bool initializedCom = SUCCEEDED(hr);
    IFileOpenDialog* dialog = nullptr;
    hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(hr)) {
        if (initializedCom) CoUninitialize();
        return nlohmann::json({{"success", false}, {"error", "Windows could not open the file picker."}}).dump();
    }

    const COMDLG_FILTERSPEC filter = {L"Icon files", L"*.ico"};
    hr = dialog->SetFileTypes(1, &filter);
    if (SUCCEEDED(hr)) hr = dialog->SetTitle(L"Choose a Roblox window icon");
    if (FAILED(hr)) {
        dialog->Release();
        if (initializedCom) CoUninitialize();
        return nlohmann::json({{"success", false}, {"error", "Windows could not configure the icon picker."}}).dump();
    }
    IShellItem* resultItem = nullptr;
    hr = dialog->Show(nullptr);
    if (SUCCEEDED(hr)) hr = dialog->GetResult(&resultItem);
    if (SUCCEEDED(hr) && resultItem) {
        PWSTR path = nullptr;
        hr = resultItem->GetDisplayName(SIGDN_FILESYSPATH, &path);
        if (SUCCEEDED(hr) && path) {
            const std::string result = nlohmann::json({
                {"success", true}, {"path", utf8FromWide(path)}
            }).dump();
            CoTaskMemFree(path);
            resultItem->Release();
            dialog->Release();
            if (initializedCom) CoUninitialize();
            return result;
        }
    }

    if (resultItem) resultItem->Release();
    dialog->Release();
    if (initializedCom) CoUninitialize();
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return nlohmann::json({{"success", true}, {"cancelled", true}}).dump();
    }
    return nlohmann::json({{"success", false}, {"error", "Windows could not read the selected icon file."}}).dump();
}

std::string openRobloxCompanionPickerNative() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return nlohmann::json({{"success", false}, {"error", "Windows could not open the program picker."}}).dump();
    }
    const bool initializedCom = SUCCEEDED(hr);
    IFileOpenDialog* dialog = nullptr;
    hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(hr)) {
        if (initializedCom) CoUninitialize();
        return nlohmann::json({{"success", false}, {"error", "Windows could not open the program picker."}}).dump();
    }

    const COMDLG_FILTERSPEC filter = {L"Applications", L"*.exe"};
    DWORD options = 0;
    hr = dialog->GetOptions(&options);
    if (SUCCEEDED(hr)) hr = dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    if (SUCCEEDED(hr)) hr = dialog->SetFileTypes(1, &filter);
    if (SUCCEEDED(hr)) hr = dialog->SetTitle(L"Choose programs to start with Roblox");
    if (FAILED(hr)) {
        dialog->Release();
        if (initializedCom) CoUninitialize();
        return nlohmann::json({{"success", false}, {"error", "Windows could not configure the program picker."}}).dump();
    }

    hr = dialog->Show(nullptr);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        dialog->Release();
        if (initializedCom) CoUninitialize();
        return nlohmann::json({{"success", true}, {"cancelled", true}}).dump();
    }
    IShellItemArray* items = nullptr;
    if (SUCCEEDED(hr)) hr = dialog->GetResults(&items);
    if (FAILED(hr) || !items) {
        if (items) items->Release();
        dialog->Release();
        if (initializedCom) CoUninitialize();
        return nlohmann::json({{"success", false}, {"error", "Windows could not read the selected programs."}}).dump();
    }

    DWORD count = 0;
    hr = items->GetCount(&count);
    if (FAILED(hr) || count > 10) {
        items->Release();
        dialog->Release();
        if (initializedCom) CoUninitialize();
        return nlohmann::json({{"success", false}, {"error", "Choose no more than 10 companion programs at a time."}}).dump();
    }
    nlohmann::json paths = nlohmann::json::array();
    for (DWORD index = 0; index < count; ++index) {
        IShellItem* item = nullptr;
        hr = items->GetItemAt(index, &item);
        if (FAILED(hr) || !item) {
            if (item) item->Release();
            items->Release();
            dialog->Release();
            if (initializedCom) CoUninitialize();
            return nlohmann::json({{"success", false}, {"error", "Windows could not read a selected program path."}}).dump();
        }
        PWSTR path = nullptr;
        hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
        item->Release();
        if (FAILED(hr) || !path) {
            if (path) CoTaskMemFree(path);
            items->Release();
            dialog->Release();
            if (initializedCom) CoUninitialize();
            return nlohmann::json({{"success", false}, {"error", "Windows could not read a selected program path."}}).dump();
        }
        const std::string utf8Path = utf8FromWide(path);
        CoTaskMemFree(path);
        if (utf8Path.empty()) {
            items->Release();
            dialog->Release();
            if (initializedCom) CoUninitialize();
            return nlohmann::json({{"success", false}, {"error", "Windows could not convert a selected program path."}}).dump();
        }
        paths.push_back(utf8Path);
    }
    items->Release();
    dialog->Release();
    if (initializedCom) CoUninitialize();
    return nlohmann::json({{"success", true}, {"paths", std::move(paths)}}).dump();
}
#endif

static std::string trimAscii(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static std::string toUpperAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

static std::string normalizeLayoutName(const std::string& layout) {
    std::string normalized = toUpperAscii(trimAscii(layout));
    if (normalized == "AZERTY") return "azerty";
    if (normalized == "QWERTY") return "qwerty";
    return normalized.empty() ? "qwerty" : normalized;
}

static std::string applyKeyboardLayoutMapping(const std::string& input, const std::string& baseLayout, const std::string& userLayout) {
    std::string base = normalizeLayoutName(baseLayout);
    std::string user = normalizeLayoutName(userLayout);
    if (base.empty() || user.empty() || base == user) return input;

    auto mapChar = [](char ch, const std::string& from, const std::string& to) -> char {
        if (from == "azerty" && to == "qwerty") {
            switch (std::toupper(static_cast<unsigned char>(ch))) {
                case 'A': return 'Q';
                case 'Q': return 'A';
                case 'W': return 'Z';
                case 'Z': return 'W';
                default: return ch;
            }
        }
        if (from == "qwerty" && to == "azerty") {
            switch (std::toupper(static_cast<unsigned char>(ch))) {
                case 'Q': return 'A';
                case 'A': return 'Q';
                case 'Z': return 'W';
                case 'W': return 'Z';
                default: return ch;
            }
        }
        return ch;
    };

    std::string out;
    out.reserve(input.size());
    for (char ch : input) {
        if (ch == '{' || ch == '}') {
            out.push_back(ch);
            continue;
        }
        out.push_back(mapChar(ch, base, user));
    }
    return out;
}

static std::unordered_map<std::string, OwnerMacroOverride> parseOwnerMacroOverrides(const std::string& rawJson) {
    std::unordered_map<std::string, OwnerMacroOverride> result;
    std::string json = trimAscii(rawJson);
    if (json.empty() || json.front() != '{') return result;

    size_t pos = 1;
    while (pos < json.size()) {
        while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
        if (pos >= json.size() || json[pos] == '}') break;
        if (json[pos] != '"') break;
        pos++;
        size_t nameStart = pos;
        while (pos < json.size() && json[pos] != '"') pos++;
        if (pos >= json.size()) break;
        std::string name = json.substr(nameStart, pos - nameStart);
        pos++;
        while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
        if (pos >= json.size() || json[pos] != ':') break;
        pos++;
        while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
        if (pos >= json.size() || json[pos] != '{') break;
        pos++;
        OwnerMacroOverride override;
        while (pos < json.size()) {
            while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
            if (pos >= json.size() || json[pos] == '}') { pos++; break; }
            if (json[pos] != '"') break;
            pos++;
            size_t keyStart = pos;
            while (pos < json.size() && json[pos] != '"') pos++;
            if (pos >= json.size()) break;
            std::string key = json.substr(keyStart, pos - keyStart);
            pos++;
            while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
            if (pos >= json.size() || json[pos] != ':') break;
            pos++;
            while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
            if (pos < json.size() && json[pos] == '"') {
                pos++;
                size_t valueStart = pos;
                while (pos < json.size() && json[pos] != '"') pos++;
                if (pos < json.size()) {
                    std::string value = json.substr(valueStart, pos - valueStart);
                    if (key == "keyboard_layout") override.keyboard_layout = normalizeLayoutName(value);
                    pos++;
                }
            } else {
                size_t start = pos;
                while (pos < json.size() && json[pos] != ',' && json[pos] != '}') pos++;
                std::string raw = json.substr(start, pos - start);
                if (key == "trigger_key") {
                    try { override.trigger_key = std::stoi(raw); } catch (...) {}
                } else if (key == "enabled") {
                    override.enabled = (raw == "true");
                }
            }
            while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
            if (pos < json.size() && json[pos] == ',') { pos++; continue; }
            if (pos < json.size() && json[pos] == '}') { pos++; break; }
        }
        result[name] = override;
        while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
        if (pos < json.size() && json[pos] == ',') { pos++; continue; }
        if (pos < json.size() && json[pos] == '}') break;
    }
    return result;
}

static std::vector<std::string> splitFields(const std::string& line) {
    std::vector<std::string> parts;
    std::string token;
    std::istringstream iss(line);
    while (iss >> token) {
        parts.push_back(token);
    }
    return parts;
}

// Simple JSON parsing helpers for macro hotkeys
static bool jsonExtractInt(const std::string& json, const std::string& key, int& outValue) {
    size_t keyPos = json.find("\"" + key + "\":");
    if (keyPos == std::string::npos) {
        keyPos = json.find("\"" + key + "\" :");
        if (keyPos == std::string::npos) return false;
    }
    size_t colonPos = json.find(":", keyPos);
    if (colonPos == std::string::npos) return false;
    size_t numStart = json.find_first_not_of(" \t\r\n", colonPos + 1);
    if (numStart == std::string::npos) return false;
    size_t numEnd = json.find_first_not_of("0123456789-", numStart);
    if (numEnd == std::string::npos) numEnd = json.size();
    std::string numStr = json.substr(numStart, numEnd - numStart);
    try {
        outValue = std::stoi(numStr);
        appendStartupLog("jsonExtractInt extracted '" + numStr + "' for key '" + key + "'");
        return true;
    } catch (...) {
        appendStartupLog("jsonExtractInt failed to parse '" + numStr + "' for key '" + key + "'");
        return false;
    }
}

static bool jsonExtractBool(const std::string& json, const std::string& key, bool& outValue) {
    size_t keyPos = json.find("\"" + key + "\":");
    if (keyPos == std::string::npos) return false;
    size_t truePos = json.find("true", keyPos);
    size_t falsePos = json.find("false", keyPos);
    if (truePos != std::string::npos && (falsePos == std::string::npos || truePos < falsePos)) {
        outValue = true;
        return true;
    }
    if (falsePos != std::string::npos) {
        outValue = false;
        return true;
    }
    return false;
}

static int parseHexColor(const std::string& hex, int defaultColor = 0xFFFFFF) {
    if (hex.size() != 7 || hex[0] != '#') return defaultColor;
    try {
        int r = std::stoi(hex.substr(1, 2), nullptr, 16);
        int g = std::stoi(hex.substr(3, 2), nullptr, 16);
        int b = std::stoi(hex.substr(5, 2), nullptr, 16);
        return (b << 16) | (g << 8) | r;
    } catch (...) {
        return defaultColor;
    }
}

#ifdef _WIN32
static void queueMacroOverlayRefresh() {
#ifdef _WIN32
    if (!g_macroOverlayVisible.load() || !g_macroOverlayWindow) {
        return;
    }
    if (IsWindow(g_macroOverlayWindow)) {
        PostMessageW(g_macroOverlayWindow, WM_APP + 1, 0, 0);
    }
#endif
}

static nlohmann::json macroOverlayPayload() {
    const Settings settings = currentSettingsSnapshot();
    const bool compact = shouldUseCompactOverlay(settings, g_macroOverlayWindow);
    nlohmann::json rows = nlohmann::json::array();
    int activeCount = 0;
    std::lock_guard<std::mutex> hotLock(g_macroHotkeys_mutex);
    for (const auto& [keyCode, macro] : g_macroHotkeys) {
        bool active = false;
        bool pressed = false;
        {
            std::lock_guard<std::mutex> stateLock(g_macroRuntimeState_mutex);
            const auto state = g_macroRuntimeStates.find(keyCode);
            if (state != g_macroRuntimeStates.end()) {
                active = state->second.active;
                pressed = state->second.triggerPressed;
            }
        }
        if (active) ++activeCount;
        rows.push_back({
            {"name", macro.name},
            {"key", getTriggerKeyLabel(keyCode)},
            {"state", active ? "running" : (pressed ? "triggered" : "idle")}
        });
    }
    return {{"activeCount", activeCount}, {"rows", std::move(rows)}, {"compact", compact},
            {"theme", {
                {"accent", settings.uiAccentColor},
                {"surface", settings.uiSurfaceColor},
                {"text", settings.uiTextColor},
                {"opacity", settings.uiSurfaceOpacity},
                {"blur", settings.uiBlurStrength},
                {"radius", settings.uiCornerRadius},
                {"glassBlurEnabled", settings.uiGlassBlurEnabled},
                {"reduceTransparency", settings.reduceTransparency},
                {"highContrast", settings.highContrast},
                {"reduceMotion", settings.reduceMotion},
                {"liquidGlass", settings.overlayLiquidGlass}
            }}};
}

static void updateMacroOverlayHtml() {
    if (!g_macroOverlayWebview || !g_macroOverlayReady.load()) return;
    const std::string payload = macroOverlayPayload().dump();
    static std::mutex previousPayloadMutex;
    static std::string previousPayload;
    {
        std::lock_guard<std::mutex> lock(previousPayloadMutex);
        if (payload == previousPayload) return;
        previousPayload = payload;
    }
    g_macroOverlayWebview->dispatch([payload]() {
        if (g_macroOverlayWebview)
            g_macroOverlayWebview->eval("window.setMacroOverlay(" + payload + ")");
    });
}

static void setMacroRuntimeState(int triggerKey, bool active, bool triggerPressed) {
    {
        std::lock_guard<std::mutex> lock(g_macroRuntimeState_mutex);
        auto& state = g_macroRuntimeStates[triggerKey];
        state.active = active;
        state.triggerPressed = triggerPressed;
    }
    queueMacroOverlayRefresh();
}

static void clearMacroRuntimeStates() {
    std::lock_guard<std::mutex> lock(g_macroRuntimeState_mutex);
    g_macroRuntimeStates.clear();
}

static LRESULT CALLBACK macroOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_DESTROY:
        KillTimer(hwnd, 2);
        KillTimer(hwnd, 3);
        return 0;
    case WM_SIZE:
        if (g_macroOverlayWebview) {
            auto widget = g_macroOverlayWebview->widget();
            if (widget.ok()) {
                RECT client{};
                GetClientRect(hwnd, &client);
                SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                    client.right, client.bottom,
                    SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
        return 0;
    case WM_TIMER:
        if (wParam == 3) {
            updateMacroOverlayHtml();
            return 0;
        }
        if (wParam == 2) {
            KillTimer(hwnd, 2);
            g_macroOverlayReady.store(true);
            appendStartupLog("macro overlay ready: native fallback");
            if (g_macroOverlayWebview) {
                auto widget = g_macroOverlayWebview->widget();
                if (widget.ok()) {
                    RECT client{};
                    GetClientRect(hwnd, &client);
                    SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                        client.right, client.bottom,
                        SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                }
            }
            PostMessageW(hwnd, WM_APP + 1, 0, 0);
        }
        return 0;
    case WM_APP + 1:
        if (g_macroOverlayVisible.load()) {
            SetTimer(hwnd, 3, 250, nullptr);
            updateMacroOverlayHtml();
        } else {
            KillTimer(hwnd, 3);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTCAPTION;
    case WM_LBUTTONDOWN: {
        SetCapture(hwnd);
        g_macroOverlayDragging = true;
        POINT p;
        GetCursorPos(&p);
        RECT r;
        GetWindowRect(hwnd, &r);
        g_macroOverlayDragOrigin.x = p.x - r.left;
        g_macroOverlayDragOrigin.y = p.y - r.top;
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_macroOverlayDragging) {
            POINT p;
            GetCursorPos(&p);
            SetWindowPos(hwnd, nullptr, p.x - g_macroOverlayDragOrigin.x, p.y - g_macroOverlayDragOrigin.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            g_macroOverlayX.store(p.x - g_macroOverlayDragOrigin.x);
            g_macroOverlayY.store(p.y - g_macroOverlayDragOrigin.y);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_macroOverlayDragging) {
            ReleaseCapture();
            g_macroOverlayDragging = false;
            RECT bounds{};
            GetWindowRect(hwnd, &bounds);
            const int width = std::max(1, static_cast<int>(bounds.right - bounds.left));
            const int height = std::max(1, static_cast<int>(bounds.bottom - bounds.top));
            const POINT snapped = snapOverlayPosition(
                hwnd, g_macroOverlayX.load(), g_macroOverlayY.load(), width, height);
            g_macroOverlayX.store(snapped.x);
            g_macroOverlayY.store(snapped.y);
            SetWindowPos(hwnd, nullptr, snapped.x, snapped.y, 0, 0,
                SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            const Settings settings = updateCurrentSettings([](Settings& current) {
                current.macroOverlayX = g_macroOverlayX.load();
                current.macroOverlayY = g_macroOverlayY.load();
                current.macroOverlayEnabled = g_macroOverlayVisible.load();
            });
            saveSettings(g_settingsPath, settings);
        }
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static void updateMacroOverlayWindow() {
#if defined(_WIN32)
    static std::recursive_mutex s_overlayMutex;
    std::lock_guard<std::recursive_mutex> _overlayLock(s_overlayMutex);
    try {
#endif
#ifdef _WIN32
    if ((appProfileHasModule("macro") || appProfileHasModule("tech")) &&
        !moduleProcessLockAvailable("macro-hotkeys")) {
        if (g_macroOverlayWindow) ShowWindow(g_macroOverlayWindow, SW_HIDE);
        return;
    }

    if (!g_macroOverlayVisible.load()) {
        if (g_macroOverlayWindow) {
            KillTimer(g_macroOverlayWindow, 3);
            ShowWindow(g_macroOverlayWindow, SW_HIDE);
        }
        return;
    }

    if (!g_macroOverlayWindow) {
        appendStartupLog("updateMacroOverlayWindow: registering class");
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = macroOverlayWndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"Y4hrwareMacroOverlay";
                wc.hCursor = LoadCursorW(nullptr, L"IDC_ARROW");
            registered = (RegisterClassExW(&wc) != 0) || (GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
            appendStartupLog(std::string("updateMacroOverlayWindow: registered=" ) + (registered ? "true" : "false"));
        }

        appendStartupLog("updateMacroOverlayWindow: creating window");
        g_macroOverlayWindow = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            L"Y4hrwareMacroOverlay",
            L"Macro Overlay",
            WS_POPUP,
            g_macroOverlayX.load(), g_macroOverlayY.load(), 320, 160,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        appendStartupLog(std::string("updateMacroOverlayWindow: CreateWindowExW returned ") + (g_macroOverlayWindow ? "hwnd" : "null"));
        applyOverlayCaptureProtection(g_macroOverlayWindow);
        if (g_macroOverlayWindow) {
            try {
                g_macroOverlayWebview = std::make_unique<webview::webview>(false, g_macroOverlayWindow);
                if (auto controllerResult = g_macroOverlayWebview->browser_controller(); controllerResult.ok()) {
                    auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
                    ICoreWebView2Controller2* controller2 = nullptr;
                    if (controller && SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&controller2))) && controller2) {
                        COREWEBVIEW2_COLOR transparent{0, 0, 0, 0};
                        controller2->put_DefaultBackgroundColor(transparent);
                        controller2->Release();
                    }
                }
                g_macroOverlayWebview->bind("nativeMacroOverlayReady", [](const std::string&) -> std::string {
                    g_macroOverlayReady.store(true);
                    appendStartupLog("macro overlay ready: HTML callback");
                    if (g_macroOverlayWindow) PostMessageW(g_macroOverlayWindow, WM_APP + 1, 0, 0);
                    return "true";
                });
                g_macroOverlayWebview->bind("nativeStartOverlayDrag", [](const std::string&) -> std::string {
                    if (!g_macroOverlayWindow) return "false";
                    ReleaseCapture();
                    SendMessageW(g_macroOverlayWindow, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                    RECT bounds{};
                    if (GetWindowRect(g_macroOverlayWindow, &bounds)) {
                        const POINT snapped = snapOverlayPosition(g_macroOverlayWindow,
                            bounds.left, bounds.top, bounds.right - bounds.left,
                            bounds.bottom - bounds.top);
                        SetWindowPos(g_macroOverlayWindow, nullptr, snapped.x, snapped.y, 0, 0,
                            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                        g_macroOverlayX.store(snapped.x);
                        g_macroOverlayY.store(snapped.y);
                        const Settings settings = updateCurrentSettings([&](Settings& current) {
                            current.macroOverlayX = snapped.x;
                            current.macroOverlayY = snapped.y;
                            current.macroOverlayEnabled = g_macroOverlayVisible.load();
                        });
                        saveSettings(g_settingsPath, settings);
                    }
                    return "true";
                });
                g_macroOverlayWebview->set_html(decodeEmbeddedUi(MACRO_OVERLAY_HTML_DATA, MACRO_OVERLAY_HTML_DATA_SIZE));
                // NavigateToString is asynchronous. Some WebView2 versions can
                // miss the DOM callback, so make the child visible and refresh
                // through the same native fallback used by other overlays.
                SetTimer(g_macroOverlayWindow, 2, 400, nullptr);
                appendStartupLog("macro overlay WebView initialized");
            } catch (const std::exception& error) {
                appendStartupLog(std::string("macro overlay WebView initialization failed: ") + error.what());
                g_macroOverlayReady.store(false);
                g_macroOverlayWebview.reset();
            }
        }
    }

    if (!g_macroOverlayWindow) {
        appendStartupLog("updateMacroOverlayWindow: no window handle, exit");
        return;
    }
    applyOverlayCaptureProtection(g_macroOverlayWindow);

    std::vector<std::pair<std::string, std::string>> rows;
    {
        std::lock_guard<std::mutex> hotLock(g_macroHotkeys_mutex);
        for (const auto& [keyCode, macro] : g_macroHotkeys) {
            bool active = false;
            bool pressed = false;
            {
                std::lock_guard<std::mutex> stateLock(g_macroRuntimeState_mutex);
                auto it = g_macroRuntimeStates.find(keyCode);
                if (it != g_macroRuntimeStates.end()) {
                    active = it->second.active;
                    pressed = it->second.triggerPressed;
                }
            }
            rows.emplace_back(macro.name, active ? "RUNNING" : (pressed ? "TRIGGERED" : "IDLE"));
        }
    }

    const Settings currentSettings = currentSettingsSnapshot();
    const bool compact = shouldUseCompactOverlay(currentSettings, g_macroOverlayWindow);
    const int width = compact ? 250 : 300;
    const int height = compact
        ? std::clamp(110 + static_cast<int>(rows.size()) * 32, 120, 420)
        : std::clamp(124 + static_cast<int>(rows.size()) * 41, 155, 520);
    int x = std::max(0, g_macroOverlayX.load());
    int y = std::max(0, g_macroOverlayY.load());
    g_macroOverlayX.store(x);
    g_macroOverlayY.store(y);
    if (currentSettings.macroOverlayX != x || currentSettings.macroOverlayY != y) {
        const Settings settings = updateCurrentSettings([&](Settings& current) {
            current.macroOverlayX = x;
            current.macroOverlayY = y;
        });
        saveSettings(g_settingsPath, settings);
    }

    SetWindowLongPtrW(g_macroOverlayWindow, GWL_EXSTYLE, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE);
    SetWindowPos(g_macroOverlayWindow, HWND_TOPMOST, x, y, width, height, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    if (g_macroOverlayWebview) {
        auto widget = g_macroOverlayWebview->widget();
        if (widget.ok()) {
            SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        if (auto controllerResult = g_macroOverlayWebview->browser_controller(); controllerResult.ok()) {
            auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
            if (controller) {
                RECT bounds{0, 0, width, height};
                controller->put_Bounds(bounds);
            }
        }
    }
    ShowWindow(g_macroOverlayWindow, SW_SHOWNOACTIVATE);
    PostMessageW(g_macroOverlayWindow, WM_APP + 1, 0, 0);
    updateMacroOverlayHtml();
#else
    // Non-Windows: no-op
    (void)g_macroOverlayVisible;
#endif
#if defined(_WIN32)
    } catch (const std::exception& e) {
        appendStartupLog(std::string("updateMacroOverlayWindow: C++ exception: ") + e.what());
    } catch (...) {
        appendStartupLog("updateMacroOverlayWindow: unknown C++ exception");
    }
#endif
}


#ifdef _WIN32

static void positionMusicLyricsOverlay() {
    HMONITOR monitor = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return;
    const int workWidth = info.rcWork.right - info.rcWork.left;
    const int workHeight = info.rcWork.bottom - info.rcWork.top;
    g_musicLyricsOverlayWidth = std::min(560, std::max(320, workWidth - 36));
    g_musicLyricsOverlayHeight = 148;
    const Settings settings = currentSettingsSnapshot();
    if (settings.musicLyricsOverlayX != -1 && settings.musicLyricsOverlayY != -1) {
        g_musicLyricsOverlayX = settings.musicLyricsOverlayX;
        g_musicLyricsOverlayY = settings.musicLyricsOverlayY;
    } else {
        g_musicLyricsOverlayX = info.rcWork.left +
            std::max(0, (workWidth - g_musicLyricsOverlayWidth) / 2);
        g_musicLyricsOverlayY = info.rcWork.top +
            std::max(0, std::min(workHeight - g_musicLyricsOverlayHeight,
                workHeight * 67 / 100));
    }
    const POINT snapped = snapOverlayPosition(nullptr, g_musicLyricsOverlayX,
        g_musicLyricsOverlayY, g_musicLyricsOverlayWidth, g_musicLyricsOverlayHeight);
    g_musicLyricsOverlayX = snapped.x;
    g_musicLyricsOverlayY = snapped.y;
}

static LRESULT CALLBACK musicLyricsCloseHitWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_LBUTTONUP:
        if (g_musicLyricsOverlayWindow && IsWindow(g_musicLyricsOverlayWindow))
            PostMessageW(g_musicLyricsOverlayWindow, WM_APP + 3, 0, 0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        if (g_musicLyricsCloseHitWindow == hwnd) g_musicLyricsCloseHitWindow = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static bool ensureMusicLyricsCloseHitWindow(std::string* errorMessage = nullptr) {
    if (g_musicLyricsCloseHitWindow && IsWindow(g_musicLyricsCloseHitWindow)) return true;

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = musicLyricsCloseHitWndProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32649));
        windowClass.lpszClassName = L"Y4hrwareMusicLyricsCloseHitTarget";
        registered = RegisterClassExW(&windowClass) != 0 ||
            GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
    if (!registered) {
        if (errorMessage) *errorMessage = "Could not register the native lyrics close button.";
        appendStartupLog("music lyrics close button window class registration failed");
        return false;
    }

    g_musicLyricsCloseHitWindow = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"Y4hrwareMusicLyricsCloseHitTarget",
        L"",
        WS_POPUP,
        0, 0, 27, 27,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_musicLyricsCloseHitWindow) {
        if (errorMessage) *errorMessage = "Could not create the native lyrics close button.";
        appendStartupLog("music lyrics close button window creation failed");
        return false;
    }
    if (!applyOverlayCaptureProtection(g_musicLyricsCloseHitWindow))
        appendStartupLog("Could not apply screen-capture protection to the lyrics close button.");
    return true;
}

static bool positionMusicLyricsCloseHitWindow(
    double left, double top, double width, double height, double scale,
    std::string* errorMessage = nullptr) {
    if (!ensureMusicLyricsCloseHitWindow(errorMessage)) return false;
    if (!std::isfinite(left) || !std::isfinite(top) ||
        !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(scale) ||
        left < 0 || top < 0 || width < 1 || height < 1 ||
        width > 100 || height > 100 || scale < 0.5 || scale > 4 ||
        left + width > static_cast<double>(g_musicLyricsOverlayWidth) / scale + 1 ||
        top + height > static_cast<double>(g_musicLyricsOverlayHeight) / scale + 1) {
        if (errorMessage) *errorMessage = "The lyrics close button bounds are invalid.";
        return false;
    }

    const int pixelLeft = g_musicLyricsOverlayX + static_cast<int>(std::lround(left * scale));
    const int pixelTop = g_musicLyricsOverlayY + static_cast<int>(std::lround(top * scale));
    const int pixelWidth = std::max(1, static_cast<int>(std::lround(width * scale)));
    const int pixelHeight = std::max(1, static_cast<int>(std::lround(height * scale)));
    HRGN hitRegion = CreateEllipticRgn(0, 0, pixelWidth, pixelHeight);
    if (!hitRegion) {
        if (errorMessage) *errorMessage = "Could not create the lyrics close button hit area.";
        appendStartupLog("music lyrics close button region creation failed");
        return false;
    }
    if (!SetWindowRgn(g_musicLyricsCloseHitWindow, hitRegion, TRUE)) {
        DeleteObject(hitRegion);
        if (errorMessage) *errorMessage = "Could not set the lyrics close button hit area.";
        appendStartupLog("music lyrics close button region assignment failed");
        return false;
    }
    const UINT flags = SWP_NOACTIVATE |
        (g_musicLyricsOverlayWindow && IsWindowVisible(g_musicLyricsOverlayWindow)
            ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
    if (!SetWindowPos(g_musicLyricsCloseHitWindow, HWND_TOPMOST,
        pixelLeft, pixelTop, pixelWidth, pixelHeight, flags)) {
        if (errorMessage) *errorMessage = "Could not position the lyrics close button.";
        appendStartupLog("music lyrics close button positioning failed");
        return false;
    }
    return true;
}

static bool positionMusicLyricsCloseHitWindowDefault(std::string* errorMessage = nullptr) {
    const UINT dpi = g_musicLyricsOverlayWindow
        ? GetDpiForWindow(g_musicLyricsOverlayWindow) : 96;
    const double scale = dpi > 0 ? static_cast<double>(dpi) / 96.0 : 1.0;
    const double cssWidth = static_cast<double>(g_musicLyricsOverlayWidth) / scale;
    const double captionPadding = cssWidth <= 560 ? 12.0 : 18.0;
    const double cardWidth = std::max(0.0,
        std::min(cssWidth - captionPadding * 2.0, 520.0));
    const double closeLeft = 1.0 + captionPadding + cardWidth - 9.0 - 27.0;
    return positionMusicLyricsCloseHitWindow(closeLeft, 72.0, 27.0, 27.0, scale, errorMessage);
}

static void persistMusicLyricsOverlayPosition(HWND hwnd) {
    RECT bounds{};
    if (!GetWindowRect(hwnd, &bounds)) {
        appendStartupLog("Could not read the lyrics overlay position after dragging.");
        return;
    }
    const POINT snapped = snapOverlayPosition(hwnd, bounds.left, bounds.top,
        bounds.right - bounds.left, bounds.bottom - bounds.top);
    g_musicLyricsOverlayX = snapped.x;
    g_musicLyricsOverlayY = snapped.y;
    SetWindowPos(hwnd, nullptr, snapped.x, snapped.y, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    const Settings settings = updateCurrentSettings([](Settings& current) {
        current.musicLyricsOverlayX = g_musicLyricsOverlayX;
        current.musicLyricsOverlayY = g_musicLyricsOverlayY;
    });
    saveSettings(g_settingsPath, settings);
    if (g_musicLyricsCloseHitWindow && IsWindow(g_musicLyricsCloseHitWindow)) {
        std::string error;
        if (!positionMusicLyricsCloseHitWindowDefault(&error)) {
            appendStartupLog("Could not move the lyrics close target after dragging: " + error);
        }
    }
}

static void applyMusicOverlayDensity(bool compact) {
    const int width = compact ? 300 : 360;
    const int height = compact ? 116 : 144;
    if (g_musicOverlayCompact == compact &&
        g_musicOverlayWidth == width && g_musicOverlayHeight == height) {
        return;
    }
    g_musicOverlayCompact = compact;
    g_musicOverlayWidth = width;
    g_musicOverlayHeight = height;
    if (!g_musicOverlayWindow || !IsWindow(g_musicOverlayWindow)) return;

    const POINT snapped = snapOverlayPosition(g_musicOverlayWindow,
        g_musicOverlayX, g_musicOverlayY, width, height);
    g_musicOverlayX = snapped.x;
    g_musicOverlayY = snapped.y;
    SetWindowPos(g_musicOverlayWindow, nullptr,
        g_musicOverlayX, g_musicOverlayY, width, height,
        SWP_NOACTIVATE | SWP_NOZORDER);
    if (g_musicOverlayWebview) {
        auto widget = g_musicOverlayWebview->widget();
        if (widget.ok()) {
            SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        if (auto controllerResult = g_musicOverlayWebview->browser_controller();
            controllerResult.ok()) {
            auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
            if (controller) {
                RECT bounds{0, 0, width, height};
                controller->put_Bounds(bounds);
            }
        }
    }
}

static void updateMusicOverlayHtml() {
    if (!g_musicOverlayWebview || !g_musicOverlayReady.load()) return;
    try {
        const auto settings = currentSettingsSnapshot();
        const bool compact = shouldUseCompactOverlay(settings, g_musicOverlayWindow);
        applyMusicOverlayDensity(compact);
        auto payload = y4hrware::music::getStateForOverlay(g_musicOverlayArtworkVersion);
        g_musicOverlayArtworkVersion = payload.value(
            "artworkVersion", g_musicOverlayArtworkVersion);
        payload["compact"] = compact;
        payload["theme"] = {
            {"accent", settings.uiAccentColor},
            {"background", settings.uiBackgroundColor},
            {"surface", settings.uiSurfaceColor},
            {"text", settings.uiTextColor},
            {"opacity", settings.uiSurfaceOpacity},
            {"blur", settings.uiBlurStrength},
            {"radius", settings.uiCornerRadius},
            {"glassBlurEnabled", settings.uiGlassBlurEnabled},
            {"reduceTransparency", settings.reduceTransparency},
            {"highContrast", settings.highContrast},
            {"reduceMotion", settings.reduceMotion},
            {"liquidGlass", settings.overlayLiquidGlass}
        };
        g_musicOverlayWebview->eval(
            "if(typeof window.setMusicOverlay==='function')window.setMusicOverlay(" +
            payload.dump() + ");");
    } catch (const std::exception& error) {
        appendStartupLog(std::string("music overlay refresh failed: ") + error.what());
    }
}

static void updateMusicLyricsOverlayHtml() {
    if (!g_musicLyricsOverlayWebview || !g_musicLyricsOverlayReady.load()) return;
    try {
        const auto settings = currentSettingsSnapshot();
        auto payload = y4hrware::music::getState();
        payload["compact"] = false;
        payload["lyricsMode"] = true;
        payload["theme"] = {
            {"accent", settings.uiAccentColor},
            {"background", settings.uiBackgroundColor},
            {"surface", settings.uiSurfaceColor},
            {"text", settings.uiTextColor},
            {"opacity", settings.uiSurfaceOpacity},
            {"blur", settings.uiBlurStrength},
            {"radius", settings.uiCornerRadius},
            {"glassBlurEnabled", settings.uiGlassBlurEnabled},
            {"reduceTransparency", settings.reduceTransparency},
            {"highContrast", settings.highContrast},
            {"reduceMotion", settings.reduceMotion},
            {"liquidGlass", settings.overlayLiquidGlass}
        };
        {
            std::lock_guard<std::mutex> lock(g_musicLyricsOverlayStateMutex);
            payload["lyricsOverlay"] = g_musicLyricsOverlayState;
        }
        g_musicLyricsOverlayWebview->eval(
            "if(typeof window.setMusicOverlay==='function')window.setMusicOverlay(" +
            payload.dump() + ");");
    } catch (const std::exception& error) {
        appendStartupLog(std::string("music lyrics overlay refresh failed: ") + error.what());
    }
}

static LRESULT CALLBACK musicLyricsOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_DESTROY:
        KillTimer(hwnd, 4);
        KillTimer(hwnd, 5);
        if (g_musicLyricsCloseHitWindow && IsWindow(g_musicLyricsCloseHitWindow))
            ShowWindow(g_musicLyricsCloseHitWindow, SW_HIDE);
        return 0;
    case WM_SIZE:
        if (g_musicLyricsOverlayWebview) {
            auto widget = g_musicLyricsOverlayWebview->widget();
            if (widget.ok()) {
                RECT client{};
                GetClientRect(hwnd, &client);
                SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                    client.right, client.bottom, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
        return 0;
    case WM_TIMER:
        if (wParam == 4) {
            KillTimer(hwnd, 4);
            g_musicLyricsOverlayReady.store(true);
            updateMusicLyricsOverlayHtml();
            return 0;
        }
        if (wParam == 5) {
            updateMusicLyricsOverlayHtml();
            return 0;
        }
        break;
    case WM_APP + 2:
        updateMusicLyricsOverlayHtml();
        return 0;
    case WM_APP + 3:
        setMusicLyricsOverlayVisible(false);
        return 0;
    case WM_EXITSIZEMOVE:
        persistMusicLyricsOverlayPosition(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        if ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) return HTCAPTION;
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK musicOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_DESTROY:
        KillTimer(hwnd, 2);
        KillTimer(hwnd, 3);
        return 0;
    case WM_SIZE:
        if (g_musicOverlayWebview) {
            auto widget = g_musicOverlayWebview->widget();
            if (widget.ok()) {
                RECT client{};
                GetClientRect(hwnd, &client);
                SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                    client.right, client.bottom, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
        return 0;
    case WM_TIMER:
        if (wParam == 2) {
            KillTimer(hwnd, 2);
            g_musicOverlayReady.store(true);
            updateMusicOverlayHtml();
            return 0;
        }
        if (wParam == 3) {
            updateMusicOverlayHtml();
            return 0;
        }
        break;
    case WM_APP + 1:
        updateMusicOverlayHtml();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static bool setMusicOverlayVisible(bool visible, std::string* errorMessage = nullptr) {
    g_musicOverlayVisible.store(visible);
    if (!visible) {
        if (g_musicOverlayWindow && IsWindow(g_musicOverlayWindow)) {
            KillTimer(g_musicOverlayWindow, 3);
            ShowWindow(g_musicOverlayWindow, SW_HIDE);
        }
        return true;
    }

    if (!appProfileHasModule("music")) {
        if (errorMessage) *errorMessage = "Music is not enabled in this app profile.";
        g_musicOverlayVisible.store(false);
        return false;
    }
    const auto settings = currentSettingsSnapshot();
    applyMusicOverlayDensity(shouldUseCompactOverlay(settings, g_musicOverlayWindow));
    if (!g_musicOverlayWindow) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW windowClass{};
            windowClass.cbSize = sizeof(windowClass);
            windowClass.lpfnWndProc = musicOverlayWndProc;
            windowClass.hInstance = GetModuleHandleW(nullptr);
            windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            windowClass.lpszClassName = L"Y4hrwareMusicOverlay";
            registered = RegisterClassExW(&windowClass) != 0 ||
                GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }
        if (!registered) {
            g_musicOverlayVisible.store(false);
            if (errorMessage) *errorMessage = "Could not register the native music overlay window.";
            appendStartupLog("music overlay window class registration failed");
            return false;
        }

        if (g_musicOverlayX == -1 && g_musicOverlayY == -1) {
            HMONITOR monitor = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTONEAREST);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            const Settings settings = currentSettingsSnapshot();
            if (settings.musicOverlayX != -1 && settings.musicOverlayY != -1) {
                g_musicOverlayX = settings.musicOverlayX;
                g_musicOverlayY = settings.musicOverlayY;
            } else if (GetMonitorInfoW(monitor, &info)) {
                const int workWidth = info.rcWork.right - info.rcWork.left;
                const int workHeight = info.rcWork.bottom - info.rcWork.top;
                g_musicOverlayX = info.rcWork.left +
                    std::max(0, (workWidth - g_musicOverlayWidth) / 2);
                g_musicOverlayY = info.rcWork.top +
                    std::max(0, (workHeight - g_musicOverlayHeight) / 2);
            } else {
                g_musicOverlayX = 24;
                g_musicOverlayY = 600;
            }
        }
        const POINT initialPosition = snapOverlayPosition(nullptr,
            g_musicOverlayX, g_musicOverlayY, g_musicOverlayWidth, g_musicOverlayHeight);
        g_musicOverlayX = initialPosition.x;
        g_musicOverlayY = initialPosition.y;
        g_musicOverlayWindow = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            L"Y4hrwareMusicOverlay",
            L"Y4hrware Music",
            WS_POPUP,
            g_musicOverlayX,
            g_musicOverlayY,
            g_musicOverlayWidth,
            g_musicOverlayHeight,
            nullptr,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr);
        if (!g_musicOverlayWindow) {
            g_musicOverlayVisible.store(false);
            if (errorMessage) *errorMessage = "Could not create the native music overlay window.";
            appendStartupLog("music overlay window creation failed");
            return false;
        }
        applyOverlayCaptureProtection(g_musicOverlayWindow);

        try {
            g_musicOverlayWebview = std::make_unique<webview::webview>(false, g_musicOverlayWindow);
            if (auto controllerResult = g_musicOverlayWebview->browser_controller();
                controllerResult.ok()) {
                auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
                ICoreWebView2Controller2* controller2 = nullptr;
                if (controller &&
                    SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&controller2))) &&
                    controller2) {
                    COREWEBVIEW2_COLOR transparent{0, 0, 0, 0};
                    controller2->put_DefaultBackgroundColor(transparent);
                    controller2->Release();
                }
            }
            g_musicOverlayWebview->bind("nativeMusicOverlayReady", [](const std::string&) {
                g_musicOverlayReady.store(true);
                if (g_musicOverlayWindow) PostMessageW(g_musicOverlayWindow, WM_APP + 1, 0, 0);
                return "true";
            });
            g_musicOverlayWebview->bind("nativeStartMusicOverlayDrag", [](const std::string&) {
                if (!g_musicOverlayWindow) return "false";
                ReleaseCapture();
                SendMessageW(g_musicOverlayWindow, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                RECT bounds{};
                if (GetWindowRect(g_musicOverlayWindow, &bounds)) {
                    const POINT snapped = snapOverlayPosition(g_musicOverlayWindow,
                        bounds.left, bounds.top, bounds.right - bounds.left,
                        bounds.bottom - bounds.top);
                    g_musicOverlayX = snapped.x;
                    g_musicOverlayY = snapped.y;
                    SetWindowPos(g_musicOverlayWindow, nullptr,
                        snapped.x, snapped.y, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    const Settings settings = updateCurrentSettings([&](Settings& current) {
                        current.musicOverlayX = snapped.x;
                        current.musicOverlayY = snapped.y;
                    });
                    saveSettings(g_settingsPath, settings);
                }
                return "true";
            });
            g_musicOverlayWebview->bind("nativeMusicOverlayClose", [](const std::string&) {
                setMusicOverlayVisible(false);
                return "true";
            });
            g_musicOverlayWebview->bind("nativeControlMusic", [](const std::string& request) {
                return submitMusicControlRequest(request).dump();
            });
            g_musicOverlayWebview->set_html(
                decodeEmbeddedUi(MUSIC_OVERLAY_HTML_DATA, MUSIC_OVERLAY_HTML_DATA_SIZE));
            SetTimer(g_musicOverlayWindow, 2, 400, nullptr);
        } catch (const std::exception& error) {
            g_musicOverlayVisible.store(false);
            g_musicOverlayReady.store(false);
            g_musicOverlayWebview.reset();
            appendStartupLog(std::string("music overlay WebView initialization failed: ") + error.what());
            if (errorMessage) *errorMessage = std::string("Could not initialize the music overlay: ") + error.what();
            if (IsWindow(g_musicOverlayWindow)) DestroyWindow(g_musicOverlayWindow);
            g_musicOverlayWindow = nullptr;
            return false;
        }
    }

    SetWindowLongPtrW(g_musicOverlayWindow, GWL_EXSTYLE, WS_EX_TOOLWINDOW | WS_EX_TOPMOST);
    SetWindowPos(g_musicOverlayWindow, HWND_TOPMOST,
        g_musicOverlayX, g_musicOverlayY, g_musicOverlayWidth, g_musicOverlayHeight,
        SWP_SHOWWINDOW | SWP_NOACTIVATE);
    if (g_musicOverlayWebview) {
        auto widget = g_musicOverlayWebview->widget();
        if (widget.ok()) {
            SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                g_musicOverlayWidth, g_musicOverlayHeight,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        if (auto controllerResult = g_musicOverlayWebview->browser_controller();
            controllerResult.ok()) {
            auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
            if (controller) {
                RECT bounds{0, 0, g_musicOverlayWidth, g_musicOverlayHeight};
                controller->put_Bounds(bounds);
            }
        }
    }
    ShowWindow(g_musicOverlayWindow, SW_SHOWNOACTIVATE);
    SetTimer(g_musicOverlayWindow, 3, 400, nullptr);
    updateMusicOverlayHtml();
    return true;
}

static nlohmann::json toggleMusicOverlay() {
    const bool visible = !g_musicOverlayVisible.load();
    std::string error;
    if (!setMusicOverlayVisible(visible, &error)) {
        return {{"success", false}, {"error", error}};
    }
    return {{"success", true}, {"visible", g_musicOverlayVisible.load()}, {"lyricsMode", false}};
}

static bool setMusicLyricsOverlayVisible(bool visible, std::string* errorMessage) {
    g_musicLyricsOverlayVisible.store(visible);
    if (!visible) {
        if (g_musicLyricsOverlayWindow && IsWindow(g_musicLyricsOverlayWindow)) {
            KillTimer(g_musicLyricsOverlayWindow, 5);
            ShowWindow(g_musicLyricsOverlayWindow, SW_HIDE);
        }
        if (g_musicLyricsCloseHitWindow && IsWindow(g_musicLyricsCloseHitWindow))
            ShowWindow(g_musicLyricsCloseHitWindow, SW_HIDE);
        return true;
    }

    if (!appProfileHasModule("music")) {
        if (errorMessage) *errorMessage = "Music is not enabled in this app profile.";
        g_musicLyricsOverlayVisible.store(false);
        return false;
    }
    if (!g_musicLyricsOverlayWindow || !IsWindow(g_musicLyricsOverlayWindow)) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW windowClass{};
            windowClass.cbSize = sizeof(windowClass);
            windowClass.lpfnWndProc = musicLyricsOverlayWndProc;
            windowClass.hInstance = GetModuleHandleW(nullptr);
            windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            windowClass.lpszClassName = L"Y4hrwareMusicLyricsOverlay";
            registered = RegisterClassExW(&windowClass) != 0 ||
                GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }
        if (!registered) {
            g_musicLyricsOverlayVisible.store(false);
            if (errorMessage) *errorMessage = "Could not register the native lyrics overlay window.";
            appendStartupLog("music lyrics overlay window class registration failed");
            return false;
        }

        positionMusicLyricsOverlay();
        g_musicLyricsOverlayWindow = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            L"Y4hrwareMusicLyricsOverlay",
            L"Y4hrware Lyrics",
            WS_POPUP,
            g_musicLyricsOverlayX,
            g_musicLyricsOverlayY,
            g_musicLyricsOverlayWidth,
            g_musicLyricsOverlayHeight,
            nullptr,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr);
        if (!g_musicLyricsOverlayWindow) {
            g_musicLyricsOverlayVisible.store(false);
            if (errorMessage) *errorMessage = "Could not create the native lyrics overlay window.";
            appendStartupLog("music lyrics overlay window creation failed");
            return false;
        }
        applyOverlayCaptureProtection(g_musicLyricsOverlayWindow);

        try {
            g_musicLyricsOverlayWebview =
                std::make_unique<webview::webview>(false, g_musicLyricsOverlayWindow);
            if (auto controllerResult = g_musicLyricsOverlayWebview->browser_controller();
                controllerResult.ok()) {
                auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
                ICoreWebView2Controller2* controller2 = nullptr;
                if (controller &&
                    SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&controller2))) &&
                    controller2) {
                    COREWEBVIEW2_COLOR transparent{0, 0, 0, 0};
                    controller2->put_DefaultBackgroundColor(transparent);
                    controller2->Release();
                }
            }
            g_musicLyricsOverlayWebview->bind("nativeMusicOverlayReady", [](const std::string&) {
                g_musicLyricsOverlayReady.store(true);
                if (g_musicLyricsOverlayWindow)
                    PostMessageW(g_musicLyricsOverlayWindow, WM_APP + 2, 0, 0);
                return "true";
            });
            g_musicLyricsOverlayWebview->bind("nativeMusicOverlayClose", [](const std::string&) {
                setMusicLyricsOverlayVisible(false);
                return "true";
            });
            g_musicLyricsOverlayWebview->bind("nativeLyricsCloseButtonBounds", [](const std::string& request) {
                try {
                    auto bounds = nlohmann::json::parse(stripArrayWrapper(request));
                    if (bounds.is_array() && bounds.size() == 1)
                        bounds = bounds.front();
                    if (bounds.is_string())
                        bounds = nlohmann::json::parse(bounds.get<std::string>());
                    if (!bounds.is_object() ||
                        !bounds.contains("left") || !bounds["left"].is_number() ||
                        !bounds.contains("top") || !bounds["top"].is_number() ||
                        !bounds.contains("width") || !bounds["width"].is_number() ||
                        !bounds.contains("height") || !bounds["height"].is_number() ||
                        !bounds.contains("scale") || !bounds["scale"].is_number()) {
                        return nlohmann::json{
                            {"success", false},
                            {"error", "Invalid lyrics close button bounds."}
                        }.dump();
                    }
                    std::string error;
                    if (!positionMusicLyricsCloseHitWindow(
                        bounds["left"].get<double>(),
                        bounds["top"].get<double>(),
                        bounds["width"].get<double>(),
                        bounds["height"].get<double>(),
                        bounds["scale"].get<double>(),
                        &error)) {
                        appendStartupLog("Could not update lyrics close button bounds: " + error);
                        return nlohmann::json{{"success", false}, {"error", error}}.dump();
                    }
                    return nlohmann::json{{"success", true}}.dump();
                } catch (const std::exception& error) {
                    appendStartupLog(std::string("lyrics close button bounds update failed: ") + error.what());
                    return nlohmann::json{
                        {"success", false},
                        {"error", "Could not update the lyrics close button bounds."}
                    }.dump();
                }
            });
            g_musicLyricsOverlayWebview->bind("nativeControlMusic", [](const std::string& request) {
                return submitMusicControlRequest(request).dump();
            });
            g_musicLyricsOverlayWebview->set_html(
                decodeEmbeddedUi(MUSIC_OVERLAY_HTML_DATA, MUSIC_OVERLAY_HTML_DATA_SIZE));
            SetTimer(g_musicLyricsOverlayWindow, 4, 400, nullptr);
        } catch (const std::exception& error) {
            g_musicLyricsOverlayVisible.store(false);
            g_musicLyricsOverlayReady.store(false);
            g_musicLyricsOverlayWebview.reset();
            appendStartupLog(std::string("music lyrics overlay WebView initialization failed: ") + error.what());
            if (errorMessage) *errorMessage =
                std::string("Could not initialize the lyrics overlay: ") + error.what();
            if (IsWindow(g_musicLyricsOverlayWindow)) DestroyWindow(g_musicLyricsOverlayWindow);
            g_musicLyricsOverlayWindow = nullptr;
            return false;
        }
    }

    if (!ensureMusicLyricsCloseHitWindow(errorMessage)) {
        g_musicLyricsOverlayVisible.store(false);
        return false;
    }
    if (!positionMusicLyricsCloseHitWindowDefault(errorMessage)) {
        g_musicLyricsOverlayVisible.store(false);
        ShowWindow(g_musicLyricsOverlayWindow, SW_HIDE);
        return false;
    }

    const LONG_PTR extendedStyle = GetWindowLongPtrW(g_musicLyricsOverlayWindow, GWL_EXSTYLE) |
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    SetWindowLongPtrW(g_musicLyricsOverlayWindow, GWL_EXSTYLE, extendedStyle);
    if (!SetLayeredWindowAttributes(g_musicLyricsOverlayWindow, 0, 255, LWA_ALPHA)) {
        g_musicLyricsOverlayVisible.store(false);
        ShowWindow(g_musicLyricsOverlayWindow, SW_HIDE);
        ShowWindow(g_musicLyricsCloseHitWindow, SW_HIDE);
        if (errorMessage) *errorMessage = "Could not enable click-through for the lyrics overlay.";
        appendStartupLog("music lyrics overlay click-through initialization failed");
        return false;
    }
    SetWindowPos(g_musicLyricsOverlayWindow, HWND_TOPMOST,
        g_musicLyricsOverlayX, g_musicLyricsOverlayY,
        g_musicLyricsOverlayWidth, g_musicLyricsOverlayHeight,
        SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (g_musicLyricsOverlayWebview) {
        auto widget = g_musicLyricsOverlayWebview->widget();
        if (widget.ok()) {
            SetWindowPos(static_cast<HWND>(widget.value()), nullptr, 0, 0,
                g_musicLyricsOverlayWidth, g_musicLyricsOverlayHeight,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        if (auto controllerResult = g_musicLyricsOverlayWebview->browser_controller();
            controllerResult.ok()) {
            auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
            if (controller) {
                RECT bounds{0, 0, g_musicLyricsOverlayWidth, g_musicLyricsOverlayHeight};
                controller->put_Bounds(bounds);
            }
        }
    }
    ShowWindow(g_musicLyricsOverlayWindow, SW_SHOWNOACTIVATE);
    if (!positionMusicLyricsCloseHitWindowDefault(errorMessage)) {
        g_musicLyricsOverlayVisible.store(false);
        ShowWindow(g_musicLyricsOverlayWindow, SW_HIDE);
        ShowWindow(g_musicLyricsCloseHitWindow, SW_HIDE);
        return false;
    }
    SetTimer(g_musicLyricsOverlayWindow, 5, 400, nullptr);
    updateMusicLyricsOverlayHtml();
    return true;
}

static nlohmann::json toggleMusicLyricsOverlay() {
    const bool visible = !g_musicLyricsOverlayVisible.load();
    std::string error;
    if (!setMusicLyricsOverlayVisible(visible, &error)) {
        return {{"success", false}, {"error", error}};
    }
    return {{"success", true}, {"visible", g_musicLyricsOverlayVisible.load()},
        {"lyricsMode", g_musicLyricsOverlayVisible.load()}};
}

static bool applyLiveDesktopBackdrop(HWND hwnd, std::string& error) {
    if (!IsWindow(hwnd)) {
        error = "The main window handle is unavailable.";
        return false;
    }

    const BOOL useDarkMode = TRUE;
    const HRESULT darkModeResult = DwmSetWindowAttribute(
        hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDarkMode, sizeof(useDarkMode));
    if (FAILED(darkModeResult)) {
        appendStartupLog("startup: DWM dark backdrop mode unavailable (HRESULT " +
            std::to_string(static_cast<unsigned long>(darkModeResult)) + ").");
    }

    wchar_t disableBackdropValue[2]{};
    const bool disableBackdrop =
        GetEnvironmentVariableW(L"Y4H_DISABLE_SYSTEM_BACKDROP",
            disableBackdropValue, static_cast<DWORD>(std::size(disableBackdropValue))) == 1 &&
        disableBackdropValue[0] == L'1';
    if (disableBackdrop) {
        appendStartupLog("startup: diagnostic mode disables the DWM system backdrop");
    }

    const DWM_SYSTEMBACKDROP_TYPE backdropType =
        disableBackdrop ? DWMSBT_NONE : DWMSBT_TRANSIENTWINDOW;
    const HRESULT backdropResult = DwmSetWindowAttribute(
        hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));
    if (FAILED(backdropResult)) {
        error = "DWM could not enable the live acrylic backdrop (HRESULT " +
            std::to_string(static_cast<unsigned long>(backdropResult)) + ").";
        return false;
    }
    if (!disableBackdrop) {
        const MARGINS noGlassMargins{};
        const HRESULT resetResult = DwmExtendFrameIntoClientArea(hwnd, &noGlassMargins);
        if (FAILED(resetResult)) {
            error = "DWM could not reset the previous client frame extension (HRESULT " +
                std::to_string(static_cast<unsigned long>(resetResult)) + ").";
            return false;
        }
        const HRESULT resetFlushResult = DwmFlush();
        if (FAILED(resetFlushResult)) {
            error = "DWM could not flush the reset client frame extension (HRESULT " +
                std::to_string(static_cast<unsigned long>(resetFlushResult)) + ").";
            return false;
        }
        const MARGINS glassMargins{-1, -1, -1, -1};
        const HRESULT glassResult = DwmExtendFrameIntoClientArea(hwnd, &glassMargins);
        if (FAILED(glassResult)) {
            error = "DWM could not extend the live backdrop through the client area (HRESULT " +
                std::to_string(static_cast<unsigned long>(glassResult)) + ").";
            return false;
        }
    }
    return true;
}

static void synchronizePrimaryWebViewBounds(webview::webview& view, HWND hwnd) {
    RECT client{};
    if (!GetClientRect(hwnd, &client)) {
        appendStartupLog("startup: could not read the main window client bounds (error " +
            std::to_string(GetLastError()) + ").");
        return;
    }

    const auto widgetResult = view.widget();
    if (!widgetResult.ok()) {
        appendStartupLog("startup: the primary WebView2 child window is unavailable.");
        return;
    }

    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    HWND widget = static_cast<HWND>(widgetResult.value());
    if (!SetWindowPos(widget, nullptr, client.left, client.top, width, height,
            SWP_NOZORDER | SWP_NOACTIVATE)) {
        appendStartupLog("startup: could not resize the primary WebView2 child window (error " +
            std::to_string(GetLastError()) + ").");
        return;
    }

    const auto controllerResult = view.browser_controller();
    if (!controllerResult.ok()) {
        appendStartupLog("startup: the primary WebView2 controller is unavailable for bounds synchronization.");
        return;
    }
    auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
    const RECT bounds{0, 0, width, height};
    const HRESULT boundsResult = controller->put_Bounds(bounds);
    if (FAILED(boundsResult)) {
        appendStartupLog("startup: could not synchronize WebView2 bounds (HRESULT " +
            std::to_string(static_cast<unsigned long>(boundsResult)) + ").");
        return;
    }

    RECT windowRect{};
    RECT widgetRect{};
    GetWindowRect(hwnd, &windowRect);
    GetWindowRect(widget, &widgetRect);
    POINT widgetOrigin{widgetRect.left, widgetRect.top};
    ScreenToClient(hwnd, &widgetOrigin);
    appendStartupLog("startup: borderless geometry dpi=" +
        std::to_string(GetDpiForWindow(hwnd)) + " window=" +
        std::to_string(windowRect.right - windowRect.left) + "x" +
        std::to_string(windowRect.bottom - windowRect.top) + " client=" +
        std::to_string(width) + "x" + std::to_string(height) + " webview=" +
        std::to_string(widgetRect.right - widgetRect.left) + "x" +
        std::to_string(widgetRect.bottom - widgetRect.top) + " at=" +
        std::to_string(widgetOrigin.x) + "," + std::to_string(widgetOrigin.y));
}

static LRESULT CALLBACK macroKeyboardHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        const DWORD vk = kb->vkCode;
        const bool injected = ((kb->flags & LLKHF_INJECTED) != 0) || ((kb->flags & LLKHF_LOWER_IL_INJECTED) != 0);
        if (!injected) {
            const bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
            const bool isUp = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
            if ((isDown || isUp) && vk < g_physicalKeyState.size())
                g_physicalKeyState[vk].store(isDown ? 2 : 1, std::memory_order_relaxed);
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

static void installMacroKeyboardHook() {
    if (g_macroKeyboardHook) return;
    SetLastError(ERROR_SUCCESS);
    g_macroKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, macroKeyboardHookProc, GetModuleHandleW(nullptr), 0);
    if (!g_macroKeyboardHook) {
        appendStartupLog("macro engine: keyboard hook unavailable; using GetAsyncKeyState fallback (error " +
            std::to_string(GetLastError()) + ").");
    }
}

static void uninstallMacroKeyboardHook() {
    if (g_macroKeyboardHook) {
        UnhookWindowsHookEx(g_macroKeyboardHook);
        g_macroKeyboardHook = nullptr;
    }
}

static bool isTriggerPressed(int triggerKey) {
    switch (triggerKey) {
        case 1: return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        case 2: return (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        case 4: return (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
        case 5: return (GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0;
        case 6: return (GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0;
        default: {
            if (triggerKey >= 0 && triggerKey < static_cast<int>(g_physicalKeyState.size())) {
                const unsigned char state = g_physicalKeyState[triggerKey].load(std::memory_order_relaxed);
                if (state != 0) return state == 2;
            }
            return (GetAsyncKeyState(triggerKey) & 0x8000) != 0;
        }
    }
}

bool loadMacroHotkeys(std::string* error = nullptr) {
    appendStartupLog("loadMacroHotkeys: entry");
    std::unique_lock<std::mutex> lock(g_macroHotkeys_mutex);
    g_macroHotkeys.clear();
    clearMacroRuntimeStates();
    bool loadSucceeded = true;
    if (error) error->clear();
    try {
        g_ownerMacroOverrides = parseOwnerMacroOverrides(g_current.ownerMacroOverridesJson);
    } catch (const std::exception& exception) {
        g_ownerMacroOverrides.clear();
        loadSucceeded = false;
        if (error) *error = exception.what();
        appendStartupLog(std::string("loadMacroHotkeys: owner overrides could not be parsed: ") + exception.what());
    }
    appendStartupLog("loadMacroHotkeys: parsed owner overrides from settings");

    auto insertMacro = [&](const std::string& name, const std::string& command, int trigger_key, bool enabled,
                           const std::string& execution_mode, const std::string& base_layout,
                           const std::string& user_layout, bool ownerMacro) {
        if (ownerMacro && !hasOwnerNativeLicense()) return;
        if (!enabled || trigger_key <= 0) return;
        if (const auto validationError = validateMacroCommandText(command)) {
            appendStartupLog("loadMacroHotkeys: skipped invalid macro '" + name + "': " + *validationError);
            return;
        }
        if (g_macroHotkeys.find(trigger_key) != g_macroHotkeys.end()) {
            appendStartupLog("loadMacroHotkeys: duplicate trigger " + std::to_string(trigger_key) +
                " for macro '" + name + "'; keeping the first registered macro");
            return;
        }
        g_macroHotkeys.emplace(trigger_key,
            MacroHotkey{name, command, trigger_key, execution_mode, base_layout, user_layout, ownerMacro});
        g_macroThreadFlags[trigger_key] = false;
    };

    try {
        appendStartupLog("loadMacroHotkeys: entering try");
        auto macrosPath = fs::path(macrosDir());
        appendStartupLog(std::string("loadMacroHotkeys: macrosDir=") + macrosPath.string());
        if (fs::exists(macrosPath)) {
            std::error_code ec;
            std::set<std::string> loadedMacroStems;
            std::vector<fs::directory_entry> macroEntries;
            for (const auto& entry : fs::directory_iterator(macrosPath, ec)) macroEntries.push_back(entry);
            std::sort(macroEntries.begin(), macroEntries.end(), [](const auto& left, const auto& right) {
                return left.path().filename().generic_string() < right.path().filename().generic_string();
            });
            for (const auto& entry : macroEntries) {
                appendStartupLog(std::string("loadMacroHotkeys: iterating file=") + entry.path().string());
                const auto extension = entry.path().extension();
                if (extension != ".y4hr" && extension != ".json") continue;
                if (extension == ".json" && hasValidY4hrMacro(entry.path())) continue;
                std::string content;
                if (!readMacroDocument(entry.path(), content, true)) continue;
                if (!loadedMacroStems.insert(entry.path().stem().string()).second) continue;

                int trigger_key = 0;
                bool enabled = false;
                std::string name, command, execution_mode = "once", base_layout, user_layout;

                    if (jsonExtractString(content, "name", name) &&
                        jsonExtractString(content, "command", command) &&
                        jsonExtractInt(content, "trigger_key", trigger_key) &&
                        jsonExtractBool(content, "enabled", enabled)) {
                        appendStartupLog(std::string("loadMacroHotkeys: loaded macro='") + name + "' trigger=" + std::to_string(trigger_key));
                    jsonExtractString(content, "execution_mode", execution_mode);
                    jsonExtractString(content, "base_layout", base_layout);
                    if (base_layout.empty()) base_layout = "qwerty";
                    user_layout = g_current.keyboardLayout;
                    insertMacro(name, command, trigger_key, enabled, execution_mode, base_layout, user_layout, false);
                }
            }

            // Also load owner macros stored in settings.json (DB sync populates this cache)
            try {
                if (!g_current.ownerMacroCommandsJson.empty()) {
                    appendStartupLog("loadMacroHotkeys: checking ownerMacroCommandsJson in settings");
                    nlohmann::json obj = nlohmann::json::parse(g_current.ownerMacroCommandsJson);
                    for (auto it = obj.begin(); it != obj.end(); ++it) {
                        std::string name = it.key();
                        std::string command;
                        try { command = it.value().get<std::string>(); } catch (...) { continue; }
                        int trigger_key = 0;
                        bool enabled = false;
                        std::string execution_mode = "once";
                        std::string base_layout = "qwerty";
                        std::string user_layout = g_current.keyboardLayout;
                        auto oit = g_ownerMacroOverrides.find(name);
                        if (oit != g_ownerMacroOverrides.end()) {
                            if (oit->second.trigger_key > 0) trigger_key = oit->second.trigger_key;
                            enabled = oit->second.enabled;
                            if (!oit->second.keyboard_layout.empty()) user_layout = oit->second.keyboard_layout;
                        }
                        if (!command.empty()) {
                            appendStartupLog(std::string("loadMacroHotkeys: loaded ownerMacroCommandsJson macro='") + name + "' trigger=" + std::to_string(trigger_key));
                            insertMacro(name, command, trigger_key, enabled, execution_mode, base_layout, user_layout, true);
                        }
                    }
                }
            } catch (const std::exception& e) {
                appendStartupLog(std::string("loadMacroHotkeys: ownerMacroCommandsJson parse error: ") + e.what());
            } catch (...) {
                appendStartupLog("loadMacroHotkeys: unknown exception parsing ownerMacroCommandsJson");
            }
        }

        auto ownerMacrosPath = fs::path(ownerMacrosDir());
        appendStartupLog(std::string("loadMacroHotkeys: ownerMacrosDir=") + ownerMacrosPath.string());
        if (fs::exists(ownerMacrosPath)) {
            std::error_code ec;
            for (const auto& entry : fs::directory_iterator(ownerMacrosPath, ec)) {
            appendStartupLog(std::string("loadMacroHotkeys: iter owner file=") + entry.path().string());
                if (entry.path().extension() != ".json") continue;
                std::ifstream in(entry.path(), std::ios::binary);
                std::stringstream buffer;
                buffer << in.rdbuf();
                std::string content = buffer.str();

                int trigger_key = 0;
                bool enabled = false;
                std::string name, command, execution_mode = "once", base_layout = "qwerty", user_layout;

                if (jsonExtractString(content, "name", name) &&
                    jsonExtractString(content, "command", command)) {
                    appendStartupLog(std::string("loadMacroHotkeys: loaded owner macro='") + name + "'");

                    auto it = g_ownerMacroOverrides.find(name);
                    if (it != g_ownerMacroOverrides.end()) {
                        if (it->second.trigger_key > 0) trigger_key = it->second.trigger_key;
                        enabled = it->second.enabled;
                        if (!it->second.keyboard_layout.empty()) user_layout = it->second.keyboard_layout;
                    }
                    if (user_layout.empty()) user_layout = g_current.keyboardLayout;
                    insertMacro(name, command, trigger_key, enabled, execution_mode, base_layout, user_layout, true);
                }
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "Error loading macro hotkeys: " << e.what() << std::endl;
        loadSucceeded = false;
        if (error) *error = e.what();
    } catch (...) {
        std::cerr << "Error loading macro hotkeys: unknown exception" << std::endl;
        loadSucceeded = false;
        if (error) *error = "Unknown error while loading macro hotkeys.";
    }

    appendStartupLog("loadMacroHotkeys: after try-catch");
    appendStartupLog("loadMacroHotkeys: before checking overlay visibility");
    lock.unlock();
    if (g_macroOverlayVisible.load()) {
        appendStartupLog("loadMacroHotkeys: calling updateMacroOverlayWindow");
        updateMacroOverlayWindow();
        appendStartupLog("loadMacroHotkeys: returned from updateMacroOverlayWindow");
    }
    appendStartupLog("loadMacroHotkeys: exit");
    return loadSucceeded;
}

void macroHotkeysThreadFunc() {
    struct ThreadStateReset {
        ~ThreadStateReset() {
            g_macroHotkeysThreadReady.store(false);
            g_macroHotkeysThreadRunning.store(false);
        }
    } resetThreadState;
    g_macroHotkeysThreadReady.store(true);
    appendStartupLog("macro engine: hotkey worker ready");

    std::unordered_map<int, bool> prevState;
    std::vector<MacroHotkey> macrosSnapshot;
    std::vector<MacroHotkey> unfocusedMacros;
    std::string disabledModules;

    while (g_macroHotkeysThreadRunning) {
        currentDisabledModulesSnapshot(disabledModules);
        const bool macrosDisabled = isModuleDisabled(disabledModules, "macro") ||
            isModuleDisabled(disabledModules, "macrotech") || isModuleDisabled(disabledModules, "macros");
        const bool techDisabled = isModuleDisabled(disabledModules, "macro") ||
            isModuleDisabled(disabledModules, "macrotech") || isModuleDisabled(disabledModules, "tech");
        if (!hasNativeLicense() || (macrosDisabled && techDisabled) ||
            !g_macroSystemEnabled.load()) {
            prevState.clear();
            clearMacroRuntimeStates();
            for (auto& flag : g_macroThreadFlags) flag.store(false);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (!isRobloxForegroundWindow()) {
            size_t index = 0;
            {
                std::lock_guard<std::mutex> lock(g_macroHotkeys_mutex);
                if (unfocusedMacros.capacity() < g_macroHotkeys.size())
                    unfocusedMacros.reserve(g_macroHotkeys.size());
                for (const auto& [_, macro] : g_macroHotkeys) {
                    if (index == unfocusedMacros.size()) unfocusedMacros.emplace_back();
                    unfocusedMacros[index++] = macro;
                }
            }
            unfocusedMacros.resize(index);
            for (const auto& macro : unfocusedMacros)
                prevState[macro.trigger_key] = isTriggerPressed(macro.trigger_key);
            clearMacroRuntimeStates();
            for (auto& flag : g_macroThreadFlags) flag.store(false);
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }
        size_t index = 0;
        {
            std::lock_guard<std::mutex> lock(g_macroHotkeys_mutex);
            if (macrosSnapshot.capacity() < g_macroHotkeys.size())
                macrosSnapshot.reserve(g_macroHotkeys.size());
            for (const auto& [keyCode, macro] : g_macroHotkeys) {
                (void)keyCode;
                if (index == macrosSnapshot.size()) macrosSnapshot.emplace_back();
                macrosSnapshot[index++] = macro;
            }
        }
        macrosSnapshot.resize(index);
        if (prevState.bucket_count() < macrosSnapshot.size())
            prevState.reserve(macrosSnapshot.size());

        for (const auto& macro : macrosSnapshot) {
            if (macro.owner_macro && !hasOwnerNativeLicense()) continue;
            if ((macro.owner_macro && techDisabled) || (!macro.owner_macro && macrosDisabled)) continue;
            const int keyCode = macro.trigger_key;
            const bool isPressed = isTriggerPressed(keyCode);
            const bool wasPressed = prevState[keyCode];

            if (macro.execution_mode == "once") {
                if (isPressed && !wasPressed) {
                    setMacroRuntimeState(keyCode, true, true);
                    makeGuardedThread("macro execution", [cmd = macro.command, baseLayout = macro.base_layout, userLayout = macro.user_layout,
                                 keyCode, ownerMacro = macro.owner_macro]() {
                        if (hasNativeLicense()) g_usageMacrosRun.fetch_add(1);
                        runMacroSequence(cmd, baseLayout, userLayout, ownerMacro);
                        setMacroRuntimeState(keyCode, false, false);
                    }).detach();
                } else if (!isPressed && wasPressed) {
                    setMacroRuntimeState(keyCode, false, false);
                }
            } else if (macro.execution_mode == "hold") {
                if (isPressed && !wasPressed) {
                    g_macroThreadFlags[keyCode].store(true);
                    setMacroRuntimeState(keyCode, true, true);
                    std::string cmd = macro.command;
                    makeGuardedThread("held macro execution", [cmd, keyCode, baseLayout = macro.base_layout, userLayout = macro.user_layout,
                                 ownerMacro = macro.owner_macro]() {
                        if (hasNativeLicense()) g_usageMacrosRun.fetch_add(1);
                        while (g_macroThreadFlags[keyCode].load() && g_macroSystemEnabled.load() &&
                               (!ownerMacro || hasOwnerNativeLicense())) {
                            runMacroSequence(cmd, baseLayout, userLayout, ownerMacro);
                            std::this_thread::sleep_for(kMacroRepeatDelay);
                        }
                        setMacroRuntimeState(keyCode, false, false);
                    }).detach();
                } else if (!isPressed && wasPressed) {
                    g_macroThreadFlags[keyCode].store(false);
                    setMacroRuntimeState(keyCode, false, false);
                }
            } else if (macro.execution_mode == "loop") {
                if (isPressed && !wasPressed) {
                    const bool shouldStart = !g_macroThreadFlags[keyCode].load();
                    g_macroThreadFlags[keyCode].store(shouldStart);
                    if (shouldStart) {
                        setMacroRuntimeState(keyCode, true, true);
                        std::string cmd = macro.command;
                        makeGuardedThread("looping macro execution", [cmd, keyCode, baseLayout = macro.base_layout, userLayout = macro.user_layout,
                                     ownerMacro = macro.owner_macro]() {
                            if (hasNativeLicense()) g_usageMacrosRun.fetch_add(1);
                            runMacroSequence(cmd, baseLayout, userLayout, ownerMacro);
                            while (g_macroThreadFlags[keyCode].load() && g_macroSystemEnabled.load() &&
                                   (!ownerMacro || hasOwnerNativeLicense())) {
                                runMacroSequence(cmd, baseLayout, userLayout, ownerMacro);
                                std::this_thread::sleep_for(kMacroRepeatDelay);
                            }
                            setMacroRuntimeState(keyCode, false, false);
                        }).detach();
                    } else {
                        setMacroRuntimeState(keyCode, false, false);
                    }
                }
            }

            prevState[keyCode] = isPressed;
        }

        std::this_thread::sleep_for(kMacroPollInterval);
    }
    for (auto& flag : g_macroThreadFlags) flag.store(false);
    clearMacroRuntimeStates();
}

static bool ensureMacroHotkeysEngine(std::thread& worker, std::string& error) {
    if (!appProfileHasModule("macro") && !appProfileHasModule("tech")) {
        error = "This app profile does not include the macro engine.";
        return false;
    }
    if (!moduleProcessLockAvailable("macro-hotkeys")) {
        const auto conflict = g_moduleLockConflicts.find("macro-hotkeys");
        error = conflict == g_moduleLockConflicts.end()
            ? "The macro engine is active in another Y4hrware process."
            : conflict->second;
        return false;
    }

    if (!g_macroHotkeysThreadRunning.load()) {
        if (worker.joinable()) worker.join();
        installMacroKeyboardHook();
        if (!loadMacroHotkeys(&error)) return false;
        g_macroHotkeysThreadRunning.store(true);
        try {
            worker = makeGuardedThread("macro hotkey worker", macroHotkeysThreadFunc);
        } catch (const std::exception& exception) {
            g_macroHotkeysThreadRunning.store(false);
            error = std::string("Could not start the macro hotkey worker: ") + exception.what();
            return false;
        }
    } else {
        if (!loadMacroHotkeys(&error)) return false;
    }
    return true;
}

static nlohmann::json macroHotkeysStartupStatus() {
    size_t hotkeyCount = 0;
    {
        std::lock_guard<std::mutex> lock(g_macroHotkeys_mutex);
        hotkeyCount = g_macroHotkeys.size();
    }
    const bool overlayEnabled = g_macroOverlayVisible.load();
    const bool overlayReady = !overlayEnabled ||
        (g_macroOverlayWindow && IsWindow(g_macroOverlayWindow) && g_macroOverlayReady.load());
    const auto conflict = g_moduleLockConflicts.find("macro-hotkeys");
    return {
        {"success", true},
        {"moduleLockAvailable", moduleProcessLockAvailable("macro-hotkeys")},
        {"moduleLockError", conflict == g_moduleLockConflicts.end() ? "" : conflict->second},
        {"engineRunning", g_macroHotkeysThreadRunning.load()},
        {"engineReady", g_macroHotkeysThreadReady.load()},
        {"systemEnabled", g_macroSystemEnabled.load()},
        {"licensed", hasNativeLicense()},
        {"hotkeyCount", hotkeyCount},
        {"overlayEnabled", overlayEnabled},
        {"overlayReady", overlayReady},
        {"keyboardHookInstalled", g_macroKeyboardHook != nullptr}
    };
}
#endif

static bool sendInputKey(WORD vk, bool down, bool extended) {
    if (!isRobloxForegroundWindow()) return false;
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    if (extended) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    return SendInput(1, &input, sizeof(input)) == 1;
}

static bool sendInputKeyTap(WORD vk, bool extended = false) {
    if (!isRobloxForegroundWindow()) return false;
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = vk;
    inputs[0].ki.dwFlags = extended ? KEYEVENTF_EXTENDEDKEY : 0;
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags |= KEYEVENTF_KEYUP;
    return SendInput(2, inputs, sizeof(INPUT)) == 2;
}

static bool sendInputKeyScancode(WORD vk, bool down, bool extended = false) {
    if (!isRobloxForegroundWindow()) return false;
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    // Map virtual-key to scan code
    UINT sc = MapVirtualKeyA(vk, MAPVK_VK_TO_VSC);
    input.ki.wScan = static_cast<WORD>(sc);
    input.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    if (extended) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    return SendInput(1, &input, sizeof(input)) == 1;
}

static bool sendInputKeyScancodeTap(WORD vk, bool extended = false) {
    if (!isRobloxForegroundWindow()) return false;
    const WORD scan = static_cast<WORD>(MapVirtualKeyA(vk, MAPVK_VK_TO_VSC));
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wScan = scan;
    inputs[0].ki.dwFlags = KEYEVENTF_SCANCODE |
        (extended ? KEYEVENTF_EXTENDEDKEY : 0);
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags |= KEYEVENTF_KEYUP;
    return SendInput(2, inputs, sizeof(INPUT)) == 2;
}

static bool sendInputMouse(DWORD flags, DWORD mouseData = 0) {
    INPUT input = {};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = flags;
    input.mi.mouseData = mouseData;
    return SendInput(1, &input, sizeof(input)) == 1;
}

static void moveMouseRelative(int deltaX, int deltaY, int durationMs) {
    durationMs = std::clamp(durationMs, 0, 10000);
    const int steps = durationMs > 0 ? std::clamp(durationMs / 5, 1, 240) : 1;
    int sentX = 0, sentY = 0;
    for (int step = 1; step <= steps; ++step) {
        if (!isRobloxForegroundWindow()) return;
        const int targetX = static_cast<int>(std::lround(static_cast<double>(deltaX) * step / steps));
        const int targetY = static_cast<int>(std::lround(static_cast<double>(deltaY) * step / steps));
        INPUT input = {};
        input.type = INPUT_MOUSE;
        input.mi.dx = targetX - sentX;
        input.mi.dy = targetY - sentY;
        input.mi.dwFlags = MOUSEEVENTF_MOVE;
        SendInput(1, &input, sizeof(input));
        sentX = targetX;
        sentY = targetY;
        if (durationMs > 0 && step < steps) Sleep(static_cast<DWORD>(std::max(1, durationMs / steps)));
    }
}

static std::string normalizeMacroToken(const std::string& token) {
    std::string normalized = toUpperAscii(trimAscii(token));
    normalized.erase(std::remove_if(normalized.begin(), normalized.end(), [](unsigned char c) {
        return !std::isalnum(c);
    }), normalized.end());
    return normalized;
}

static const std::unordered_map<std::string, WORD>& macroKeyMap() {
    static const std::unordered_map<std::string, WORD> keyMap = {
        {"ENTER", VK_RETURN}, {"RETURN", VK_RETURN}, {"TAB", VK_TAB},
        {"ESC", VK_ESCAPE}, {"ESCAPE", VK_ESCAPE}, {"BACKSPACE", VK_BACK},
        {"SPACE", VK_SPACE}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT},
        {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"HOME", VK_HOME}, {"END", VK_END},
        {"PGUP", VK_PRIOR}, {"PAGEUP", VK_PRIOR}, {"PGDN", VK_NEXT}, {"PAGEDOWN", VK_NEXT},
        {"INSERT", VK_INSERT}, {"DEL", VK_DELETE}, {"DELETE", VK_DELETE},
        {"PAUSE", VK_PAUSE}, {"CAPSLOCK", VK_CAPITAL}, {"NUMLOCK", VK_NUMLOCK},
        {"SCROLLLOCK", VK_SCROLL}, {"LSHIFT", VK_LSHIFT}, {"RSHIFT", VK_RSHIFT},
        {"LCTRL", VK_LCONTROL}, {"RCTRL", VK_RCONTROL}, {"CTRL", VK_CONTROL},
        {"LCONTROL", VK_LCONTROL}, {"RCONTROL", VK_RCONTROL}, {"LALT", VK_LMENU},
        {"RALT", VK_RMENU}, {"ALT", VK_MENU},
        {"PRINTSCREEN", VK_SNAPSHOT}, {"PRTSC", VK_SNAPSHOT}, {"APPS", VK_APPS},
        {"SPACEBAR", VK_SPACE},
        {"NUMPAD0", VK_NUMPAD0}, {"NUMPAD1", VK_NUMPAD1}, {"NUMPAD2", VK_NUMPAD2},
        {"NUMPAD3", VK_NUMPAD3}, {"NUMPAD4", VK_NUMPAD4}, {"NUMPAD5", VK_NUMPAD5},
        {"NUMPAD6", VK_NUMPAD6}, {"NUMPAD7", VK_NUMPAD7}, {"NUMPAD8", VK_NUMPAD8},
        {"NUMPAD9", VK_NUMPAD9}, {"MULTIPLY", VK_MULTIPLY}, {"ADD", VK_ADD},
        {"SUBTRACT", VK_SUBTRACT}, {"DECIMAL", VK_DECIMAL}, {"DIVIDE", VK_DIVIDE},
        {"PLUS", VK_OEM_PLUS}, {"MINUS", VK_OEM_MINUS}, {"COMMA", VK_OEM_COMMA},
        {"PERIOD", VK_OEM_PERIOD}, {"SEMICOLON", VK_OEM_1}, {"QUOTE", VK_OEM_7},
        {"SLASH", VK_OEM_2}, {"BACKSLASH", VK_OEM_5}, {"LBRACKET", VK_OEM_4},
        {"RBRACKET", VK_OEM_6}
    };
    return keyMap;
}

static bool isSupportedMacroKeyToken(const std::string& rawToken) {
    const std::string token = normalizeMacroToken(rawToken);
    if (token.empty()) return false;
    if (token.size() == 1 && std::isalnum(static_cast<unsigned char>(token[0]))) return true;
    if (macroKeyMap().find(token) != macroKeyMap().end()) return true;
    static const std::unordered_set<std::string> mouseButtons = {
        "LMB", "LEFTCLICK", "LEFT", "MOUSE1", "MOUSELEFT",
        "RMB", "RIGHTCLICK", "RIGHT", "MOUSE2", "MOUSERIGHT",
        "MMB", "MIDDLECLICK", "MIDDLE", "MOUSE3",
        "MOUSE4", "XBUTTON1", "MOUSE5", "XBUTTON2",
        "WHEELUP", "MOUSEWHEELUP", "WHEELDOWN", "MOUSEWHEELDOWN",
        "WHEELLEFT", "MOUSEWHEELLEFT", "WHEELRIGHT", "MOUSEWHEELRIGHT"
    };
    if (mouseButtons.find(token) != mouseButtons.end()) return true;
    if (token.size() < 2 || token.size() > 3 || token[0] != 'F' ||
        !std::all_of(token.begin() + 1, token.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return false;
    const int functionKey = std::stoi(token.substr(1));
    return functionKey >= 1 && functionKey <= 24;
}

static bool sendMouseButton(const std::string& token, int holdMs = 0, int keyMethod = 0) {
    std::string normalized = normalizeMacroToken(token);
    const auto sendButtonClick = [holdMs](DWORD downFlags, DWORD upFlags, DWORD mouseData) {
        sendInputMouse(downFlags, mouseData);
        if (holdMs > 0) Sleep(static_cast<DWORD>(holdMs));
        sendInputMouse(upFlags, mouseData);
    };
    const auto sendButton = [keyMethod, &sendButtonClick](DWORD downFlags, DWORD upFlags, DWORD mouseData) {
        if (keyMethod == 1) sendInputMouse(downFlags, mouseData);
        else if (keyMethod == 2) sendInputMouse(upFlags, mouseData);
        else sendButtonClick(downFlags, upFlags, mouseData);
    };
    if (normalized == "LMB" || normalized == "LEFTCLICK" || normalized == "LEFT" || normalized == "MOUSE1" || normalized == "MOUSELEFT") {
        sendButton(MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, 0);
        return true;
    }
    if (normalized == "RMB" || normalized == "RIGHTCLICK" || normalized == "RIGHT" || normalized == "MOUSE2" || normalized == "MOUSERIGHT") {
        sendButton(MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, 0);
        return true;
    }
    if (normalized == "MMB" || normalized == "MIDDLECLICK" || normalized == "MIDDLE" || normalized == "MOUSE3") {
        sendButton(MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0);
        return true;
    }
    if (normalized == "MOUSE4" || normalized == "XBUTTON1") {
        sendButton(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1);
        return true;
    }
    if (normalized == "MOUSE5" || normalized == "XBUTTON2") {
        sendButton(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2);
        return true;
    }
    if (normalized == "WHEELUP" || normalized == "MOUSEWHEELUP") {
        if (keyMethod != 0) return false;
        sendInputMouse(MOUSEEVENTF_WHEEL, 120);
        return true;
    }
    if (normalized == "WHEELDOWN" || normalized == "MOUSEWHEELDOWN") {
        if (keyMethod != 0) return false;
        sendInputMouse(MOUSEEVENTF_WHEEL, static_cast<DWORD>(-120));
        return true;
    }
    if (normalized == "WHEELLEFT" || normalized == "MOUSEWHEELLEFT") {
        if (keyMethod != 0) return false;
        sendInputMouse(MOUSEEVENTF_HWHEEL, static_cast<DWORD>(-120));
        return true;
    }
    if (normalized == "WHEELRIGHT" || normalized == "MOUSEWHEELRIGHT") {
        if (keyMethod != 0) return false;
        sendInputMouse(MOUSEEVENTF_HWHEEL, 120);
        return true;
    }
    return false;
}

static std::string getTriggerKeyLabel(int triggerKey) {
    switch (triggerKey) {
        case VK_LBUTTON: return "LMB";
        case VK_RBUTTON: return "RMB";
        case VK_MBUTTON: return "MMB";
        case VK_XBUTTON1: return "X1";
        case VK_XBUTTON2: return "X2";
        case VK_BACK: return "Backspace";
        case VK_TAB: return "Tab";
        case VK_RETURN: return "Enter";
        case VK_ESCAPE: return "Esc";
        case VK_SPACE: return "Space";
        case VK_SHIFT: return "Shift";
        case VK_CONTROL: return "Ctrl";
        case VK_MENU: return "Alt";
        case VK_CAPITAL: return "Caps Lock";
        case VK_NUMLOCK: return "Num Lock";
        case VK_SCROLL: return "Scroll Lock";
        case VK_PRIOR: return "Page Up";
        case VK_NEXT: return "Page Down";
        case VK_END: return "End";
        case VK_HOME: return "Home";
        case VK_LEFT: return "Left";
        case VK_UP: return "Up";
        case VK_RIGHT: return "Right";
        case VK_DOWN: return "Down";
        case VK_INSERT: return "Insert";
        case VK_DELETE: return "Delete";
        case VK_SNAPSHOT: return "Print Screen";
        case VK_PAUSE: return "Pause";
        case VK_APPS: return "Apps";
        case VK_OEM_PLUS: return "Plus";
        case VK_OEM_MINUS: return "Minus";
        case VK_OEM_COMMA: return "Comma";
        case VK_OEM_PERIOD: return "Period";
        case VK_OEM_1: return "Semicolon";
        case VK_OEM_7: return "Quote";
        case VK_OEM_2: return "Slash";
        case VK_OEM_5: return "Backslash";
        case VK_OEM_4: return "Left Bracket";
        case VK_OEM_6: return "Right Bracket";
        default: {
            if (triggerKey >= VK_F1 && triggerKey <= VK_F24) {
                return "F" + std::to_string(triggerKey - VK_F1 + 1);
            }
            if ((triggerKey >= 'A' && triggerKey <= 'Z') || (triggerKey >= 'a' && triggerKey <= 'z')) {
                return std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(triggerKey))));
            }
            if (triggerKey >= '0' && triggerKey <= '9') {
                return std::string(1, static_cast<char>(triggerKey));
            }
            return std::to_string(triggerKey);
        }
    }
}

static bool sendVirtualKey(const std::string& keyToken, const std::string& baseLayout, const std::string& userLayout, int holdMs = 0, int keyMethod = 0) {
    std::string token = keyToken;
    if (!token.empty() && token.front() == '{' && token.back() == '}') {
        token = token.substr(1, token.size() - 2);
    }
    token = normalizeMacroToken(token);
    if (token.empty()) return false;
    if (token.size() == 1 && std::isalpha(static_cast<unsigned char>(token[0]))) {
        token = normalizeMacroToken(applyKeyboardLayoutMapping(
            token, baseLayout, userLayout.empty() ? currentSettingsSnapshot().keyboardLayout : userLayout));
    }

    if (sendMouseButton(token, holdMs, keyMethod)) return true;

    const auto& keyMap = macroKeyMap();
    auto it = keyMap.find(token);
    if (it != keyMap.end()) {
        WORD vk = it->second;
        bool extended = (vk == VK_RIGHT || vk == VK_LEFT || vk == VK_UP || vk == VK_DOWN ||
                         vk == VK_PRIOR || vk == VK_NEXT || vk == VK_END || vk == VK_HOME ||
                         vk == VK_INSERT || vk == VK_DELETE || vk == VK_SNAPSHOT || vk == VK_APPS);
        if (keyMethod == 1) sendInputKey(vk, true, extended);
        else if (keyMethod == 2) sendInputKey(vk, false, extended);
        else if (holdMs == 0) sendInputKeyTap(vk, extended);
        else {
            sendInputKey(vk, true, extended);
            if (holdMs > 0) Sleep(static_cast<DWORD>(holdMs));
            sendInputKey(vk, false, extended);
        }
        return true;
    }

    if (token.size() >= 2 && token[0] == 'F') {
        int functionNumber = 0;
        try { functionNumber = std::stoi(token.substr(1)); } catch (...) { functionNumber = 0; }
        if (functionNumber >= 1 && functionNumber <= 24) {
            const WORD vk = static_cast<WORD>(VK_F1 + functionNumber - 1);
            if (keyMethod == 1) sendInputKey(vk, true, false);
            else if (keyMethod == 2) sendInputKey(vk, false, false);
            else if (holdMs == 0) sendInputKeyTap(vk, false);
            else {
                sendInputKey(vk, true, false);
                if (holdMs > 0) Sleep(static_cast<DWORD>(holdMs));
                sendInputKey(vk, false, false);
            }
            return true;
        }
    }

    if (token.size() == 1) {
        char ch = token[0];
        const bool isAlpha = std::isalpha(static_cast<unsigned char>(ch)) != 0;
        const bool isDigit = std::isdigit(static_cast<unsigned char>(ch)) != 0;
        const bool isPunctuation = std::ispunct(static_cast<unsigned char>(ch)) != 0;

        // Prefer sending lowercase letters so we don't press Shift (avoids Roblox ShiftLock).
        // For digits and punctuation, also avoid Shift so the physical key is sent directly.
        if (isAlpha) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

        HKL layout = GetKeyboardLayout(0);
        SHORT vkAndShift = VkKeyScanExA(ch, layout);
        if (vkAndShift == -1) return false;
        BYTE vk = LOBYTE(vkAndShift);
        BYTE shiftState = HIBYTE(vkAndShift);
        std::vector<WORD> modifiers;
        const bool shouldUseShift = !isAlpha && !isDigit && !isPunctuation;
        if (shouldUseShift && (shiftState & 1)) modifiers.push_back(VK_SHIFT);
        if (shiftState & 2) modifiers.push_back(VK_CONTROL);
        if (shiftState & 4) modifiers.push_back(VK_MENU);
        // Use scancode-based sending for characters so games accept them
        for (WORD mod : modifiers) sendInputKeyScancode(mod, true);
        if (keyMethod == 1) sendInputKeyScancode(vk, true);
        else if (keyMethod == 2) sendInputKeyScancode(vk, false);
        else if (holdMs == 0 && modifiers.empty()) sendInputKeyScancodeTap(vk);
        else {
            sendInputKeyScancode(vk, true);
            if (holdMs > 0) Sleep(static_cast<DWORD>(holdMs));
            sendInputKeyScancode(vk, false);
        }
        for (auto it2 = modifiers.rbegin(); it2 != modifiers.rend(); ++it2) sendInputKeyScancode(*it2, false);
        return true;
    }

    return false;
}

static std::optional<std::string> validateMacroCommandText(const std::string& commandText) {
    std::istringstream input(commandText);
    std::string line;
    size_t lineNumber = 0;
    bool hasAction = false;
    auto parseInteger = [](const std::string& token, int& value) {
        try {
            size_t consumed = 0;
            const long long parsed = std::stoll(token, &consumed);
            if (consumed != token.size() || parsed < std::numeric_limits<int>::min() ||
                parsed > std::numeric_limits<int>::max()) return false;
            value = static_cast<int>(parsed);
            return true;
        } catch (const std::exception&) {
            return false;
        }
    };

    while (std::getline(input, line)) {
        ++lineNumber;
        line = trimAscii(line);
        if (line.empty() || line.front() == '#' || line.front() == ';') continue;
        const auto parts = splitFields(line);
        if (parts.empty()) continue;
        const std::string command = toUpperAscii(parts[0]);
        auto invalid = [&](const std::string& message) {
            return std::optional<std::string>("Line " + std::to_string(lineNumber) + ": " + message);
        };

        if (command == "WAIT" || command == "SLEEP") {
            int duration = 0;
            if (parts.size() != 2 || !parseInteger(parts[1], duration) || duration < 0)
                return invalid("WAIT requires one non-negative duration in milliseconds.");
        } else if (command == "SENDKEY" || command == "KEY" || command == "KEYDOWN" ||
                   command == "KEYUP" || command == "MOUSEDOWN" || command == "MOUSEUP") {
            if (parts.size() < 2) return invalid(command + " requires a key or mouse button.");
            const bool hasHoldSuffix = normalizeMacroToken(parts.back()) == "1MS";
            const size_t keyEnd = parts.size() - (hasHoldSuffix ? 1 : 0);
            std::string keyToken;
            for (size_t i = 1; i < keyEnd; ++i) {
                if (!keyToken.empty()) keyToken += ' ';
                keyToken += parts[i];
            }
            if (keyToken.empty()) return invalid(command + " requires a key or mouse button.");
            if (!isSupportedMacroKeyToken(keyToken))
                return invalid("Unsupported key or mouse button \"" + keyToken + "\".");
            const std::string normalizedKey = normalizeMacroToken(keyToken);
            if ((command == "MOUSEDOWN" || command == "MOUSEUP") &&
                normalizedKey.find("WHEEL") != std::string::npos)
                return invalid("Mouse wheel actions cannot be held or released.");
        } else if (command == "TYPE") {
            const size_t textStart = line.find_first_not_of(" \t", parts[0].size());
            if (textStart == std::string::npos) return invalid("TYPE requires text.");
        } else if (command == "MOUSEMOVE" || command == "MOVE") {
            int x = 0, y = 0, duration = 0;
            if ((parts.size() != 3 && parts.size() != 4) ||
                !parseInteger(parts[1], x) || !parseInteger(parts[2], y) ||
                (parts.size() == 4 && (!parseInteger(parts[3], duration) || duration < 0)))
                return invalid(command + " requires integer X/Y coordinates and an optional duration.");
        } else if (command == "MOUSESET") {
            int x = 0, y = 0;
            if (parts.size() != 3 || !parseInteger(parts[1], x) || !parseInteger(parts[2], y))
                return invalid("MOUSESET requires integer X/Y coordinates.");
        } else if (command == "CAPFPS") {
            int fps = 0;
            double duration = 0.0;
            try {
                size_t consumed = 0;
                if (parts.size() != 3 || !parseInteger(parts[1], fps)) return invalid("CAPFPS requires FPS and duration.");
                duration = std::stod(parts[2], &consumed);
                if (consumed != parts[2].size() || !std::isfinite(duration) || fps <= 0 || duration <= 0.0)
                    return invalid("CAPFPS values must be positive numbers.");
            } catch (const std::exception&) {
                return invalid("CAPFPS requires a valid FPS and positive duration.");
            }
        } else {
            return invalid("Unknown action \"" + parts[0] + "\".");
        }
        hasAction = true;
    }
    if (!hasAction) return std::string("Add at least one macro action.");
    return std::nullopt;
}

static void runMacroSequence(const std::string& commandText, const std::string& baseLayout,
                             const std::string& userLayout, bool ownerMacro) {
    if (!isRobloxForegroundWindow()) return;
    std::istringstream input(commandText);
    std::string line;
    const bool mergeRepeatedSendKeys = g_macroMergeRepeatedSendKeys.load(std::memory_order_relaxed);
    std::string previousSendKey;
    bool previousActionWasSendKey = false;
    while (std::getline(input, line)) {
        if (!isRobloxForegroundWindow() || (ownerMacro && !hasOwnerNativeLicense())) return;
        line = trimAscii(line);
        if (line.empty() || line.front() == '#' || line.front() == ';') continue;
        std::vector<std::string> parts = splitFields(line);
        if (parts.empty()) continue;
        std::string cmd = toUpperAscii(parts[0]);
        if (cmd == "WAIT" || cmd == "SLEEP") {
            previousActionWasSendKey = false;
            if (parts.size() < 2) continue;
            int waitMs = 0;
            try { waitMs = std::stoi(parts[1]); } catch (...) { continue; }
            if (waitMs < 0) continue;
            if (waitMs > 0) Sleep(static_cast<DWORD>(waitMs));
            continue;
        }
        if (cmd == "SENDKEY" || cmd == "KEY" || cmd == "KEYDOWN" || cmd == "KEYUP" ||
            cmd == "MOUSEDOWN" || cmd == "MOUSEUP") {
            std::string arg;
            int holdMs = 0;
            for (size_t i = 1; i < parts.size(); ++i) {
                if (i == parts.size() - 1 && normalizeMacroToken(parts[i]) == "1MS") {
                    holdMs = 1;
                    continue;
                }
                if (i > 1) arg += ' ';
                arg += parts[i];
            }
            if (arg.empty()) {
                previousActionWasSendKey = false;
                previousSendKey.clear();
                continue;
            }
            const int keyMethod = (cmd == "KEYDOWN" || cmd == "MOUSEDOWN") ? 1
                : (cmd == "KEYUP" || cmd == "MOUSEUP") ? 2 : 0;
            const bool isSendKey = cmd == "SENDKEY" && keyMethod == 0;
            const std::string sendKeySignature = mergeRepeatedSendKeys && isSendKey
                ? normalizeMacroToken(arg) + ':' + std::to_string(holdMs)
                : std::string();
            if (mergeRepeatedSendKeys && isSendKey && previousActionWasSendKey &&
                previousSendKey == sendKeySignature) {
                continue;
            }
            const bool sent = sendVirtualKey(arg, baseLayout, userLayout, holdMs, keyMethod);
            previousActionWasSendKey = mergeRepeatedSendKeys && isSendKey && sent;
            previousSendKey = previousActionWasSendKey ? sendKeySignature : std::string();
            continue;
        }
        previousActionWasSendKey = false;
        if (cmd == "TYPE") {
            std::string arg;
            size_t pos = line.find_first_not_of(" \t", parts[0].size());
            if (pos != std::string::npos) arg = line.substr(pos);
            std::string mappedArg = applyKeyboardLayoutMapping(arg, baseLayout,
                userLayout.empty() ? currentSettingsSnapshot().keyboardLayout : userLayout);
            for (char ch : mappedArg) {
                if (!isRobloxForegroundWindow() || (ownerMacro && !hasOwnerNativeLicense())) return;
                std::string letter(1, ch);
                sendVirtualKey(letter, baseLayout, userLayout);
                Sleep(20);
            }
            continue;
        }
        if (cmd == "MOUSEMOVE" || cmd == "MOVE") {
            if (parts.size() < 3) continue;
            int deltaX = 0, deltaY = 0, durationMs = 0;
            try {
                deltaX = std::stoi(parts[1]);
                deltaY = std::stoi(parts[2]);
                if (parts.size() >= 4) durationMs = std::stoi(parts[3]);
            } catch (...) { continue; }
            moveMouseRelative(deltaX, deltaY, durationMs);
            continue;
        }
        if (cmd == "MOUSESET") {
            if (parts.size() < 3 || !isRobloxForegroundWindow()) continue;
            int x = 0, y = 0;
            try {
                x = std::stoi(parts[1]);
                y = std::stoi(parts[2]);
            } catch (...) { continue; }
            SetCursorPos(x, y);
            continue;
        }
        if (cmd == "CAPFPS") {
            // Usage: CAPFPS <fps> <duration_seconds>
            if (parts.size() < 3) continue;
            int fps = 0;
            double dur = 0.0;
            try { fps = std::stoi(parts[1]); } catch (...) { continue; }
            try { dur = std::stod(parts[2]); } catch (...) { dur = 0.0; }
            if (fps <= 0 || dur <= 0.0) continue;
            std::unordered_map<std::string, std::string> flags;
            flags["TaskSchedulerTargetFps"] = std::to_string(fps);
            InjectResult r = runInjectWithMessagePumping([&]() {
                std::lock_guard<std::mutex> injectorLock(g_fastFlagOperationMutex);
                   return getInjector().applyAll(flags);
            });
            if (r.ok > 0) g_usageFlagsApplied.fetch_add(1);
            Sleep(static_cast<DWORD>(dur * 1000.0));
            flags["TaskSchedulerTargetFps"] = std::to_string(2147483647);
            runInjectWithMessagePumping([&]() {
                std::lock_guard<std::mutex> injectorLock(g_fastFlagOperationMutex);
                return getInjector().applyAll(flags);
            });
            continue;
        }
    }
}

static std::string runMacroAsync(const std::string& commandText, const std::string& baseLayout, const std::string& userLayout) {
    makeGuardedThread("asynchronous macro", [commandText, baseLayout, userLayout] {
        if (hasNativeLicense()) g_usageMacrosRun.fetch_add(1);
        runMacroSequence(commandText, baseLayout, userLayout);
    }).detach();
    return "{\"success\":true}";
}


#endif

} // namespace

void appendAppDebugLog(const std::string& message) {
    appendAppDebugLogImpl(message);
}



struct RobloxInstalledVersion {
    std::string id;
    std::string displayVersion;
    fs::path directory;
    fs::path executable;
    std::int64_t lastUsedMs = 0;
    bool active = false;
};

static std::string wideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
    }
    return result;
}

static std::string lowerPathString(const fs::path& path) {
    std::wstring value = path.lexically_normal().wstring();
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return wideToUtf8(value);
}

static std::int64_t fileTimeToUnixMs(const fs::file_time_type& value) {
    const auto systemTime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        value - fs::file_time_type::clock::now() + std::chrono::system_clock::now()
    );
    return std::chrono::duration_cast<std::chrono::milliseconds>(systemTime.time_since_epoch()).count();
}

static std::string getWindowsFileVersion(const fs::path& executable) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(executable.c_str(), &ignored);
    if (!size) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(executable.c_str(), 0, size, data.data())) return {};
    VS_FIXEDFILEINFO* info = nullptr;
    UINT infoSize = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &infoSize) || !info) return {};
    std::ostringstream out;
    out << HIWORD(info->dwFileVersionMS) << '.' << LOWORD(info->dwFileVersionMS) << '.'
        << HIWORD(info->dwFileVersionLS) << '.' << LOWORD(info->dwFileVersionLS);
    return out.str();
}

static std::vector<fs::path> getRunningRobloxExecutables() {
    std::vector<fs::path> paths;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return paths;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") != 0) continue;
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (!process) continue;
            std::vector<wchar_t> buffer(32768);
            DWORD length = static_cast<DWORD>(buffer.size());
            if (QueryFullProcessImageNameW(process, 0, buffer.data(), &length)) {
                paths.emplace_back(std::wstring(buffer.data(), length));
            }
            CloseHandle(process);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return paths;
}

static fs::path findClipManagerExecutable() {
    std::vector<wchar_t> currentExecutable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(
        nullptr, currentExecutable.data(), static_cast<DWORD>(currentExecutable.size()));
    if (!length || length >= currentExecutable.size()) return {};
    const fs::path currentPath(std::wstring(currentExecutable.data(), length));
    const fs::path appDirectory = currentPath.parent_path();
    const fs::path directories[] = {appDirectory, appDirectory.parent_path()};
    constexpr const wchar_t* names[] = {
        L"Y4hrware Clip.exe", L"y4hrware-clip.exe",
        L"Y4hrware Clips.exe", L"y4hrware-clips.exe"
    };
    for (const auto& directory : directories) {
        if (directory.empty()) continue;
        for (const auto* name : names) {
            const fs::path candidate = directory / name;
            std::error_code error;
            if (fs::is_regular_file(candidate, error) && !error) return candidate;
        }
    }
    return {};
}

static bool isClipManagerRunning(bool& processScanAvailable) {
    processScanAvailable = false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot, &entry)) {
        CloseHandle(snapshot);
        return false;
    }
    processScanAvailable = true;
    bool running = false;
    do {
        if (_wcsicmp(entry.szExeFile, L"Y4hrware Clip.exe") == 0 ||
            _wcsicmp(entry.szExeFile, L"y4hrware-clip.exe") == 0 ||
            _wcsicmp(entry.szExeFile, L"Y4hrware Clips.exe") == 0 ||
            _wcsicmp(entry.szExeFile, L"y4hrware-clips.exe") == 0) {
            running = true;
            break;
        }
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return running;
}

static std::unordered_map<std::string, std::int64_t> getRobloxLastUsedTimes() {
    std::unordered_map<std::string, std::int64_t> result;
    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    if (!localAppData) return result;
    const fs::path logsDirectory = fs::path(localAppData) / L"Roblox" / L"logs";
    std::error_code ec;
    if (!fs::exists(logsDirectory, ec)) return result;
    for (const auto& entry : fs::directory_iterator(logsDirectory, ec)) {
        if (ec || !entry.is_regular_file()) continue;
        const std::string filename = entry.path().filename().string();
        if (filename.find("_Player_") == std::string::npos || entry.path().extension() != ".log") continue;
        std::ifstream stream(entry.path(), std::ios::binary);
        if (!stream) continue;
        std::string content(65536, '\0');
        stream.read(content.data(), static_cast<std::streamsize>(content.size()));
        content.resize(static_cast<size_t>(stream.gcount()));
        size_t position = content.find("version-");
        if (position == std::string::npos) continue;
        size_t end = position + 8;
        while (end < content.size() && std::isxdigit(static_cast<unsigned char>(content[end]))) ++end;
        const std::string versionId = content.substr(position, end - position);
        if (versionId.size() <= 8) continue;
        const auto usedAt = fileTimeToUnixMs(entry.last_write_time(ec));
        if (!ec) result[versionId] = std::max(result[versionId], usedAt);
    }
    return result;
}

static std::vector<RobloxInstalledVersion> detectInstalledRobloxVersions() {
    std::vector<RobloxInstalledVersion> versions;
    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    if (!localAppData) return versions;
    const fs::path versionsDirectory = fs::path(localAppData) / L"Roblox" / L"Versions";
    const auto runningExecutables = getRunningRobloxExecutables();
    const auto lastUsedTimes = getRobloxLastUsedTimes();
    std::error_code ec;
    if (!fs::exists(versionsDirectory, ec)) return versions;
    for (const auto& entry : fs::directory_iterator(versionsDirectory, ec)) {
        if (ec || !entry.is_directory()) continue;
        const fs::path executable = entry.path() / L"RobloxPlayerBeta.exe";
        if (!fs::exists(executable, ec)) continue;
        RobloxInstalledVersion version;
        version.id = entry.path().filename().string();
        version.directory = entry.path();
        version.executable = executable;
        version.displayVersion = getWindowsFileVersion(executable);
        auto used = lastUsedTimes.find(version.id);
        if (used != lastUsedTimes.end()) {
            version.lastUsedMs = used->second;
        } else {
            version.lastUsedMs = fileTimeToUnixMs(fs::last_write_time(executable, ec));
        }
        const std::string normalizedExecutable = lowerPathString(executable);
        version.active = std::any_of(runningExecutables.begin(), runningExecutables.end(), [&](const fs::path& running) {
            return lowerPathString(running) == normalizedExecutable;
        });
        versions.push_back(std::move(version));
    }
    std::sort(versions.begin(), versions.end(), [](const auto& left, const auto& right) {
        return left.lastUsedMs > right.lastUsedMs;
    });
    return versions;
}

static nlohmann::json setRobloxStableDirectory(bool enabled, const std::string& versionId) {
#ifdef _WIN32
    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    if (!localAppData || !*localAppData) {
        throw std::runtime_error("Windows did not provide the local application data folder.");
    }
    const fs::path versionsRoot = fs::absolute(fs::path(localAppData) / L"Roblox" / L"Versions")
        .lexically_normal();
    const fs::path stablePath = fs::path(localAppData) / L"Y4hrware" / L"RobloxStable";
    std::error_code ec;
    const auto stableStatus = fs::symlink_status(stablePath, ec);
    const bool stableExists = !ec && fs::exists(stableStatus);
    if (ec == std::errc::no_such_file_or_directory) ec.clear();
    if (ec) throw fs::filesystem_error("Could not inspect the stable Roblox directory", stablePath, ec);

    const auto isManagedLink = [&](const fs::path& linkPath) {
        std::error_code linkError;
        const auto status = fs::symlink_status(linkPath, linkError);
        if (linkError == std::errc::no_such_file_or_directory) return false;
        if (linkError) throw fs::filesystem_error("Could not inspect a Roblox directory link", linkPath, linkError);
        if (!fs::is_symlink(status)) return false;
        const fs::path linkTarget = fs::read_symlink(linkPath, linkError);
        if (linkError) throw fs::filesystem_error("Could not read a Roblox directory link", linkPath, linkError);
        const fs::path absoluteTarget = fs::absolute(linkPath.parent_path() / linkTarget)
            .lexically_normal();
        return lowerPathString(absoluteTarget.parent_path()) == lowerPathString(versionsRoot) &&
            absoluteTarget.filename().wstring().rfind(L"version-", 0) == 0;
    };

    if (stableExists && !isManagedLink(stablePath)) {
        throw std::runtime_error("The stable Roblox path already exists and is not a Y4hrware-managed link. It was left untouched.");
    }
    if (!enabled) {
        if (stableExists) {
            if (!isManagedLink(stablePath)) {
                throw std::runtime_error("The stable Roblox path is not a managed link and will not be removed.");
            }
            if (!RemoveDirectoryW(stablePath.c_str())) {
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                        "Could not remove the stable Roblox directory link");
            }
        }
        return {{"success", true}, {"enabled", false}, {"path", stablePath.u8string()}};
    }

    if (versionId.empty()) throw std::runtime_error("Choose an installed Roblox version for the stable directory.");
    const auto versions = detectInstalledRobloxVersions();
    const auto selected = std::find_if(versions.begin(), versions.end(), [&](const auto& version) {
        return version.id == versionId;
    });
    if (selected == versions.end() || !fs::is_regular_file(selected->executable, ec) || ec) {
        throw std::runtime_error("The selected Roblox version is not installed or is no longer available.");
    }
    const fs::path target = fs::absolute(selected->directory).lexically_normal();
    if (lowerPathString(target.parent_path()) != lowerPathString(versionsRoot)) {
        throw std::runtime_error("The selected Roblox version is outside the standard installation folder.");
    }
    fs::create_directories(stablePath.parent_path(), ec);
    if (ec) throw fs::filesystem_error("Could not create the Y4hrware data folder", stablePath.parent_path(), ec);
    if (stableExists) {
        const fs::path currentTarget = fs::absolute(stablePath.parent_path() / fs::read_symlink(stablePath, ec))
            .lexically_normal();
        if (!ec && lowerPathString(currentTarget) == lowerPathString(target)) {
            return {{"success", true}, {"enabled", true}, {"path", stablePath.u8string()},
                    {"versionId", versionId}};
        }
        if (ec) throw fs::filesystem_error("Could not read the current stable Roblox directory", stablePath, ec);
    }

    const std::wstring suffix = L"-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64());
    const fs::path temporaryLink = stablePath.parent_path() / (L"RobloxStable.new" + suffix);
    const fs::path backupLink = stablePath.parent_path() / (L"RobloxStable.old" + suffix);
    constexpr DWORD allowUnprivilegedCreate = 0x2;
    if (!CreateSymbolicLinkW(temporaryLink.c_str(), target.c_str(),
            SYMBOLIC_LINK_FLAG_DIRECTORY | allowUnprivilegedCreate)) {
        const DWORD error = GetLastError();
        if (error == ERROR_PRIVILEGE_NOT_HELD || error == ERROR_INVALID_PARAMETER) {
            throw std::system_error(static_cast<int>(error), std::system_category(),
                "Enable Windows Developer Mode or run Y4hrware with permission to create directory links");
        }
        throw std::system_error(static_cast<int>(error), std::system_category(),
                                "Could not create a temporary stable Roblox directory link");
    }

    bool previousMoved = false;
    if (stableExists) {
        if (!MoveFileExW(stablePath.c_str(), backupLink.c_str(), MOVEFILE_WRITE_THROUGH)) {
            const DWORD error = GetLastError();
            const bool removedTemporary = RemoveDirectoryW(temporaryLink.c_str()) != FALSE;
            if (!removedTemporary) {
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                    "Could not replace the previous stable link or clean up its temporary link");
            }
            throw std::system_error(static_cast<int>(error), std::system_category(),
                                    "Could not replace the previous stable Roblox directory link");
        }
        previousMoved = true;
    }
    if (!MoveFileExW(temporaryLink.c_str(), stablePath.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD error = GetLastError();
        std::string recoveryError;
        if (!RemoveDirectoryW(temporaryLink.c_str())) {
            recoveryError = " The temporary link could not be removed (Windows error " +
                std::to_string(GetLastError()) + ").";
        }
        if (previousMoved && !MoveFileExW(backupLink.c_str(), stablePath.c_str(), MOVEFILE_WRITE_THROUGH)) {
            recoveryError += " The previous stable link could not be restored (Windows error " +
                std::to_string(GetLastError()) + ").";
        }
        throw std::system_error(static_cast<int>(error), std::system_category(),
            "Could not activate the stable Roblox directory link." + recoveryError);
    }
    if (previousMoved && !RemoveDirectoryW(backupLink.c_str())) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "The stable path was updated, but the previous link could not be removed");
    }
    return {{"success", true}, {"enabled", true}, {"path", stablePath.u8string()},
            {"versionId", versionId}};
#else
    (void)enabled;
    (void)versionId;
    throw std::runtime_error("The stable Roblox directory is only available on Windows.");
#endif
}

static std::vector<fs::path> detectRobloxAppearanceVersions() {
    std::vector<fs::path> versions;
    std::vector<fs::path> roots;
    if (const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA")) {
        roots.push_back(fs::path(localAppData) / L"Roblox" / L"Versions");
    }
    if (const wchar_t* programFiles = _wgetenv(L"ProgramFiles(x86)")) {
        roots.push_back(fs::path(programFiles) / L"Roblox" / L"Versions");
    }
    if (const wchar_t* programFiles = _wgetenv(L"ProgramFiles")) {
        roots.push_back(fs::path(programFiles) / L"Roblox" / L"Versions");
    }

    std::unordered_set<std::wstring> seen;
    for (const auto& root : roots) {
        std::error_code ec;
        if (!fs::exists(root, ec)) {
            if (ec) throw fs::filesystem_error("Unable to inspect Roblox installation folders", root, ec);
            continue;
        }
        for (fs::directory_iterator it(root, ec), end; it != end; it.increment(ec)) {
            if (ec) throw fs::filesystem_error("Unable to scan Roblox installation folders", root, ec);
            if (!it->is_directory(ec)) {
                if (ec) throw fs::filesystem_error("Unable to inspect a Roblox installation", it->path(), ec);
                continue;
            }
            const fs::path executable = it->path() / L"RobloxPlayerBeta.exe";
            if (!fs::is_regular_file(executable, ec)) {
                if (ec == std::errc::no_such_file_or_directory) {
                    ec.clear();
                    continue;
                }
                if (ec) throw fs::filesystem_error("Unable to inspect a Roblox client", executable, ec);
                continue;
            }
            std::wstring normalized = fs::absolute(it->path()).lexically_normal().wstring();
            std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](wchar_t value) {
                return static_cast<wchar_t>(std::towlower(value));
            });
            if (seen.insert(normalized).second) versions.push_back(it->path());
        }
    }
    std::sort(versions.begin(), versions.end(), [](const fs::path& left, const fs::path& right) {
        return lowerPathString(left) < lowerPathString(right);
    });
    return versions;
}

static bool isRobloxPlayerRunning() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Unable to check whether Roblox is running");
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool running = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") == 0) {
                running = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    } else if (GetLastError() != ERROR_NO_MORE_FILES) {
        const DWORD error = GetLastError();
        CloseHandle(snapshot);
        throw std::system_error(static_cast<int>(error), std::system_category(),
                                "Unable to enumerate running applications");
    }
    CloseHandle(snapshot);
    return running;
}

struct RobloxWindowOriginalState {
    std::wstring title;
    HICON largeIcon = nullptr;
    HICON smallIcon = nullptr;
    DWORD processId = 0;
};

struct RobloxWindowApplyContext {
    const std::wstring& title;
    HICON largeIcon;
    HICON smallIcon;
    std::unordered_map<HWND, RobloxWindowOriginalState>& originalStates;
    std::unordered_set<HWND> seenWindows;
    size_t matchingWindows = 0;
    size_t updatedWindows = 0;
    bool updateFailed = false;
};

static BOOL CALLBACK applyRobloxWindowCustomizationToWindow(HWND window, LPARAM parameter) {
    auto& context = *reinterpret_cast<RobloxWindowApplyContext*>(parameter);
    if (GetWindow(window, GW_OWNER)) return TRUE;
    if (!IsWindowVisible(window) && context.originalStates.find(window) == context.originalStates.end())
        return TRUE;

    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (!processId) return TRUE;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return TRUE;
    std::wstring executablePath(32768, L'\0');
    DWORD pathLength = static_cast<DWORD>(executablePath.size());
    const bool queriedPath = QueryFullProcessImageNameW(
        process, 0, executablePath.data(), &pathLength) != FALSE;
    CloseHandle(process);
    if (!queriedPath) return TRUE;
    executablePath.resize(pathLength);
    if (_wcsicmp(fs::path(executablePath).filename().c_str(), L"RobloxPlayerBeta.exe") != 0) {
        return TRUE;
    }

    context.matchingWindows++;
    context.seenWindows.insert(window);
    auto state = context.originalStates.find(window);
    const bool restoreSettings = context.title.empty() && !context.largeIcon && !context.smallIcon;
    if (state == context.originalStates.end() && restoreSettings) return TRUE;

    if (state == context.originalStates.end()) {
        const int titleLength = GetWindowTextLengthW(window);
        std::wstring originalTitle(static_cast<size_t>(std::max(titleLength, 0)) + 1, L'\0');
        const int copied = GetWindowTextW(window, originalTitle.data(),
            static_cast<int>(originalTitle.size()));
        originalTitle.resize(static_cast<size_t>(std::max(copied, 0)));

        DWORD_PTR largeIconValue = 0;
        DWORD_PTR smallIconValue = 0;
        SendMessageTimeoutW(window, WM_GETICON, ICON_BIG, 0,
            SMTO_ABORTIFHUNG, 500, &largeIconValue);
        SendMessageTimeoutW(window, WM_GETICON, ICON_SMALL, 0,
            SMTO_ABORTIFHUNG, 500, &smallIconValue);
        if (!largeIconValue) largeIconValue = GetClassLongPtrW(window, GCLP_HICON);
        if (!smallIconValue) smallIconValue = GetClassLongPtrW(window, GCLP_HICONSM);
        state = context.originalStates.emplace(window, RobloxWindowOriginalState{
            std::move(originalTitle),
            reinterpret_cast<HICON>(largeIconValue),
            reinterpret_cast<HICON>(smallIconValue),
            processId
        }).first;
    } else if (state->second.processId != processId) {
        context.originalStates.erase(state);
        return applyRobloxWindowCustomizationToWindow(window, parameter);
    }

    bool updated = true;
    const std::wstring& titleToApply = context.title.empty() ? state->second.title : context.title;
    std::wstring currentTitle(static_cast<size_t>(std::max(GetWindowTextLengthW(window), 0)) + 1, L'\0');
    const int copied = GetWindowTextW(window, currentTitle.data(), static_cast<int>(currentTitle.size()));
    currentTitle.resize(static_cast<size_t>(std::max(copied, 0)));
    if (currentTitle != titleToApply) {
        DWORD_PTR result = 0;
        updated = SendMessageTimeoutW(window, WM_SETTEXT, 0,
            reinterpret_cast<LPARAM>(titleToApply.c_str()), SMTO_ABORTIFHUNG, 500, &result) != 0 &&
            result != 0;
    }
    const HICON largeIconToApply = context.largeIcon ? context.largeIcon : state->second.largeIcon;
    const HICON smallIconToApply = context.smallIcon ? context.smallIcon : state->second.smallIcon;
    DWORD_PTR currentLargeIcon = 0;
    DWORD_PTR currentSmallIcon = 0;
    SendMessageTimeoutW(window, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 500, &currentLargeIcon);
    SendMessageTimeoutW(window, WM_GETICON, ICON_SMALL, 0, SMTO_ABORTIFHUNG, 500, &currentSmallIcon);
    if (reinterpret_cast<HICON>(currentLargeIcon) != largeIconToApply) {
        DWORD_PTR result = 0;
        const bool iconUpdated = SendMessageTimeoutW(window, WM_SETICON, ICON_BIG,
            reinterpret_cast<LPARAM>(largeIconToApply), SMTO_ABORTIFHUNG, 500, &result) != 0;
        updated = updated && iconUpdated;
    }
    if (reinterpret_cast<HICON>(currentSmallIcon) != smallIconToApply) {
        DWORD_PTR result = 0;
        const bool iconUpdated = SendMessageTimeoutW(window, WM_SETICON, ICON_SMALL,
            reinterpret_cast<LPARAM>(smallIconToApply), SMTO_ABORTIFHUNG, 500, &result) != 0;
        updated = updated && iconUpdated;
    }
    if (restoreSettings) {
        context.originalStates.erase(state);
    }
    if (updated) context.updatedWindows++;
    else context.updateFailed = true;
    return TRUE;
}

static nlohmann::json applyRobloxWindowCustomization() {
    const Settings settings = currentSettingsSnapshot();
    if (settings.robloxWindowTitle.size() > 512 ||
        settings.robloxWindowTitle.find_first_of("\r\n") != std::string::npos) {
        return {{"success", false}, {"error", "The Roblox window title must be 128 characters or fewer and fit on one line."}};
    }

    const auto widen = [](const std::string& value, std::wstring& output) {
        if (value.empty()) {
            output.clear();
            return true;
        }
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            value.data(), static_cast<int>(value.size()), nullptr, 0);
        if (length <= 0) return false;
        output.resize(static_cast<size_t>(length));
        return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            value.data(), static_cast<int>(value.size()), output.data(), length) == length;
    };
    std::wstring title;
    std::wstring iconPath;
    if (!widen(settings.robloxWindowTitle, title) || !widen(settings.robloxWindowIconPath, iconPath)) {
        return {{"success", false}, {"error", "The saved Roblox window settings contain invalid text."}};
    }
    if (title.size() > 128) {
        return {{"success", false}, {"error", "The Roblox window title must be 128 characters or fewer and fit on one line."}};
    }
    if (!iconPath.empty()) {
        std::error_code ec;
        const fs::path selectedIcon(iconPath);
        std::wstring extension = selectedIcon.extension().wstring();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t value) {
            return static_cast<wchar_t>(std::towlower(value));
        });
        if (extension != L".ico" || !fs::is_regular_file(selectedIcon, ec) || ec) {
            return {{"success", false}, {"error", "Choose an existing .ico file for the Roblox window icon."}};
        }
        iconPath = fs::absolute(selectedIcon, ec).lexically_normal().wstring();
        if (ec) return {{"success", false}, {"error", "Could not resolve the selected Roblox icon file."}};
    }

    static std::mutex customizationMutex;
    static std::unordered_map<HWND, RobloxWindowOriginalState> originalStates;
    static std::unordered_map<std::wstring, std::pair<HICON, HICON>> iconCache;
    std::lock_guard<std::mutex> lock(customizationMutex);

    HICON largeIcon = nullptr;
    HICON smallIcon = nullptr;
    if (!iconPath.empty()) {
        auto cachedIcon = iconCache.find(iconPath);
        if (cachedIcon == iconCache.end()) {
            largeIcon = static_cast<HICON>(LoadImageW(nullptr, iconPath.c_str(), IMAGE_ICON,
                GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_LOADFROMFILE));
            smallIcon = static_cast<HICON>(LoadImageW(nullptr, iconPath.c_str(), IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_LOADFROMFILE));
            if (!largeIcon || !smallIcon) {
                if (largeIcon) DestroyIcon(largeIcon);
                if (smallIcon) DestroyIcon(smallIcon);
                return {{"success", false}, {"error", "Windows could not load that .ico file. Try another icon."}};
            }
            cachedIcon = iconCache.emplace(iconPath, std::make_pair(largeIcon, smallIcon)).first;
        }
        largeIcon = cachedIcon->second.first;
        smallIcon = cachedIcon->second.second;
    }

    RobloxWindowApplyContext context{
        title, largeIcon, smallIcon, originalStates
    };
    SetLastError(ERROR_SUCCESS);
    if (!EnumWindows(applyRobloxWindowCustomizationToWindow, reinterpret_cast<LPARAM>(&context))) {
        const DWORD error = GetLastError();
        if (error != ERROR_SUCCESS) {
            return {{"success", false}, {"error", "Windows could not enumerate Roblox windows."}};
        }
    }
    for (auto it = originalStates.begin(); it != originalStates.end();) {
        if (!IsWindow(it->first) || context.seenWindows.find(it->first) == context.seenWindows.end()) {
            it = originalStates.erase(it);
        }
        else ++it;
    }
    return {
        {"success", !context.updateFailed},
        {"customizationEnabled", !title.empty() || !iconPath.empty()},
        {"windowsFound", context.matchingWindows},
        {"windowsUpdated", context.updatedWindows},
        {"error", context.updateFailed ? "Windows could not update one or more Roblox windows." : ""}
    };
}

static nlohmann::json launchRobloxCompanionPrograms() {
    const Settings settings = currentSettingsSnapshot();
    const nlohmann::json programs = nlohmann::json::parse(
        settings.robloxAutoLaunchProgramsJson.empty() ? "[]" : settings.robloxAutoLaunchProgramsJson);
    if (!programs.is_array() || programs.size() > 10) {
        return {{"success", false}, {"error", "The saved companion program list is invalid."}};
    }

    size_t launched = 0;
    size_t failed = 0;
    std::vector<std::wstring> startedPaths;
    for (const auto& entry : programs) {
        if (!entry.is_string()) {
            failed++;
            continue;
        }
        const std::string utf8Path = entry.get<std::string>();
        const int pathLength = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            utf8Path.data(), static_cast<int>(utf8Path.size()), nullptr, 0);
        if (pathLength <= 0) {
            failed++;
            continue;
        }
        std::wstring widePath(static_cast<size_t>(pathLength), L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8Path.data(),
                static_cast<int>(utf8Path.size()), widePath.data(), pathLength) != pathLength) {
            failed++;
            continue;
        }
        std::error_code ec;
        fs::path executablePath(widePath);
        std::wstring extension = executablePath.extension().wstring();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t value) {
            return static_cast<wchar_t>(std::towlower(value));
        });
        if (extension != L".exe" || !fs::is_regular_file(executablePath, ec) || ec) {
            failed++;
            continue;
        }
        executablePath = fs::absolute(executablePath, ec).lexically_normal();
        if (ec) {
            failed++;
            continue;
        }
        std::wstring executableName = executablePath.filename().wstring();
        std::transform(executableName.begin(), executableName.end(), executableName.begin(),
            [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
        if (executableName == L"robloxplayerbeta.exe" ||
            executableName == L"robloxplayerlauncher.exe") {
            failed++;
            continue;
        }
        const std::wstring normalizedPath = executablePath.wstring();
        if (std::any_of(startedPaths.begin(), startedPaths.end(), [&](const std::wstring& startedPath) {
                return _wcsicmp(startedPath.c_str(), normalizedPath.c_str()) == 0;
            })) {
            continue;
        }

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        const std::wstring workingDirectory = executablePath.parent_path().wstring();
        if (!CreateProcessW(executablePath.c_str(), nullptr, nullptr, nullptr, FALSE, 0,
                nullptr, workingDirectory.c_str(), &startup, &process)) {
            failed++;
            continue;
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        startedPaths.push_back(normalizedPath);
        launched++;
    }
    return {
        {"success", failed == 0},
        {"launched", launched},
        {"failed", failed},
        {"error", failed ? "Windows could not start one or more selected companion programs. Check that they still exist and are accessible." : ""}
    };
}

static fs::path robloxAppearanceBackupRoot() {
    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    if (!localAppData || !*localAppData) {
        throw std::runtime_error("Windows did not provide the local application data folder.");
    }
    return fs::path(localAppData) / L"Y4hrware" / L"RobloxAppearance";
}

static std::string winHttpGetRobloxLiveVersionFromHost(const wchar_t* host) {
    HINTERNET session = WinHttpOpen(L"Y4hrware Roblox Version/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) throw std::runtime_error("Unable to initialize the Roblox version request.");
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    HINTERNET connection = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connection) {
        WinHttpCloseHandle(session);
        throw std::runtime_error("Unable to connect to the Roblox version service.");
    }
    HINTERNET request = WinHttpOpenRequest(connection, L"GET",
        L"/v2/client-version/WindowsPlayer/channel/live", nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                         WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        if (request) WinHttpCloseHandle(request);
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        throw std::runtime_error("Roblox did not return the current live version.");
    }
    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
    std::string response;
    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
        const size_t oldSize = response.size();
        response.resize(oldSize + available);
        DWORD read = 0;
        if (!WinHttpReadData(request, response.data() + oldSize, available, &read)) break;
        response.resize(oldSize + read);
    }
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (statusCode < 200 || statusCode >= 300 || response.empty()) {
        throw std::runtime_error("Roblox version service returned an invalid response.");
    }
    return response;
}

static std::string winHttpRobloxRequest(const wchar_t* host, const std::wstring& path,
                                        const wchar_t* verb = L"GET", const std::string& body = "",
                                        const std::string& bearerToken = "") {
    HINTERNET session = WinHttpOpen(L"Y4hrware Server Tools/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) throw std::runtime_error("Could not initialize the Roblox request.");
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    HINTERNET connection = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, verb, path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    std::wstring requestHeaders;
    if (!bearerToken.empty()) requestHeaders = L"Authorization: Bearer " + std::wstring(bearerToken.begin(), bearerToken.end()) + L"\r\n";
    if (!body.empty()) requestHeaders += L"Content-Type: application/json\r\n";
    const wchar_t* headers = requestHeaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : requestHeaders.c_str();
    const DWORD headerLength = requestHeaders.empty() ? 0 : static_cast<DWORD>(-1L);
    const BOOL sent = request && WinHttpSendRequest(request, headers, headerLength,
        body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
        static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
    if (!sent || !WinHttpReceiveResponse(request, nullptr)) {
        if (request) WinHttpCloseHandle(request);
        if (connection) WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        throw std::runtime_error("Roblox did not answer.");
    }
    DWORD status = 0, statusSize = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    std::string response;
    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
        const size_t offset = response.size();
        response.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(request, response.data() + offset, available, &read)) break;
        response.resize(offset + read);
    }
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (status < 200 || status >= 300) throw std::runtime_error("Roblox API returned HTTP " + std::to_string(status) + ".");
    return response;
}

struct ApiMonitorHttpHandle {
    HINTERNET value = nullptr;
    ~ApiMonitorHttpHandle() { if (value) WinHttpCloseHandle(value); }
    ApiMonitorHttpHandle(const ApiMonitorHttpHandle&) = delete;
    ApiMonitorHttpHandle& operator=(const ApiMonitorHttpHandle&) = delete;
    ApiMonitorHttpHandle() = default;
    explicit ApiMonitorHttpHandle(HINTERNET handle) : value(handle) {}
};

struct ApiMonitorHttpResponse {
    DWORD status = 0;
};

static std::wstring discordWebhookUtf8ToWide(const std::string& value) {
    if (value.empty() || value.size() > 4096) throw std::runtime_error("Enter a valid Discord webhook URL.");
    const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0);
    if (required <= 0) throw std::runtime_error("The Discord webhook URL is not valid UTF-8.");
    std::wstring result(static_cast<size_t>(required), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), result.data(), required) != required) {
        throw std::runtime_error("The Discord webhook URL could not be decoded.");
    }
    return result;
}

static std::filesystem::path apiMonitorWebhookPath() {
    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    if (!localAppData || !*localAppData) throw std::runtime_error("LOCALAPPDATA is unavailable.");
    return std::filesystem::path(localAppData) / L"Y4hrware" / L"api-monitor-webhook.dat";
}

static std::string loadApiMonitorWebhook() {
    const auto path = apiMonitorWebhookPath();
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::error_code error;
        if (!std::filesystem::exists(path, error) && !error) return {};
        throw std::runtime_error("The saved Discord webhook could not be read.");
    }
    std::string encrypted((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    constexpr char marker[] = "Y4HW1";
    if (encrypted.size() <= sizeof(marker) - 1 || encrypted.rfind(marker, 0) != 0) {
        throw std::runtime_error("The saved Discord webhook has an invalid format.");
    }
    DATA_BLOB source{
        static_cast<DWORD>(encrypted.size() - (sizeof(marker) - 1)),
        reinterpret_cast<BYTE*>(encrypted.data() + sizeof(marker) - 1)
    };
    DATA_BLOB plaintext{};
    if (!CryptUnprotectData(&source, nullptr, nullptr, nullptr, nullptr,
        CRYPTPROTECT_UI_FORBIDDEN, &plaintext)) {
        throw std::runtime_error("Windows could not decrypt the saved Discord webhook.");
    }
    std::string webhook(reinterpret_cast<const char*>(plaintext.pbData), plaintext.cbData);
    SecureZeroMemory(plaintext.pbData, plaintext.cbData);
    LocalFree(plaintext.pbData);
    SecureZeroMemory(encrypted.data(), encrypted.size());
    if (webhook.size() > 4096) {
        SecureZeroMemory(webhook.data(), webhook.size());
        throw std::runtime_error("The saved Discord webhook exceeds the supported size.");
    }
    return webhook;
}

static void saveApiMonitorWebhook(const std::string& webhook) {
    if (webhook.size() > 4096) throw std::runtime_error("The Discord webhook exceeds the supported size.");
    const auto path = apiMonitorWebhookPath();
    if (webhook.empty()) {
        std::error_code error;
        std::filesystem::remove(path, error);
        if (error) throw std::runtime_error("The saved Discord webhook could not be removed.");
        return;
    }

    DATA_BLOB source{static_cast<DWORD>(webhook.size()), reinterpret_cast<BYTE*>(
        const_cast<char*>(webhook.data()))};
    DATA_BLOB encrypted{};
    if (!CryptProtectData(&source, L"Y4hrware Discord webhook", nullptr, nullptr, nullptr,
        CRYPTPROTECT_UI_FORBIDDEN, &encrypted)) {
        throw std::runtime_error("Windows could not encrypt the Discord webhook.");
    }
    std::string contents("Y4HW1", 5);
    contents.append(reinterpret_cast<const char*>(encrypted.pbData), encrypted.cbData);
    SecureZeroMemory(encrypted.pbData, encrypted.cbData);
    LocalFree(encrypted.pbData);

    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        SecureZeroMemory(contents.data(), contents.size());
        throw std::runtime_error("The local application data directory could not be created.");
    }
    const auto temporaryPath = path.wstring() + L".tmp";
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!output) {
            SecureZeroMemory(contents.data(), contents.size());
            throw std::runtime_error("The encrypted Discord webhook could not be written.");
        }
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        output.flush();
        if (!output) {
            SecureZeroMemory(contents.data(), contents.size());
            std::filesystem::remove(temporaryPath, error);
            throw std::runtime_error("The encrypted Discord webhook could not be saved.");
        }
    }
    SecureZeroMemory(contents.data(), contents.size());
    if (!MoveFileExW(temporaryPath.c_str(), path.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temporaryPath, error);
        throw std::runtime_error("The encrypted Discord webhook could not be installed.");
    }
}

static ApiMonitorHttpResponse postDiscordWebhookJson(const std::string& url, const std::string& body) {
    if (body.empty() || body.size() > 1024 * 1024) throw std::runtime_error("The Discord webhook body is empty or exceeds 1 MB.");
    const std::wstring wideUrl = discordWebhookUtf8ToWide(url);
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUserNameLength = static_cast<DWORD>(-1);
    components.dwPasswordLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wideUrl.c_str(), static_cast<DWORD>(wideUrl.size()), 0, &components) ||
        components.nScheme != INTERNET_SCHEME_HTTPS ||
        !components.lpszHostName || components.dwHostNameLength == 0 ||
        components.dwUserNameLength != 0 || components.dwPasswordLength != 0) {
        throw std::runtime_error("The Discord webhook must use HTTPS and cannot include embedded credentials.");
    }
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring normalizedHost = host;
    std::transform(normalizedHost.begin(), normalizedHost.end(), normalizedHost.begin(),
        [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
    std::wstring path = components.dwUrlPathLength
        ? std::wstring(components.lpszUrlPath, components.dwUrlPathLength) : L"/";
    if ((normalizedHost != L"discord.com" && normalizedHost != L"discordapp.com") ||
        path.rfind(L"/api/webhooks/", 0) != 0) {
        throw std::runtime_error("Webhook requests are restricted to Discord webhook URLs.");
    }
    if (components.dwExtraInfoLength && components.lpszExtraInfo) {
        std::wstring extra(components.lpszExtraInfo, components.dwExtraInfoLength);
        const size_t fragment = extra.find(L'#');
        if (fragment != std::wstring::npos) extra.resize(fragment);
        path += extra;
    }

    ApiMonitorHttpHandle session(WinHttpOpen(L"Y4hrware Discord Webhook/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.value) throw std::runtime_error("Could not initialize the Discord webhook request.");
    WinHttpSetTimeouts(session.value, 5000, 5000, 10000, 10000);
    ApiMonitorHttpHandle connection(WinHttpConnect(session.value, host.c_str(), components.nPort, 0));
    if (!connection.value) throw std::runtime_error("Could not connect to Discord.");
    ApiMonitorHttpHandle request(WinHttpOpenRequest(connection.value, L"POST", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.value) throw std::runtime_error("Could not create the Discord webhook request.");
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY,
        &redirectPolicy, sizeof(redirectPolicy))) {
        throw std::runtime_error("Could not disable Discord webhook redirects.");
    }

    constexpr wchar_t headers[] = L"Content-Type: application/json\r\nAccept: application/json\r\n";
    const BOOL sent = WinHttpSendRequest(request.value, headers, static_cast<DWORD>(-1L),
        const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
        static_cast<DWORD>(body.size()), 0);
    if (!sent || !WinHttpReceiveResponse(request.value, nullptr)) {
        throw std::runtime_error("The Discord webhook request failed or timed out.");
    }

    ApiMonitorHttpResponse response;
    DWORD statusSize = sizeof(response.status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &response.status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        throw std::runtime_error("Could not read the HTTP response status.");
    }
    return response;
}

static void logLicenseHeartbeatFailure(const std::string& error) {
    static std::mutex mutex;
    static std::chrono::steady_clock::time_point lastLogged{};
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (lastLogged.time_since_epoch().count() != 0 &&
            now - lastLogged < std::chrono::seconds(30)) return;
        lastLogged = now;
    }
    appendStartupLog("license heartbeat failed: " + error);
}

static DWORD sendLicenseHeartbeat(const std::string& sessionToken, std::string& refreshedToken,
                                  std::string* heartbeatPayload = nullptr, std::string* verifiedRole = nullptr,
                                  std::string* errorMessage = nullptr) {
    refreshedToken.clear();
    if (verifiedRole) verifiedRole->clear();
    if (heartbeatPayload) heartbeatPayload->clear();
    if (errorMessage) errorMessage->clear();
    if (sessionToken.empty()) return 0;
    const unsigned flagsApplied = g_usageFlagsApplied.exchange(0);
    const unsigned macrosRun = g_usageMacrosRun.exchange(0);
    const unsigned reportedFlagsApplied = std::min(flagsApplied, 10u);
    const unsigned reportedMacrosRun = std::min(macrosRun, 10u);
    auto restoreUsageActions = [&]() {
        g_usageFlagsApplied.fetch_add(flagsApplied);
        g_usageMacrosRun.fetch_add(macrosRun);
    };
    HINTERNET session = WinHttpOpen(L"Y4hrware License Heartbeat/2.2",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        const std::string error = "Could not initialize WinHTTP (error " +
            std::to_string(GetLastError()) + ").";
        if (errorMessage) *errorMessage = error;
        logLicenseHeartbeatFailure(error);
        restoreUsageActions();
        return 0;
    }
    const char* failedStage = nullptr;
    DWORD lastError = 0;
    if (!WinHttpSetTimeouts(session, 5000, 5000, 7000, 7000)) {
        failedStage = "configure request timeouts";
        lastError = GetLastError();
    }
    HINTERNET connection = failedStage ? nullptr :
        WinHttpConnect(session, L"y4hrware.vercel.app", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connection && !failedStage) {
        failedStage = "connect to the license server";
        lastError = GetLastError();
    }
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST", L"/api/license/heartbeat",
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (connection && !request && !failedStage) {
        failedStage = "create the heartbeat request";
        lastError = GetLastError();
    }
    const std::wstring token(sessionToken.begin(), sessionToken.end());
    const std::wstring headers = L"Authorization: Bearer " + token + L"\r\nContent-Type: application/json\r\n";
    const std::string body = nlohmann::json({
        {"client", "app"},
        {"appVersion", kY4hrwareVersion},
        {"enabledModules", g_current.disabledModules.empty() ? "all" : ("disabled:" + g_current.disabledModules)},
        {"actions", {{"flagsApplied", reportedFlagsApplied},
                     {"macrosRun", reportedMacrosRun}}}
    }).dump();
    const BOOL sent = request && WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(-1L),
        const_cast<char*>(body.data()), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
    DWORD status = 0;
    if (!sent && request && !failedStage) {
        failedStage = "send the heartbeat request";
        lastError = GetLastError();
    }
    const BOOL received = sent && WinHttpReceiveResponse(request, nullptr);
    if (sent && !received && !failedStage) {
        failedStage = "receive the heartbeat response";
        lastError = GetLastError();
    }
    std::string response;
    if (received) {
        DWORD statusSize = sizeof(status);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
            failedStage = "read the heartbeat HTTP status";
            lastError = GetLastError();
        }
        DWORD available = 0;
        while (!failedStage) {
            if (!WinHttpQueryDataAvailable(request, &available)) {
                failedStage = "read the heartbeat response";
                lastError = GetLastError();
                break;
            }
            if (available == 0) break;
            if (response.size() + available > 1024 * 1024) {
                failedStage = "read the heartbeat response";
                lastError = ERROR_FILE_TOO_LARGE;
                break;
            }
            const size_t offset = response.size();
            response.resize(offset + available);
            DWORD read = 0;
            if (!WinHttpReadData(request, response.data() + offset, available, &read) || read == 0) {
                failedStage = "read the heartbeat response";
                lastError = GetLastError();
                break;
            }
            response.resize(offset + read);
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);

    bool validResponse = false;
    if (failedStage) {
        status = 0;
        const std::string error = std::string("Could not ") + failedStage +
            " (WinHTTP error " + std::to_string(lastError) + ").";
        if (errorMessage) *errorMessage = error;
        logLicenseHeartbeatFailure(error);
    } else {
        std::string parsedRole;
        std::string parseError;
        validResponse = license_heartbeat::parseResponse(
            status, response, refreshedToken, parsedRole, parseError);
        if (validResponse) {
            if (verifiedRole) *verifiedRole = std::move(parsedRole);
            if (heartbeatPayload) *heartbeatPayload = response;
        } else {
            if (errorMessage) *errorMessage = parseError;
            logLicenseHeartbeatFailure(parseError);
            if (status < 200 || status >= 300) {
                if (heartbeatPayload) *heartbeatPayload = response;
            }
        }
    }
    if (validResponse) {
        g_usageFlagsApplied.fetch_add(flagsApplied - reportedFlagsApplied);
        g_usageMacrosRun.fetch_add(macrosRun - reportedMacrosRun);
    } else {
        restoreUsageActions();
    }
    return status;
}

static nlohmann::json checkBloxFruitsPlayerPresence(const nlohmann::json& inputIdentities) {
    if (!inputIdentities.is_array() || inputIdentities.empty() || inputIdentities.size() > 200) {
        throw std::runtime_error("Supply between 1 and 200 Roblox usernames or user IDs.");
    }

    struct MonitoredUser {
        std::string input;
        uint64_t userId = 0;
    };
    std::vector<MonitoredUser> users;
    users.reserve(inputIdentities.size());
    std::vector<std::string> usernames;
    auto normalizeUsername = [](std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        return value;
    };
    for (const auto& value : inputIdentities) {
        if (!value.is_string()) throw std::runtime_error("Roblox usernames and user IDs must be strings.");
        const std::string input = value.get<std::string>();
        if (input.empty() || input.size() > 20) {
            throw std::runtime_error("Each Roblox username or user ID must contain between 1 and 20 characters.");
        }
        const bool numeric = std::all_of(input.begin(), input.end(),
            [](unsigned char character) { return std::isdigit(character) != 0; });
        if (numeric) {
            size_t parsedLength = 0;
            uint64_t userId = 0;
            try {
                userId = std::stoull(input, &parsedLength);
            } catch (const std::exception&) {
                throw std::runtime_error("A monitored Roblox user ID is out of range.");
            }
            if (!userId || parsedLength != input.size()) {
                throw std::runtime_error("A monitored ID is not a valid Roblox user ID.");
            }
            users.push_back({input, userId});
        } else {
            const bool validUsername = input.size() >= 3 && std::all_of(input.begin(), input.end(),
                [](unsigned char character) {
                    return std::isalnum(character) != 0 || character == '_';
                });
            if (!validUsername) {
                throw std::runtime_error("Use a Roblox username (3-20 letters, numbers or underscores) or a numeric user ID.");
            }
            usernames.push_back(input);
            users.push_back({input, 0});
        }
    }

    constexpr size_t kUsernameBatchSize = 10;
    std::unordered_map<std::string, uint64_t> resolvedUsernames;
    for (size_t offset = 0; offset < usernames.size(); offset += kUsernameBatchSize) {
        const size_t end = std::min(usernames.size(), offset + kUsernameBatchSize);
        const std::vector<std::string> batch(usernames.begin() + offset, usernames.begin() + end);
        const auto response = nlohmann::json::parse(winHttpRobloxRequest(
            L"users.roblox.com", L"/v1/usernames/users", L"POST",
            nlohmann::json({{"usernames", batch}, {"excludeBannedUsers", false}}).dump()));
        if (!response.contains("data") || !response["data"].is_array()) {
            throw std::runtime_error("Roblox returned an invalid username lookup response.");
        }
        for (const auto& result : response["data"]) {
            if (!result.is_object() || !result.contains("id")) continue;
            const auto requested = result.find("requestedUsername");
            if (requested == result.end() || !requested->is_string()) continue;
            const std::string idText = result["id"].is_string()
                ? result["id"].get<std::string>() : result["id"].dump();
            size_t parsedLength = 0;
            try {
                const uint64_t userId = std::stoull(idText, &parsedLength);
                if (userId && parsedLength == idText.size()) {
                    resolvedUsernames[normalizeUsername(requested->get<std::string>())] = userId;
                }
            } catch (const std::exception&) {
                continue;
            }
        }
    }
    for (auto& user : users) {
        if (user.userId) continue;
        const auto found = resolvedUsernames.find(normalizeUsername(user.input));
        if (found == resolvedUsernames.end()) {
            throw std::runtime_error("Roblox username \"" + user.input + "\" was not found.");
        }
        user.userId = found->second;
    }

    std::unordered_set<uint64_t> uniqueIds;
    std::vector<uint64_t> userIds;
    std::unordered_map<uint64_t, std::string> inputByUserId;
    userIds.reserve(users.size());
    for (const auto& user : users) {
        if (!uniqueIds.insert(user.userId).second) {
            throw std::runtime_error("The same Roblox player was added more than once by username or user ID.");
        }
        userIds.push_back(user.userId);
        inputByUserId.emplace(user.userId, user.input);
    }

    constexpr size_t kProfileBatchSize = 100;
    std::unordered_map<uint64_t, std::pair<std::string, std::string>> profiles;
    for (size_t offset = 0; offset < userIds.size(); offset += kProfileBatchSize) {
        const size_t end = std::min(userIds.size(), offset + kProfileBatchSize);
        const std::vector<uint64_t> batch(userIds.begin() + offset, userIds.begin() + end);
        const auto response = nlohmann::json::parse(winHttpRobloxRequest(
            L"users.roblox.com", L"/v1/users", L"POST",
            nlohmann::json({{"userIds", batch}, {"excludeBannedUsers", false}}).dump()));
        if (!response.contains("data") || !response["data"].is_array()) {
            throw std::runtime_error("Roblox returned an invalid user profile response.");
        }
        for (const auto& profile : response["data"]) {
            if (!profile.is_object() || !profile.contains("id")) continue;
            const std::string idText = profile["id"].is_string()
                ? profile["id"].get<std::string>() : profile["id"].dump();
            size_t parsedLength = 0;
            try {
                const uint64_t userId = std::stoull(idText, &parsedLength);
                if (!userId || parsedLength != idText.size()) continue;
                const auto name = profile.find("name");
                if (name == profile.end() || !name->is_string()) continue;
                const std::string username = name->get<std::string>();
                const auto displayNameValue = profile.find("displayName");
                const std::string displayName = displayNameValue != profile.end() && displayNameValue->is_string()
                    ? displayNameValue->get<std::string>() : username;
                if (!username.empty()) profiles[userId] = {username, displayName};
            } catch (const std::exception&) {
                continue;
            }
        }
    }
    for (const auto userId : userIds) {
        if (profiles.find(userId) == profiles.end()) {
            throw std::runtime_error("Roblox did not return a username for user ID " + std::to_string(userId) + ".");
        }
    }

    constexpr size_t kPresenceBatchSize = 50;
    constexpr const char* kBloxFruitsUniverseId = "994732206";
    const std::unordered_set<std::string> bloxFruitsPlaceIds = {
        "2753915549", "4442272183", "7449423635"
    };
    auto jsonId = [](const nlohmann::json& value) -> std::string {
        if (value.is_string()) return value.get<std::string>();
        if (value.is_number_unsigned() || value.is_number_integer()) return value.dump();
        return {};
    };

    nlohmann::json results = nlohmann::json::array();
    for (size_t offset = 0; offset < userIds.size(); offset += kPresenceBatchSize) {
        const size_t end = std::min(userIds.size(), offset + kPresenceBatchSize);
        std::vector<uint64_t> batch(userIds.begin() + offset, userIds.begin() + end);
        const auto response = nlohmann::json::parse(winHttpRobloxRequest(
            L"presence.roblox.com", L"/v1/presence/users", L"POST",
            nlohmann::json({{"userIds", batch}}).dump()));
        if (!response.contains("userPresences") || !response["userPresences"].is_array()) {
            throw std::runtime_error("Roblox returned an invalid player-presence response.");
        }

        std::unordered_map<uint64_t, const nlohmann::json*> presences;
        for (const auto& presence : response["userPresences"]) {
            if (!presence.is_object() || !presence.contains("userId")) continue;
            const std::string returnedId = jsonId(presence["userId"]);
            if (returnedId.empty()) continue;
            try {
                size_t parsedLength = 0;
                const uint64_t userId = std::stoull(returnedId, &parsedLength);
                if (parsedLength == returnedId.size()) presences.emplace(userId, &presence);
            } catch (const std::exception&) {
                continue;
            }
        }

        for (const uint64_t userId : batch) {
            const auto found = presences.find(userId);
            if (found == presences.end()) {
                throw std::runtime_error("Roblox omitted presence for user ID " + std::to_string(userId) + ".");
            }
            const auto& presence = *found->second;
            const auto presenceTypeValue = presence.find("userPresenceType");
            const int presenceType = presenceTypeValue != presence.end() && presenceTypeValue->is_number_integer()
                ? presenceTypeValue->get<int>() : 0;
            const std::string placeId = presence.contains("placeId") ? jsonId(presence["placeId"]) : std::string{};
            const std::string universeId = presence.contains("universeId") ? jsonId(presence["universeId"]) : std::string{};
            const std::string gameId = presence.contains("gameId") && presence["gameId"].is_string()
                ? presence["gameId"].get<std::string>() : std::string{};
            const bool isBloxFruits = presenceType == 2 &&
                (universeId == kBloxFruitsUniverseId || bloxFruitsPlaceIds.count(placeId) != 0);
            const auto& profile = profiles.at(userId);
            results.push_back({
                {"input", inputByUserId.at(userId)},
                {"userId", std::to_string(userId)},
                {"username", profile.first},
                {"displayName", profile.second},
                {"inBloxFruits", isBloxFruits},
                {"placeId", placeId},
                {"universeId", universeId},
                {"gameId", gameId}
            });
        }
    }
    return results;
}

static std::string resolveRobloxPlayerServer(const std::string& identity) {
    try {
        uint64_t userId = 0;
        if (!identity.empty() && std::all_of(identity.begin(), identity.end(),
            [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
            userId = std::stoull(identity);
        } else {
            const auto users = nlohmann::json::parse(winHttpRobloxRequest(
                L"users.roblox.com", L"/v1/usernames/users", L"POST",
                nlohmann::json({{"usernames", {identity}}, {"excludeBannedUsers", true}}).dump()));
            if (!users.contains("data") || users["data"].empty())
                return R"({"success":false,"error":"Roblox user not found."})";
            userId = users["data"][0].value("id", uint64_t{0});
        }
        const auto presence = nlohmann::json::parse(winHttpRobloxRequest(
            L"presence.roblox.com", L"/v1/presence/users", L"POST",
            nlohmann::json({{"userIds", {userId}}}).dump()));
        if (!presence.contains("userPresences") || presence["userPresences"].empty())
            return R"({"success":false,"error":"Player presence is unavailable."})";
        const auto& current = presence["userPresences"][0];
        const std::string gameId =
            current.contains("gameId") && current["gameId"].is_string()
                ? current["gameId"].get<std::string>()
                : std::string{};
        uint64_t placeId = 0;
        if (current.contains("placeId") && current["placeId"].is_number_unsigned())
            placeId = current["placeId"].get<uint64_t>();
        else if (current.contains("placeId") && current["placeId"].is_number_integer()) {
            const auto signedPlaceId = current["placeId"].get<int64_t>();
            if (signedPlaceId > 0) placeId = static_cast<uint64_t>(signedPlaceId);
        }
        if (gameId.empty() || placeId == 0)
            return R"({"success":false,"error":"This player is offline, hidden, or not inside a joinable experience."})";
        return nlohmann::json({{"success", true}, {"jobId", gameId}, {"placeId", placeId}, {"userId", userId}}).dump();
    } catch (const std::exception& error) {
        return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
    }
}

static std::string resolveRobloxPublicAccount(const std::string& username) {
    try {
        if (username.empty() || username.size() > 20)
            return R"({"success":false,"error":"Enter a valid Roblox username."})";
        const auto users = nlohmann::json::parse(winHttpRobloxRequest(
            L"users.roblox.com", L"/v1/usernames/users", L"POST",
            nlohmann::json({{"usernames", {username}}, {"excludeBannedUsers", false}}).dump()));
        if (!users.contains("data") || !users["data"].is_array() || users["data"].empty())
            return R"({"success":false,"error":"Roblox account not found."})";
        const auto& user = users["data"][0];
        const uint64_t userId = user.value("id", uint64_t{0});
        if (!userId) return R"({"success":false,"error":"Roblox returned an invalid account."})";
        std::string avatar;
        try {
            const std::wstring thumbnailPath = L"/v1/users/avatar-headshot?userIds=" +
                std::to_wstring(userId) + L"&size=150x150&format=Png&isCircular=false";
            const auto thumbnails = nlohmann::json::parse(winHttpRobloxRequest(
                L"thumbnails.roblox.com", thumbnailPath));
            if (thumbnails.contains("data") && thumbnails["data"].is_array() && !thumbnails["data"].empty())
                avatar = thumbnails["data"][0].value("imageUrl", std::string{});
        } catch (...) {}
        return nlohmann::json({
            {"success", true}, {"id", std::to_string(userId)},
            {"username", user.value("name", username)},
            {"displayName", user.value("displayName", user.value("name", username))},
            {"avatar", avatar}
        }).dump();
    } catch (const std::exception& error) {
        return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
    }
}

static std::string winHttpRovalraServerDetails(const std::wstring& path) {
    HINTERNET session = WinHttpOpen(L"Y4hrware Server Hop/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) throw std::runtime_error("Could not initialize the RoValra server details request.");
    WinHttpSetTimeouts(session, 1500, 1500, 1500, 1500);
    HINTERNET connection = WinHttpConnect(session, L"apis.rovalra.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    constexpr wchar_t headers[] = L"X-RoValra-User-Agent: Y4hrware Desktop/1.0\r\n";
    const BOOL sent = request && WinHttpSendRequest(request, headers, static_cast<DWORD>(-1L),
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (!sent || !WinHttpReceiveResponse(request, nullptr)) {
        if (request) WinHttpCloseHandle(request);
        if (connection) WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        throw std::runtime_error("RoValra did not answer the server details request.");
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    std::string response;
    constexpr std::size_t maxResponseBytes = 128U * 1024U;
    bool responseTooLarge = false;
    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
        if (available > maxResponseBytes - response.size()) {
            responseTooLarge = true;
            break;
        }
        const size_t offset = response.size();
        response.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(request, response.data() + offset, available, &read)) {
            response.resize(offset);
            break;
        }
        response.resize(offset + read);
    }
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (responseTooLarge) throw std::runtime_error("RoValra returned an oversized server details response.");
    if (status < 200 || status >= 300 || response.empty()) {
        throw std::runtime_error("RoValra server details returned HTTP " + std::to_string(status) + ".");
    }
    return response;
}

static std::string findBloxFruitsPublicServer() {
    try {
        const auto servers = nlohmann::json::parse(winHttpRobloxRequest(
            L"games.roblox.com",
            L"/v1/games/2753915549/servers/Public?sortOrder=Asc&excludeFullGames=true&limit=100"));
        if (!servers.contains("data") || !servers["data"].is_array())
            return R"({"success":false,"error":"No server list was returned."})";
        std::vector<y4hr::matchmaking::PublicServer> candidates;
        for (const auto& server : servers["data"]) {
            if (!server.is_object()) continue;
            const std::string id = server.value("id", std::string{});
            const int playing = server.value("playing", 0);
            const int maxPlayers = server.value("maxPlayers", 0);
            double ping = 0.0;
            bool hasPing = false;
            const auto pingValue = server.find("ping");
            if (pingValue != server.end() && pingValue->is_number()) {
                const double value = pingValue->get<double>();
                if (std::isfinite(value) && value > 0.0 && value <= 10000.0) {
                    ping = value;
                    hasPing = true;
                }
            }
            double fps = 0.0;
            bool hasFps = false;
            const auto fpsValue = server.find("fps");
            if (fpsValue != server.end() && fpsValue->is_number()) {
                const double value = fpsValue->get<double>();
                if (std::isfinite(value) && value > 0.0 && value <= 1000.0) {
                    fps = value;
                    hasFps = true;
                }
            }
            candidates.push_back({id, playing, maxPlayers, ping, fps, hasPing, hasFps});
        }
        const auto best = y4hr::matchmaking::selectBestPublicServer(candidates);
        if (best) {
            nlohmann::json result{
                {"success", true}, {"jobId", best->jobId},
                {"playing", best->playing}, {"maxPlayers", best->maxPlayers},
                {"ping", best->hasPing ? best->pingMs : 0.0},
                {"fps", best->hasFps ? best->fps : 0.0},
                {"region", "Unknown region"}, {"regionSource", ""},
                {"uptimeSeconds", nullptr}, {"uptimeIsEstimate", true},
                {"selectionMethod", "lowest Roblox-reported ping, then FPS; otherwise least occupied"}
            };
            try {
                const std::wstring detailsPath =
                    L"/v1/servers/details?place_id=2753915549&server_ids=" +
                    std::wstring(best->jobId.begin(), best->jobId.end());
                std::string detailsError;
                const auto details = y4hr::matchmaking::parseRoValraServerDetails(
                    winHttpRovalraServerDetails(detailsPath), best->jobId, detailsError);
                if (!details) throw std::runtime_error(detailsError);
                if (!details->region.empty()) {
                    result["region"] = details->region;
                    result["regionSource"] = "RoValra";
                }
                if (!details->firstSeen.empty()) {
                    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
                    const auto uptime = y4hr::matchmaking::estimateServerUptimeSeconds(
                        details->firstSeen, static_cast<long long>(now));
                    if (uptime) result["uptimeSeconds"] = *uptime;
                }
            } catch (const std::exception& error) {
                result["rovalraError"] = error.what();
            }
            return result.dump();
        }
        return R"({"success":false,"error":"No available public Blox Fruits server was found."})";
    } catch (const std::exception& error) {
        return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
    }
}

struct RobloxServerLogSnapshot {
    struct RpcMessage {
        std::string id;
        y4hr::robloxrpc::Update update;
    };

    std::string jobId;
    std::string placeId;
    std::string universeId;
    std::string datacenterId;
    std::string serverIp;
    bool connected = false;
    std::vector<RpcMessage> rpcMessages;
    bool hasInvalidRpcMessage = false;
};

static RobloxServerLogSnapshot readCurrentRobloxServerLog() {
    RobloxServerLogSnapshot snapshot;
    if (getRunningRobloxExecutables().empty()) return snapshot;

    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    if (!localAppData) return snapshot;
    const fs::path logsDirectory = fs::path(localAppData) / L"Roblox" / L"logs";
    std::error_code ec;
    fs::path newestLog;
    fs::file_time_type newestWriteTime{};
    if (!fs::exists(logsDirectory, ec)) return snapshot;
    for (const auto& entry : fs::directory_iterator(logsDirectory, ec)) {
        if (ec || !entry.is_regular_file(ec)) continue;
        const std::string filename = entry.path().filename().string();
        if (filename.find("_Player_") == std::string::npos ||
            filename.find("_CrashHandler_") != std::string::npos ||
            entry.path().extension() != ".log") continue;
        const auto writeTime = entry.last_write_time(ec);
        if (!ec && (newestLog.empty() || writeTime > newestWriteTime)) {
            newestLog = entry.path();
            newestWriteTime = writeTime;
        }
    }
    if (newestLog.empty()) return snapshot;

    std::ifstream stream(newestLog, std::ios::binary);
    if (!stream) return snapshot;
    stream.seekg(0, std::ios::end);
    const std::streamoff fileSize = static_cast<std::streamoff>(stream.tellg());
    if (fileSize > 512 * 1024) stream.seekg(fileSize - static_cast<std::streamoff>(512 * 1024));
    else stream.seekg(0, std::ios::beg);

    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        constexpr std::string_view rpcMarker = "[BloxstrapRPC]";
        const size_t rpcAt = line.find(rpcMarker);
        if (rpcAt != std::string::npos) {
            size_t messageStart = rpcAt + rpcMarker.size();
            while (messageStart < line.size() &&
                   std::isspace(static_cast<unsigned char>(line[messageStart]))) {
                ++messageStart;
            }
            const std::string message = line.substr(messageStart);
            if (!message.empty() && message.size() <= 4096) {
                std::string error;
                auto update = y4hr::robloxrpc::parseMessage(message, error);
                if (update) {
                    const std::string prefix = line.substr(0, std::min<std::size_t>(rpcAt, 256));
                    snapshot.rpcMessages.push_back({prefix + ":" + message, std::move(*update)});
                    if (snapshot.rpcMessages.size() > 128) snapshot.rpcMessages.erase(snapshot.rpcMessages.begin());
                } else if (!error.empty()) {
                    snapshot.hasInvalidRpcMessage = true;
                }
            } else if (!message.empty()) {
                snapshot.hasInvalidRpcMessage = true;
            }
        }

        constexpr std::string_view joinMarker = "! Joining game '";
        const size_t joinAt = line.find(joinMarker);
        if (joinAt != std::string::npos) {
            snapshot.rpcMessages.clear();
            snapshot.hasInvalidRpcMessage = false;
            const size_t idStart = joinAt + joinMarker.size();
            const size_t idEnd = line.find('\'', idStart);
            const size_t placeAt = idEnd == std::string::npos
                ? std::string::npos : line.find(" place ", idEnd);
            const size_t placeStart = placeAt == std::string::npos ? std::string::npos : placeAt + 7;
            const size_t placeEnd = placeStart == std::string::npos ? std::string::npos : line.find(' ', placeStart);
            snapshot.jobId = idEnd == std::string::npos ? std::string{} : line.substr(idStart, idEnd - idStart);
            snapshot.placeId = placeStart == std::string::npos ? std::string{} :
                line.substr(placeStart, (placeEnd == std::string::npos ? line.size() : placeEnd) - placeStart);
            snapshot.universeId.clear();
            snapshot.datacenterId.clear();
            snapshot.serverIp.clear();
            snapshot.connected = false;
            continue;
        }
        if (snapshot.jobId.empty()) continue;

        const size_t universeAt = line.find("universeid:");
        if (universeAt != std::string::npos) {
            const size_t valueStart = universeAt + 11;
            size_t valueEnd = valueStart;
            while (valueEnd < line.size() && std::isdigit(static_cast<unsigned char>(line[valueEnd]))) ++valueEnd;
            snapshot.universeId = line.substr(valueStart, valueEnd - valueStart);
        }

        const size_t dcAt = line.find("DatacenterId=");
        if (dcAt != std::string::npos) {
            const size_t valueStart = dcAt + 13;
            size_t valueEnd = valueStart;
            while (valueEnd < line.size() && std::isdigit(static_cast<unsigned char>(line[valueEnd]))) ++valueEnd;
            snapshot.datacenterId = line.substr(valueStart, valueEnd - valueStart);
        }

        constexpr std::string_view connectedMarker = "Connected to server at ";
        const size_t connectedAt = line.find(connectedMarker);
        if (connectedAt != std::string::npos) {
            const size_t addressStart = connectedAt + connectedMarker.size();
            const size_t addressEnd = line.find(':', addressStart);
            if (addressEnd != std::string::npos) {
                snapshot.serverIp = line.substr(addressStart, addressEnd - addressStart);
                snapshot.connected = true;
            }
        }
        if (line.find("[onServiceProvider]") != std::string::npos &&
            line.find("isPlayClient=1") != std::string::npos) {
            snapshot.connected = true;
        }
        if (line.find("! Leaving game") != std::string::npos ||
            line.find("Disconnected from server") != std::string::npos) {
            snapshot.connected = false;
        }
    }
    return snapshot;
}

static bool estimateRobloxServerPing(const std::string& serverIp, unsigned long& pingMs) {
    IN_ADDR address{};
    if (InetPtonA(AF_INET, serverIp.c_str(), &address) != 1) return false;
    HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE) return false;

    std::vector<std::uint8_t> replyBuffer(sizeof(ICMP_ECHO_REPLY) + 32);
    std::vector<unsigned long> successfulPings;
    for (int attempt = 0; attempt < 5; ++attempt) {
        const DWORD replies = IcmpSendEcho(
            icmp, address.S_un.S_addr, nullptr, 0, nullptr,
            replyBuffer.data(), static_cast<DWORD>(replyBuffer.size()), 500);
        if (replies > 0) {
            const auto* reply = reinterpret_cast<const ICMP_ECHO_REPLY*>(replyBuffer.data());
            if (reply->Status == IP_SUCCESS && reply->RoundTripTime > 0)
                successfulPings.push_back(reply->RoundTripTime);
        }
        if (attempt < 4) std::this_thread::sleep_for(std::chrono::milliseconds(80));
    }
    IcmpCloseHandle(icmp);
    if (successfulPings.empty()) return false;
    std::sort(successfulPings.begin(), successfulPings.end());
    pingMs = successfulPings[successfulPings.size() / 2];
    return true;
}

static std::string encodeRobloxQueryValue(const std::string& value) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(value.size());
    for (const unsigned char byte : value) {
        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
            (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' ||
            byte == '.' || byte == '~') {
            encoded.push_back(static_cast<char>(byte));
        } else {
            encoded.push_back('%');
            encoded.push_back(hex[byte >> 4]);
            encoded.push_back(hex[byte & 0x0f]);
        }
    }
    return encoded;
}

static bool estimateRobloxPublicServerPing(const std::string& placeId,
                                           const std::string& jobId,
                                           unsigned long& pingMs,
                                           std::string& error) {
    if (placeId.empty() || !std::all_of(placeId.begin(), placeId.end(), [](unsigned char ch) {
            return std::isdigit(ch) != 0;
        })) {
        error = "Roblox did not report a valid place ID for the server.";
        return false;
    }

    std::string cursor;
    std::unordered_set<std::string> visitedCursors;
    for (int page = 0; page < 5; ++page) {
        std::string path = "/v1/games/" + placeId +
            "/servers/Public?sortOrder=Asc&limit=100";
        if (!cursor.empty()) path += "&cursor=" + encodeRobloxQueryValue(cursor);

        nlohmann::json payload;
        try {
            const auto response = winHttpRobloxRequest(L"games.roblox.com",
                std::wstring(path.begin(), path.end()));
            payload = nlohmann::json::parse(response);
        } catch (const std::exception& requestError) {
            error = requestError.what();
            return false;
        }

        if (!payload.contains("data") || !payload["data"].is_array()) {
            error = "Roblox did not return public server ping estimates.";
            return false;
        }
        for (const auto& server : payload["data"]) {
            if (!server.is_object() || server.value("id", std::string{}) != jobId) continue;
            const auto ping = server.find("ping");
            if (ping != server.end() && ping->is_number()) {
                const double value = ping->get<double>();
                if (std::isfinite(value) && value > 0.0 && value <= 10000.0) {
                    pingMs = static_cast<unsigned long>(value + 0.5);
                    return true;
                }
            }
            error = "Roblox did not include a ping estimate for this server.";
            return false;
        }

        const auto nextCursor = payload.find("nextPageCursor");
        if (nextCursor == payload.end() || !nextCursor->is_string()) break;
        cursor = nextCursor->get<std::string>();
        if (cursor.empty() || !visitedCursors.insert(cursor).second) break;
    }
    error = "Roblox's public server list did not include this server.";
    return false;
}

static nlohmann::json lookupRobloxServerLocation(const std::string& serverIp) {
    IN_ADDR address{};
    if (InetPtonA(AF_INET, serverIp.c_str(), &address) != 1)
        throw std::runtime_error("Roblox did not report a valid public server address.");
    HINTERNET session = WinHttpOpen(L"Y4hrware Server Location/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) throw std::runtime_error("Could not initialize the server location lookup.");
    WinHttpSetTimeouts(session, 2500, 2500, 2500, 2500);
    HINTERNET connection = WinHttpConnect(session, L"ipwho.is", INTERNET_DEFAULT_HTTPS_PORT, 0);
    const std::wstring path = L"/" + std::wstring(serverIp.begin(), serverIp.end());
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (!request || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr)) {
        if (request) WinHttpCloseHandle(request);
        if (connection) WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        throw std::runtime_error("The server location service did not answer.");
    }
    DWORD status = 0, statusSize = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    std::string response;
    DWORD available = 0;
    while (response.size() < 32768 && WinHttpQueryDataAvailable(request, &available) && available > 0) {
        const size_t oldSize = response.size();
        const size_t remaining = 32768 - oldSize;
        response.resize(oldSize + (std::min)(remaining, static_cast<size_t>(available)));
        DWORD read = 0;
        if (!WinHttpReadData(request, response.data() + oldSize,
            static_cast<DWORD>(response.size() - oldSize), &read)) break;
        response.resize(oldSize + read);
    }
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (status < 200 || status >= 300 || response.empty())
        throw std::runtime_error("The server location service returned an invalid response.");
    const auto payload = nlohmann::json::parse(response);
    if (!payload.value("success", false))
        throw std::runtime_error("The server location could not be estimated.");
    std::string location;
    for (const char* field : {"city", "region", "country"}) {
        const std::string value = payload.value(field, std::string{});
        if (!value.empty() && (location.empty() || location.find(value) == std::string::npos)) {
            if (!location.empty()) location += ", ";
            location += value;
        }
    }
    if (location.empty()) throw std::runtime_error("The server location was not included in the response.");
    return {{"location", location}};
}

static nlohmann::json collectRobloxServerDetails(const RobloxServerLogSnapshot& snapshot) {
    nlohmann::json result{
        {"success", true}, {"jobId", snapshot.jobId}, {"placeId", snapshot.placeId},
        {"datacenterId", snapshot.datacenterId}, {"location", "Unknown location"},
        {"locationError", ""}, {"pingMs", nullptr}, {"pingSource", ""}, {"pingError", ""}
    };
    try {
        const auto location = lookupRobloxServerLocation(snapshot.serverIp);
        result["location"] = location.value("location", "Unknown location");
    } catch (const std::exception& error) {
        result["locationError"] = error.what();
    }
    unsigned long pingMs = 0;
    std::string pingError;
    if (estimateRobloxPublicServerPing(snapshot.placeId, snapshot.jobId, pingMs, pingError)) {
        result["pingMs"] = pingMs;
        result["pingSource"] = "Roblox estimate";
    } else if (estimateRobloxServerPing(snapshot.serverIp, pingMs)) {
        result["pingMs"] = pingMs;
        result["pingSource"] = "network estimate";
    } else {
        result["pingError"] = pingError.empty()
            ? "Roblox did not provide a ping estimate and the game server did not respond to network ping."
            : pingError + " The game server also did not respond to network ping.";
    }
    return result;
}

struct RobloxServerDetailsCache {
    std::mutex mutex;
    std::unordered_set<std::string> pending;
    std::unordered_map<std::string, nlohmann::json> results;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> resultTimes;
};

static std::string queueRobloxServerDetails(const std::string& requestedJobId) {
    const auto snapshot = readCurrentRobloxServerLog();
    if (!snapshot.connected || snapshot.jobId != requestedJobId) {
        return nlohmann::json({{"success", false}, {"error", "Roblox has not connected to that server yet."}}).dump();
    }
    static const auto sharedCache = std::make_shared<RobloxServerDetailsCache>();
    const auto cache = sharedCache;
    {
        std::lock_guard<std::mutex> lock(cache->mutex);
        auto result = cache->results.find(requestedJobId);
        if (result != cache->results.end()) {
            const auto ping = result->second.find("pingMs");
            const bool hasPing = ping != result->second.end() && ping->is_number() &&
                ping->get<double>() > 0.0;
            const auto resultTime = cache->resultTimes.find(requestedJobId);
            const bool retryableResultExpired = !hasPing &&
                resultTime != cache->resultTimes.end() &&
                std::chrono::steady_clock::now() - resultTime->second >= std::chrono::seconds(15);
            if (!retryableResultExpired) return result->second.dump();
            cache->results.erase(result);
            cache->resultTimes.erase(requestedJobId);
        }
        if (cache->pending.find(requestedJobId) != cache->pending.end()) {
            return nlohmann::json({{"success", true}, {"pending", true}, {"jobId", requestedJobId}}).dump();
        }
        cache->pending.insert(requestedJobId);
    }
    try {
        std::thread([cache, snapshot, requestedJobId] {
            nlohmann::json result;
            try {
                result = collectRobloxServerDetails(snapshot);
            } catch (const std::exception& error) {
                result = nlohmann::json({
                    {"success", false}, {"jobId", requestedJobId}, {"error", error.what()}
                });
            }
            std::lock_guard<std::mutex> lock(cache->mutex);
            cache->pending.erase(requestedJobId);
            cache->results[requestedJobId] = std::move(result);
            cache->resultTimes[requestedJobId] = std::chrono::steady_clock::now();
            while (cache->results.size() > 8) {
                const auto oldest = cache->results.begin()->first;
                cache->results.erase(oldest);
                cache->resultTimes.erase(oldest);
            }
        }).detach();
    } catch (const std::exception& error) {
        std::lock_guard<std::mutex> lock(cache->mutex);
        cache->pending.erase(requestedJobId);
        return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
    }
    return nlohmann::json({{"success", true}, {"pending", true}, {"jobId", requestedJobId}}).dump();
}

static std::string winHttpGetRobloxLiveVersion() {
    try {
        return winHttpGetRobloxLiveVersionFromHost(L"clientsettings.roblox.com");
    } catch (...) {
        return winHttpGetRobloxLiveVersionFromHost(L"clientsettingscdn.roblox.com");
    }
}

static std::string currentRobloxLiveVersionId() {
    try {
        const auto payload = nlohmann::json::parse(winHttpGetRobloxLiveVersion());
        return payload.value("clientVersionUpload", std::string{});
    } catch (...) {
        return {};
    }
}

static std::string buildRobloxVersionsJson() {
    nlohmann::json result;
    result["success"] = true;
    result["liveVersion"] = "";
    result["liveClientVersion"] = "";
    try {
        const auto live = nlohmann::json::parse(winHttpGetRobloxLiveVersion());
        result["liveVersion"] = live.value("clientVersionUpload", std::string{});
        result["liveClientVersion"] = live.value("version", std::string{});
        if (result["liveVersion"].get<std::string>().empty()) {
            throw std::runtime_error("Roblox live version identifier is missing.");
        }
    } catch (const std::exception& error) {
        result["success"] = false;
        result["error"] = error.what();
    }

    const auto versions = detectInstalledRobloxVersions();
    const std::string liveVersion = result["liveVersion"].get<std::string>();
    bool liveInstalled = false;
    bool liveActive = false;
    bool anyActive = false;
    std::string liveDisplayVersion;
    result["versions"] = nlohmann::json::array();
    for (const auto& version : versions) {
        const bool isLive = !liveVersion.empty() && version.id == liveVersion;
        if (isLive) liveDisplayVersion = version.displayVersion;
        liveInstalled = liveInstalled || isLive;
        liveActive = liveActive || (isLive && version.active);
        anyActive = anyActive || version.active;
        result["versions"].push_back({
            {"id", version.id},
            {"displayVersion", version.displayVersion},
            {"path", version.directory.u8string()},
            {"lastUsedMs", version.lastUsedMs},
            {"active", version.active},
            {"live", isLive}
        });
    }
    result["liveInstalled"] = liveInstalled;
    result["liveDisplayVersion"] = liveDisplayVersion;
    result["anyActive"] = anyActive;
    result["liveActive"] = liveActive;
    if (!result["success"].get<bool>()) result["status"] = "unknown";
    else if (!liveInstalled) result["status"] = "missing";
    else if (liveActive) result["status"] = "ok";
    else if (anyActive) result["status"] = "wrong_version";
    else result["status"] = "not_running";
    return result.dump();
}

// Use the Windows Shell thumbnail provider first. This supports the codecs for
// which Windows has a thumbnail handler and avoids requiring ffmpeg in PATH.
static bool tryGenerateThumbnailWithWindowsShell(const std::filesystem::path& input, const std::filesystem::path& output) {
#ifdef _WIN32
    HRESULT initResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool shouldUninitialize = SUCCEEDED(initResult);
    IShellItem* item = nullptr;
    IShellItemImageFactory* factory = nullptr;
    HBITMAP bitmap = nullptr;
    bool success = false;
    try {
        std::wstring inputWide = input.wstring();
        if (SUCCEEDED(SHCreateItemFromParsingName(inputWide.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
            SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&factory)))) {
            SIZE size{320, 180};
            if (SUCCEEDED(factory->GetImage(size, SIIGBF_BIGGERSIZEOK | SIIGBF_THUMBNAILONLY, &bitmap)) && bitmap) {
                ULONG_PTR token = 0;
                Gdiplus::GdiplusStartupInput startupInput;
                if (Gdiplus::GdiplusStartup(&token, &startupInput, nullptr) == Gdiplus::Ok) {
                    UINT count = 0, bytes = 0;
                    Gdiplus::GetImageEncodersSize(&count, &bytes);
                    std::vector<unsigned char> buffer(bytes);
                    auto* encoders = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
                    CLSID jpegClsid{};
                    bool found = false;
                    if (Gdiplus::GetImageEncoders(count, bytes, encoders) == Gdiplus::Ok) {
                        for (UINT i = 0; i < count; ++i) {
                            if (encoders[i].MimeType && std::wcscmp(encoders[i].MimeType, L"image/jpeg") == 0) {
                                jpegClsid = encoders[i].Clsid;
                                found = true;
                                break;
                            }
                        }
                    }
                    if (found) {
                        Gdiplus::Bitmap image(bitmap, nullptr);
                        success = image.Save(output.wstring().c_str(), &jpegClsid, nullptr) == Gdiplus::Ok;
                    }
                    Gdiplus::GdiplusShutdown(token);
                }
            }
        }
    } catch (...) {
        success = false;
    }
    if (bitmap) DeleteObject(bitmap);
    if (factory) factory->Release();
    if (item) item->Release();
    if (shouldUninitialize) CoUninitialize();
    return success && std::filesystem::exists(output);
#else
    (void)input; (void)output;
    return false;
#endif
}

// Try to run ffmpeg to create a thumbnail. Returns true if thumbnail produced.
static bool tryGenerateThumbnailWithFfmpeg(const std::filesystem::path& input, const std::filesystem::path& output) {
    try {
        std::ostringstream cmd;
#ifdef _WIN32
        // on Windows redirect stderr to NUL
        std::filesystem::path bundled = std::filesystem::path(exeDirectory()) / "ffmpeg.exe";
        std::string executable = std::filesystem::exists(bundled) ? ("\"" + bundled.string() + "\"") : "ffmpeg";
        cmd << executable << " -y -ss 00:00:01 -i \"" << input.string() << "\" -vframes 1 -vf \"scale=320:-1\" \"" << output.string() << "\" >NUL 2>&1";
#else
        cmd << "ffmpeg -y -ss 00:00:01 -i '" << input.string() << "' -vframes 1 -vf 'scale=320:-1' '" << output.string() << "' >/dev/null 2>&1";
#endif
        int rc = std::system(cmd.str().c_str());
        return rc == 0 && std::filesystem::exists(output);
    } catch (...) {
        return false;
    }
}

// Generate thumbnail for common video extensions. Returns true on success.
static bool generateThumbnailIfVideo(const std::filesystem::path& input, const std::filesystem::path& output) {
    std::string ext = input.extension().string();
    for (char &c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext != ".mp4" && ext != ".mkv" && ext != ".webm" && ext != ".mov" && ext != ".avi") return false;
    if (tryGenerateThumbnailWithWindowsShell(input, output)) return true;
    if (tryGenerateThumbnailWithFfmpeg(input, output)) return true;
    return false;
}

static bool isClipVideoFile(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".mp4" || ext == ".mkv" || ext == ".webm" || ext == ".mov" ||
           ext == ".avi" || ext == ".m4v" || ext == ".wmv";
}

static bool isClipPathInsideRoot(const fs::path& candidate, const fs::path& root) {
    std::error_code ec;
    const fs::path canonicalCandidate = fs::weakly_canonical(candidate, ec);
    if (ec) return false;
    const fs::path canonicalRoot = fs::weakly_canonical(root, ec);
    if (ec) return false;
    auto candidatePart = canonicalCandidate.begin();
    for (auto rootPart = canonicalRoot.begin(); rootPart != canonicalRoot.end(); ++rootPart, ++candidatePart) {
        if (candidatePart == canonicalCandidate.end() || *candidatePart != *rootPart) return false;
    }
    return true;
}

struct ClipImportJob {
    std::atomic<int> total{0};
    std::atomic<int> completed{0};
    std::atomic<bool> finished{false};
    std::atomic<bool> failed{false};
    std::mutex messageMutex;
    std::string message;
};

struct ClipShareJob {
    std::atomic<int> progress{0};
    std::atomic<bool> finished{false};
    std::atomic<bool> failed{false};
    std::mutex resultMutex;
    std::string message;
    std::string url;
};

#ifdef _WIN32
static bool uploadClipToCloudinary(
    const fs::path& clipPath,
    const std::string& cloudName,
    const std::string& apiKey,
    const std::string& publicId,
    const std::string& timestamp,
    const std::string& signature,
    const std::shared_ptr<ClipShareJob>& job) {
    std::ifstream input(clipPath, std::ios::binary);
    std::error_code ec;
    const auto fileBytes = fs::file_size(clipPath, ec);
    if (!input || ec || fileBytes == 0 || fileBytes > 100ULL * 1024ULL * 1024ULL) {
        std::lock_guard<std::mutex> lock(job->resultMutex);
        job->message = "Clip must be between 1 byte and 100 MB.";
        return false;
    }

    const std::string boundary = "----Y4hrware" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    auto field = [&boundary](const std::string& name, const std::string& value) {
        return "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + name +
               "\"\r\n\r\n" + value + "\r\n";
    };
    std::string prefix;
    prefix += field("api_key", apiKey);
    prefix += field("timestamp", timestamp);
    prefix += field("public_id", publicId);
    prefix += field("signature", signature);
    std::string safeFilename = clipPath.filename().string();
    for (char& c : safeFilename) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_')) c = '_';
    }
    prefix += "--" + boundary + "\r\n";
    prefix += "Content-Disposition: form-data; name=\"file\"; filename=\"" + safeFilename + "\"\r\n";
    prefix += "Content-Type: video/mp4\r\n\r\n";
    const std::string suffix = "\r\n--" + boundary + "--\r\n";
    const uint64_t totalBytes64 = prefix.size() + fileBytes + suffix.size();
    if (totalBytes64 > MAXDWORD) {
        std::lock_guard<std::mutex> lock(job->resultMutex);
        job->message = "Clip is too large to upload.";
        return false;
    }

    HINTERNET session = WinHttpOpen(
        L"Y4hrware Clip Share/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 10000, 10000, 300000, 300000);
    HINTERNET connection = WinHttpConnect(session, L"api.cloudinary.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    const std::wstring requestPath =
        L"/v1_1/" + std::wstring(cloudName.begin(), cloudName.end()) + L"/video/upload";
    HINTERNET request = connection ? WinHttpOpenRequest(
        connection, L"POST", requestPath.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    const std::wstring headers =
        L"Content-Type: multipart/form-data; boundary=" + std::wstring(boundary.begin(), boundary.end()) + L"\r\n";

    bool success = request && WinHttpSendRequest(
        request, headers.c_str(), static_cast<DWORD>(headers.size()),
        WINHTTP_NO_REQUEST_DATA, 0, static_cast<DWORD>(totalBytes64), 0);
    auto writeBytes = [&](const void* data, DWORD size) {
        DWORD written = 0;
        return success && WinHttpWriteData(request, data, size, &written) && written == size;
    };
    if (success) success = writeBytes(prefix.data(), static_cast<DWORD>(prefix.size()));

    std::vector<char> buffer(256 * 1024);
    uint64_t uploaded = 0;
    while (success && input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count <= 0) break;
        success = writeBytes(buffer.data(), static_cast<DWORD>(count));
        uploaded += static_cast<uint64_t>(count);
        job->progress = static_cast<int>((uploaded * 95ULL) / fileBytes);
    }
    if (success) success = writeBytes(suffix.data(), static_cast<DWORD>(suffix.size()));
    if (success) success = WinHttpReceiveResponse(request, nullptr);

    DWORD status = 0, statusSize = sizeof(status);
    if (success) {
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    }
    std::string response;
    DWORD available = 0;
    while (success && WinHttpQueryDataAvailable(request, &available) && available > 0) {
        const size_t offset = response.size();
        response.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(request, response.data() + offset, available, &read)) break;
        response.resize(offset + read);
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);

    std::string secureUrl;
    jsonExtractString(response, "secure_url", secureUrl);
    if (!success || status < 200 || status >= 300 ||
        secureUrl.rfind("https://res.cloudinary.com/", 0) != 0) {
        std::string cloudError;
        jsonExtractString(response, "message", cloudError);
        std::lock_guard<std::mutex> lock(job->resultMutex);
        job->message = cloudError.empty() ? "Cloudinary upload failed." : cloudError;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(job->resultMutex);
        job->url = secureUrl;
        job->message = "Clip uploaded.";
    }
    job->progress = 100;
    return true;
}
#endif

static std::string sha256UpdateFile(const fs::path& path) {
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
        return {};
    }
    object.resize(objectSize);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectSize, nullptr, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return {};
    }
    char buffer[64 * 1024];
    while (input) {
        input.read(buffer, sizeof(buffer));
        const auto count = input.gcount();
        if (count > 0 && BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer),
                                       static_cast<ULONG>(count), 0) < 0) {
            BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(algorithm, 0);
            return {};
        }
    }
    const bool ok = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return {};
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (unsigned char byte : digest) output << std::setw(2) << static_cast<unsigned>(byte);
    return output.str();
}

static bool downloadTrustedUpdate(
    const std::string& url,
    const fs::path& destination,
    const std::function<void(std::uint64_t, std::uint64_t)>& progress = {}) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)url;
    (void)destination;
    (void)progress;
    return false;
#else
    if (url.rfind(kTrustedUpdatePrefix, 0) != 0) return false;
    const std::string relative = url.substr(std::strlen("https://y4hrware.vercel.app"));
    const std::wstring requestPath(relative.begin(), relative.end());
    HINTERNET session = WinHttpOpen(L"Y4hrware Auto Update/2.2",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 5000, 5000, 15000, 30000);
    HINTERNET connection = WinHttpConnect(session, kUpdateHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", requestPath.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    const BOOL sent = request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    DWORD status = 0;
    bool success = sent && WinHttpReceiveResponse(request, nullptr);
    if (success) {
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        success = status >= 200 && status < 300;
    }
    DWORD contentLength = 0;
    if (success) {
        DWORD contentLengthSize = sizeof(contentLength);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &contentLength, &contentLengthSize, WINHTTP_NO_HEADER_INDEX);
    }
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    success = success && static_cast<bool>(output);
    DWORD available = 0;
    std::uint64_t downloaded = 0;
    constexpr std::uint64_t maxUpdateBytes = 64ULL * 1024ULL * 1024ULL;
    if (contentLength > maxUpdateBytes) success = false;
    std::vector<char> buffer;
    while (success && WinHttpQueryDataAvailable(request, &available) && available > 0) {
        if (downloaded + available > maxUpdateBytes) {
            success = false;
            break;
        }
        buffer.resize(available);
        DWORD read = 0;
        if (!WinHttpReadData(request, buffer.data(), available, &read)) {
            success = false;
            break;
        }
        output.write(buffer.data(), read);
        success = static_cast<bool>(output);
        downloaded += read;
        if (progress) progress(downloaded, contentLength);
    }
    output.close();
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (!success) {
        std::error_code ignored;
        fs::remove(destination, ignored);
    }
    return success;
#endif
}

static bool isVersionNewer(const std::string& remote, const std::string& local) {
    return y4h_update_security::isSemanticVersionNewer(remote, local);
}

static bool applyAppUpdateMode() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    const bool requested = argc >= 6 && std::wstring(argv[1]) == L"--apply-app-update";
    if (!requested) {
        LocalFree(argv);
        return false;
    }
#ifdef Y4H_DISABLE_AUTO_UPDATE
    LocalFree(argv);
    return true;
#endif
    const fs::path source = fs::path(argv[0]);
    const fs::path target = fs::path(argv[2]);
    const DWORD parentPid = static_cast<DWORD>(std::wcstoul(argv[3], nullptr, 10));
    const std::wstring expectedHashWide(argv[4]);
    const std::wstring installedVersionWide(argv[5]);
    const bool expectedHashIsAscii = std::all_of(expectedHashWide.begin(), expectedHashWide.end(),
        [](wchar_t character) { return character >= 0 && character <= 0x7f; });
    const bool installedVersionIsAscii = std::all_of(installedVersionWide.begin(),
        installedVersionWide.end(), [](wchar_t character) {
            return character >= 0 && character <= 0x7f;
        });
    std::string expectedHash;
    std::string installedVersion;
    if (expectedHashIsAscii) {
        expectedHash.reserve(expectedHashWide.size());
        for (wchar_t character : expectedHashWide)
            expectedHash.push_back(static_cast<char>(character));
    }
    if (installedVersionIsAscii) {
        installedVersion.reserve(installedVersionWide.size());
        for (wchar_t character : installedVersionWide)
            installedVersion.push_back(static_cast<char>(character));
    }
    LocalFree(argv);
    std::array<std::uint64_t, 3> parsedInstalledVersion{};
    if (!expectedHashIsAscii || !installedVersionIsAscii ||
        !y4h_update_security::parseSemanticVersion(installedVersion, parsedInstalledVersion)) {
        MessageBoxW(nullptr, L"The signed update hash or version is invalid.",
                    L"Y4hrware Update", MB_OK | MB_ICONERROR);
        return true;
    }
#ifdef Y4H_CLIP_MANAGER_ONLY
    constexpr const wchar_t* expectedExecutableName = L"Y4hrware Clip.exe";
#elif defined(Y4H_APP_PROFILE_STANDALONE)
    std::wstring expectedExecutableName;
    for (const char* character = y4h_current_app_profile::executableName; *character; ++character)
        expectedExecutableName.push_back(static_cast<wchar_t>(*character));
#else
    constexpr const wchar_t* expectedExecutableName = L"Y4hrware.exe";
#endif
#if defined(Y4H_APP_PROFILE_STANDALONE)
    if (_wcsicmp(target.filename().c_str(), expectedExecutableName.c_str()) != 0) return true;
#else
    if (_wcsicmp(target.filename().c_str(), expectedExecutableName) != 0) return true;
#endif
    const std::string sourceHash = sha256UpdateFile(source);
    if (expectedHash.size() != 64 || sourceHash.empty() ||
        _stricmp(sourceHash.c_str(), expectedHash.c_str()) != 0) {
        MessageBoxW(nullptr, L"The signed update package failed integrity verification.",
                    L"Y4hrware Update", MB_OK | MB_ICONERROR);
        return true;
    }
    if (parentPid) {
        HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
        if (parent) {
            // WebView2 and the background workers can take a little while to
            // release the executable during shutdown. Never try to overwrite
            // the application while its previous process is still alive.
            const DWORD waitResult = WaitForSingleObject(parent, 60000);
            CloseHandle(parent);
            if (waitResult == WAIT_TIMEOUT) {
                MessageBoxW(nullptr, L"Y4hrware did not close in time. Use Force Update in the launcher.",
                            L"Y4hrware Update", MB_OK | MB_ICONERROR);
                return true;
            }
        }
    }
    bool replaced = false;
    std::error_code error;
    const fs::path stagedTarget = target.wstring() + L".new";
    fs::remove(stagedTarget, error);
    for (int attempt = 0; attempt < 30 && !replaced; ++attempt) {
        error.clear();
        fs::copy_file(source, stagedTarget, fs::copy_options::overwrite_existing, error);
        const bool verified = !error && fs::exists(stagedTarget) &&
                              sha256UpdateFile(source) == sha256UpdateFile(stagedTarget);
        replaced = verified && MoveFileExW(stagedTarget.c_str(), target.c_str(),
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!replaced) Sleep(500);
    }
    if (!replaced) {
        fs::remove(stagedTarget, error);
        MessageBoxW(nullptr, L"Y4hrware could not replace the previous executable. Use Force Update in the launcher.",
                    L"Y4hrware Update", MB_OK | MB_ICONERROR);
        return true;
    }
    {
        std::ofstream versionFile(target.parent_path() / "version.txt", std::ios::trunc);
        versionFile << installedVersion;
        if (!versionFile.good())
            appendStartupLog("update helper could not update version.txt; executable version resource remains authoritative");
    }
    const auto relaunched = reinterpret_cast<INT_PTR>(ShellExecuteW(
        nullptr, L"open", target.c_str(), nullptr, target.parent_path().c_str(), SW_SHOWNORMAL)) > 32;
    if (!relaunched) {
        MessageBoxW(nullptr, L"The update was installed, but Y4hrware could not restart automatically. Please open it manually.",
                    L"Y4hrware Update", MB_OK | MB_ICONWARNING);
    }
    MoveFileExW(source.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    return true;
}

static bool downloadAndStartAppUpdate(const std::function<void(int, const std::string&)>& progress = {}) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)progress;
    return false;
#else
    // Only the canonical installed application may replace itself. Preview,
    // development and renamed builds intentionally use a different filename;
    // treating their different hash as a same-version repair would make them
    // close while the update helper refuses the non-canonical target.
    wchar_t currentExecutable[MAX_PATH]{};
#ifdef Y4H_CLIP_MANAGER_ONLY
    constexpr const wchar_t* expectedExecutableName = L"Y4hrware Clip.exe";
    constexpr const char* manifestUrlField = "clipExe";
    constexpr const char* manifestHashField = "clipSha256";
    constexpr const char* updateLabel = "Y4hrware Clip";
#elif defined(Y4H_APP_PROFILE_STANDALONE)
    std::wstring expectedExecutableName;
    for (const char* character = y4h_current_app_profile::executableName; *character; ++character)
        expectedExecutableName.push_back(static_cast<wchar_t>(*character));
    const char* manifestUrlField = nullptr;
    const char* manifestHashField = nullptr;
    const char* updateLabel = y4h_current_app_profile::displayName;
#else
    constexpr const wchar_t* expectedExecutableName = L"Y4hrware.exe";
    constexpr const char* manifestUrlField = "y4hrwareExe";
    constexpr const char* manifestHashField = "sha256";
    constexpr const char* updateLabel = "Y4hrware";
#endif
    if (!GetModuleFileNameW(nullptr, currentExecutable, MAX_PATH) ||
#ifdef Y4H_APP_PROFILE_STANDALONE
        _wcsicmp(fs::path(currentExecutable).filename().c_str(), expectedExecutableName.c_str()) != 0) {
#else
        _wcsicmp(fs::path(currentExecutable).filename().c_str(), expectedExecutableName) != 0) {
#endif
        return false;
    }
    const fs::path currentPath(currentExecutable);
    auto logDecision = [&](const std::string& remoteVersion, const std::string& installedHash,
        const std::string& expectedHash, const std::string& decision,
        const std::string& reason) {
        appendStartupLog("update decision: app=" + std::string(updateLabel) +
            " installedVersion=" + kY4hrwareVersion +
            " installedVersionSource=Y4H_APP_VERSION compile definition from apps/apps.json"
            " marker=" + std::string(kY4hrwareVersionMarker) +
            " fileVersionResource=" + getWindowsFileVersion(currentPath) +
            " remoteVersion=" + remoteVersion +
            " installedHash=" + (installedHash.empty() ? "unavailable" : installedHash) +
            " expectedHash=" + (expectedHash.empty() ? "unavailable" : expectedHash) +
            " decision=" + decision + " reason=" + reason);
    };

    const fs::path manifestPath = fs::temp_directory_path() /
        ("y4hrware-manifest-" + std::to_string(GetCurrentProcessId()) + ".json");
    const fs::path pendingPath = fs::temp_directory_path() /
        ("y4hrware-app-" + std::to_string(GetCurrentProcessId()) + ".update.exe");
    std::error_code ignored;
    fs::remove(manifestPath, ignored);
    fs::remove(pendingPath, ignored);
    if (!downloadTrustedUpdate(std::string(kTrustedUpdatePrefix) + "latest.json", manifestPath)) {
        logDecision("unknown", sha256UpdateFile(currentPath), "", "skip", "manifest download failed");
        return false;
    }
    std::ifstream input(manifestPath, std::ios::binary);
    std::ostringstream content;
    content << input.rdbuf();
    fs::remove(manifestPath, ignored);
    try {
        const auto manifest = nlohmann::json::parse(content.str());
        const fs::path current(currentExecutable);
        std::string version;
        std::string url;
        std::string expectedHash;
        std::string rollbackFromVersion;
#ifdef Y4H_APP_PROFILE_STANDALONE
        const auto profileEntry = manifest.find(y4h_current_app_profile::id);
        if (profileEntry == manifest.end() || !profileEntry->is_object()) return false;
        version = profileEntry->value("version", std::string{});
        url = profileEntry->value("exe", std::string{});
        expectedHash = profileEntry->value("sha256", std::string{});
        const std::string profileSignatureAlgorithm =
            profileEntry->value("signatureAlgorithm", std::string{});
        const std::string profileSignature =
            profileEntry->value("signature", std::string{});
        const bool validProfileUpdate = std::string_view(y4h_current_app_profile::id) == "macro"
            ? y4h_update_security::validMacroManifest(version, url, expectedHash,
                profileSignatureAlgorithm, profileSignature)
            : y4h_update_security::validProfileManifest(y4h_current_app_profile::id,
                y4h_current_app_profile::updateAssetName, version, url, expectedHash,
                profileSignatureAlgorithm, profileSignature);
        if (!validProfileUpdate) {
            logDecision(version, sha256UpdateFile(current), expectedHash, "skip",
                "standalone app signature invalid");
            return false;
        }
#else
        version = manifest.value("version", std::string{});
        if (manifestUrlField && std::string_view(manifestUrlField) == "clipExe")
            version = manifest.value("clipVersion", version);
        url = manifest.value(manifestUrlField, std::string{});
        expectedHash = manifest.value(manifestHashField, std::string{});
        rollbackFromVersion = manifest.value("rollbackFromVersion", std::string{});
        const std::string payload = y4h_update_security::canonicalPayload(
            manifest.value("version", std::string{}), manifest.value("y4hrwareExe", std::string{}),
            manifest.value("sha256", std::string{}), manifest.value("clipExe", std::string{}),
            manifest.value("clipSha256", std::string{}), manifest.value("launcherVersion", std::string{}),
            manifest.value("launcherExe", std::string{}), manifest.value("launcherSha256", std::string{}),
            rollbackFromVersion);
        if (!y4h_update_security::verifyManifestSignature(payload,
                manifest.value("signatureAlgorithm", std::string{}),
                manifest.value("signature", std::string{}))) {
            logDecision(version, sha256UpdateFile(current), expectedHash, "skip",
                "core manifest signature invalid");
            return false;
        }
        if (manifestUrlField && std::string_view(manifestUrlField) == "clipExe" &&
            manifest.contains("clipVersion") &&
            !y4h_update_security::validClipManifest(
                manifest.value("clipVersion", std::string{}),
                manifest.value("clipExe", std::string{}),
                manifest.value("clipSha256", std::string{}),
                manifest.value("clipVersionSignatureAlgorithm", std::string{}),
                manifest.value("clipVersionSignature", std::string{}))) {
            logDecision(version, sha256UpdateFile(current), expectedHash, "skip",
                "Clip version signature invalid");
            return false;
        }
#endif
        if (manifestUrlField && std::string_view(manifestUrlField) == "y4hrwareExe") {
            const std::string workerUrl = manifest.value("assetProxyExe", std::string{});
            const std::string workerHash = manifest.value("assetProxySha256", std::string{});
            const std::string workerAlgorithm =
                manifest.value("assetProxySignatureAlgorithm", std::string{});
            const std::string workerSignature =
                manifest.value("assetProxySignature", std::string{});
            const bool hasWorkerManifest = !workerUrl.empty() || !workerHash.empty() ||
                !workerSignature.empty() || !workerAlgorithm.empty();
            if ((!isVersionNewer("4.1.19", version) && !hasWorkerManifest) ||
                (hasWorkerManifest && !y4h_update_security::validAssetProxyManifest(
                    version, workerUrl, workerHash, workerAlgorithm, workerSignature))) return false;

            if (hasWorkerManifest) {
                const fs::path workerPath = current.parent_path() /
                    ("y4hrware-asset-proxy-" + version + ".exe");
                const fs::path workerPending = workerPath.string() + ".download-" +
                    std::to_string(GetCurrentProcessId());
                std::string installedWorkerHash = fs::exists(workerPath)
                    ? sha256UpdateFile(workerPath) : std::string{};
                std::transform(installedWorkerHash.begin(), installedWorkerHash.end(),
                    installedWorkerHash.begin(), [](unsigned char value) {
                        return static_cast<char>(std::tolower(value));
                    });
                std::string normalizedWorkerHash = workerHash;
                std::transform(normalizedWorkerHash.begin(), normalizedWorkerHash.end(),
                    normalizedWorkerHash.begin(), [](unsigned char value) {
                        return static_cast<char>(std::tolower(value));
                    });
                if (installedWorkerHash != normalizedWorkerHash) {
                    if (fs::exists(workerPath)) return false;
                    fs::remove(workerPending, ignored);
                    const std::string workerDownloadUrl = workerUrl + "?version=" + version +
                        "&sha=" + workerHash;
                    if (!downloadTrustedUpdate(workerDownloadUrl, workerPending)) {
                        fs::remove(workerPending, ignored);
                        return false;
                    }
                    std::string downloadedWorkerHash = sha256UpdateFile(workerPending);
                    std::transform(downloadedWorkerHash.begin(), downloadedWorkerHash.end(),
                        downloadedWorkerHash.begin(), [](unsigned char value) {
                            return static_cast<char>(std::tolower(value));
                        });
                    if (downloadedWorkerHash != normalizedWorkerHash) {
                        fs::remove(workerPending, ignored);
                        return false;
                    }
                    std::error_code workerError;
                    fs::rename(workerPending, workerPath, workerError);
                    if (workerError) {
                        fs::remove(workerPending, ignored);
                        return false;
                    }
                }
            }
        }
        std::transform(expectedHash.begin(), expectedHash.end(), expectedHash.begin(),
            [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
#ifdef Y4H_APP_PROFILE_STANDALONE
        const std::string expectedAssetUrl = std::string(kTrustedUpdatePrefix) +
            y4h_current_app_profile::updateAssetName;
#else
        const std::string expectedAssetUrl = std::string(kTrustedUpdatePrefix) +
            (manifestUrlField && std::string_view(manifestUrlField) == "clipExe"
                ? "y4hrware-clip.exe" : "y4hrware.exe");
#endif
        if (url != expectedAssetUrl || expectedHash.size() != 64) {
            logDecision(version, sha256UpdateFile(current), expectedHash, "skip",
                "asset URL or expected hash invalid");
            return false;
        }
        const std::string installedHash = sha256UpdateFile(current);
        const bool shouldUpdate = y4h_update_security::shouldInstallVersion(
            version, kY4hrwareVersion, installedHash, expectedHash);
        const std::string reason = !installedHash.empty() &&
                _stricmp(installedHash.c_str(), expectedHash.c_str()) == 0
            ? "installed executable already matches manifest hash"
            : isVersionNewer(version, kY4hrwareVersion)
                ? "remote version is strictly newer"
                : "remote version is not strictly newer";
        logDecision(version, installedHash, expectedHash,
            shouldUpdate ? "update" : "skip", reason);
        if (!shouldUpdate) return false;
        if (progress) progress(5, std::string("Preparing ") + updateLabel + " " + version);
        if (!downloadTrustedUpdate(url, pendingPath, [&](std::uint64_t downloaded, std::uint64_t total) {
            const int percent = total > 0
                ? 10 + static_cast<int>((std::min(downloaded, total) * 75) / total)
                : 45;
            if (progress) progress(percent, "Downloading update");
        })) {
            logDecision(version, installedHash, expectedHash, "skip",
                "update download failed");
            return false;
        }
        if (progress) progress(90, "Verifying update integrity");
        if (sha256UpdateFile(pendingPath) != expectedHash) {
            fs::remove(pendingPath, ignored);
            logDecision(version, installedHash, expectedHash, "skip",
                "downloaded executable hash mismatch");
            return false;
        }
        std::wostringstream arguments;
        arguments << L"--apply-app-update \"" << current.c_str() << L"\" "
                  << GetCurrentProcessId() << L" \"" << expectedHash.c_str() << L"\" \"";
        arguments << std::wstring(version.begin(), version.end()) << L"\"";
        const auto launched = reinterpret_cast<INT_PTR>(ShellExecuteW(
            nullptr, L"open", pendingPath.c_str(), arguments.str().c_str(),
            current.parent_path().c_str(), SW_SHOWNORMAL)) > 32;
        if (!launched) fs::remove(pendingPath, ignored);
        if (launched && progress) progress(100, std::string("Restarting ") + updateLabel);
        return launched;
    } catch (...) {
        fs::remove(pendingPath, ignored);
        return false;
    }
#endif
}

#ifdef _WIN32
static std::mutex g_fastFlagAllowlistMutex;

static std::filesystem::path fastFlagAllowlistCachePath() {
    return std::filesystem::path(exeDirectory()) / "offsets" / "fastflag-allowlist.json";
}

static std::string stripHtmlTags(const std::string& html) {
    std::string text;
    text.reserve(html.size());
    bool insideTag = false;
    for (char character : html) {
        if (character == '<') {
            insideTag = true;
        } else if (character == '>') {
            insideTag = false;
            text.push_back(' ');
        } else if (!insideTag) {
            text.push_back(character);
        }
    }
    const std::array<std::pair<std::string, std::string>, 4> entities{{
        {"&amp;", "&"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&nbsp;", " "}
    }};
    for (const auto& [encoded, decoded] : entities) {
        size_t position = 0;
        while ((position = text.find(encoded, position)) != std::string::npos) {
            text.replace(position, encoded.size(), decoded);
            position += decoded.size();
        }
    }
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

static nlohmann::json parseOfficialRobloxFastFlagAllowlist(const std::string& response) {
    if (response.size() > 2 * 1024 * 1024) {
        throw std::runtime_error("Roblox Fast Flag allowlist response exceeded the size limit.");
    }
    const auto document = nlohmann::json::parse(response);
    const auto& posts = document.at("post_stream").at("posts");
    std::string cooked;
    for (const auto& post : posts) {
        if (post.value("username", std::string{}) == "Roblox") {
            cooked = post.value("cooked", std::string{});
            break;
        }
    }
    const std::string sectionTitle = "What Fast Flags are currently on the allowlist?";
    const size_t titlePosition = cooked.find(sectionTitle);
    if (titlePosition == std::string::npos) {
        throw std::runtime_error("Roblox's official allowlist post no longer has the expected section.");
    }
    const size_t sectionStart = cooked.find("</h2>", titlePosition);
    if (sectionStart == std::string::npos) {
        throw std::runtime_error("Roblox's official allowlist section is malformed.");
    }
    const size_t nextSection = cooked.find("<h2", sectionStart + 5);
    const std::string section = cooked.substr(sectionStart + 5,
        (nextSection == std::string::npos ? cooked.size() : nextSection) - (sectionStart + 5));

    nlohmann::json flags = nlohmann::json::object();
    std::string category;
    size_t position = 0;
    while (position < section.size()) {
        const size_t categoryStart = section.find("<strong", position);
        const size_t flagStart = section.find("<li", position);
        if (categoryStart == std::string::npos && flagStart == std::string::npos) break;
        if (categoryStart != std::string::npos &&
            (flagStart == std::string::npos || categoryStart < flagStart)) {
            const size_t contentStart = section.find('>', categoryStart);
            const size_t contentEnd = contentStart == std::string::npos
                ? std::string::npos : section.find("</strong>", contentStart + 1);
            if (contentEnd == std::string::npos) break;
            category = stripHtmlTags(section.substr(contentStart + 1, contentEnd - contentStart - 1));
            position = contentEnd + 9;
            continue;
        }
        const size_t contentStart = section.find('>', flagStart);
        const size_t contentEnd = contentStart == std::string::npos
            ? std::string::npos : section.find("</li>", contentStart + 1);
        if (contentEnd == std::string::npos) break;
        const std::string name = stripHtmlTags(section.substr(contentStart + 1, contentEnd - contentStart - 1));
        const bool validName = !name.empty() && std::isalpha(static_cast<unsigned char>(name.front())) &&
            std::all_of(name.begin(), name.end(), [](unsigned char value) {
                return std::isalnum(value) || value == '_';
            });
        if (validName && !category.empty()) flags[name] = category;
        position = contentEnd + 5;
    }
    if (flags.empty()) throw std::runtime_error("No Fast Flags were found in Roblox's official allowlist.");

    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
    gmtime_s(&utc, &now);
    std::ostringstream fetchedAt;
    fetchedAt << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return nlohmann::json{
        {"source", "Roblox DevForum"},
        {"sourceUrl", "https://devforum.roblox.com/t/allowlist-for-local-client-configuration-via-fast-flags/3966569.json"},
        {"updatedAt", fetchedAt.str()},
        {"flags", std::move(flags)}
    };
}

static nlohmann::json loadFastFlagAllowlistCache() {
    std::lock_guard<std::mutex> lock(g_fastFlagAllowlistMutex);
    std::ifstream input(fastFlagAllowlistCachePath(), std::ios::binary);
    if (!input) return nlohmann::json::object();
    return nlohmann::json::parse(input);
}

static nlohmann::json buildFastFlagCatalog() {
    const std::filesystem::path offsetsPath = std::filesystem::path(exeDirectory()) / kFFlagsFile;
    std::ifstream input(offsetsPath, std::ios::binary);
    if (!input) throw std::runtime_error("The local Fast Flag offsets file is not available yet.");
    const auto offsetDocument = nlohmann::json::parse(input);
    const auto& offsetMap = offsetDocument.at("FFlagOffsets").at("FFlags");
    if (!offsetMap.is_object() || offsetMap.empty()) {
        throw std::runtime_error("The local Fast Flag offsets file contains no flag entries.");
    }

    nlohmann::json flags = nlohmann::json::array();
    for (auto item = offsetMap.begin(); item != offsetMap.end(); ++item) {
        if (!item.value().is_number_unsigned() && !item.value().is_number_integer() &&
            !item.value().is_string()) continue;
        uint64_t offset = 0;
        try {
            offset = item.value().is_string()
                ? std::stoull(item.value().get<std::string>(), nullptr, 0)
                : item.value().get<uint64_t>();
        } catch (const std::exception&) {
            continue;
        }
        flags.push_back({{"name", item.key()}, {"offset", offset}});
    }
    if (flags.empty()) throw std::runtime_error("No usable offset entries were found.");

    const auto cache = loadFastFlagAllowlistCache();
    return nlohmann::json{
        {"success", true},
        {"robloxVersion", offsetDocument.value("Roblox Version", std::string{})},
        {"flags", std::move(flags)},
        {"allowlist", cache.value("flags", nlohmann::json::object())},
        {"allowlistUpdatedAt", cache.value("updatedAt", std::string{})}
    };
}

static nlohmann::json saveRobloxClientAppSettings(const nlohmann::json& flags) {
    if (!flags.is_object() || flags.empty()) {
        throw std::runtime_error("No Fast Flags were provided.");
    }
    const auto allowlist = loadFastFlagAllowlistCache().value("flags", nlohmann::json::object());
    if (!allowlist.is_object() || allowlist.empty()) {
        throw std::runtime_error("The current official Roblox allowlist is unavailable. Refresh it before writing ClientAppSettings.json.");
    }
    const auto versions = detectInstalledRobloxVersions();
    if (versions.empty()) throw std::runtime_error("No Roblox installation was found.");

    const auto activeVersion = std::find_if(versions.begin(), versions.end(), [](const auto& version) {
        return version.active;
    });
    const auto& targetVersion = activeVersion == versions.end() ? versions.front() : *activeVersion;
    const std::filesystem::path settingsPath =
        targetVersion.directory / L"ClientSettings" / L"ClientAppSettings.json";
    std::error_code error;
    std::filesystem::create_directories(settingsPath.parent_path(), error);
    if (error) throw std::runtime_error("Could not create Roblox ClientSettings folder: " + error.message());

    nlohmann::json settings = nlohmann::json::object();
    if (std::filesystem::exists(settingsPath, error)) {
        if (error) throw std::runtime_error("Could not inspect Roblox ClientAppSettings.json: " + error.message());
        std::ifstream existing(settingsPath, std::ios::binary);
        if (!existing) throw std::runtime_error("Could not read the existing ClientAppSettings.json.");
        settings = nlohmann::json::parse(existing);
        if (!settings.is_object()) throw std::runtime_error("The existing ClientAppSettings.json must contain a JSON object.");
    } else if (error) {
        throw std::runtime_error("Could not inspect Roblox ClientAppSettings.json: " + error.message());
    }

    size_t written = 0;
    size_t skipped = 0;
    for (auto item = flags.begin(); item != flags.end(); ++item) {
        if (!allowlist.contains(item.key()) || item.value().is_null() ||
            item.value().is_array() || item.value().is_object()) {
            ++skipped;
            continue;
        }
        settings[item.key()] = item.value();
        ++written;
    }
    if (!written) throw std::runtime_error("None of the supplied flags are on Roblox's current official allowlist.");

    const std::filesystem::path temporaryPath = settingsPath.wstring() + L".y4hrware.tmp";
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error("Could not create a temporary ClientAppSettings.json file.");
        output << settings.dump(2) << '\n';
        output.close();
        if (!output) {
            std::filesystem::remove(temporaryPath, error);
            throw std::runtime_error("Could not finish writing ClientAppSettings.json.");
        }
    }
    if (!MoveFileExW(temporaryPath.c_str(), settingsPath.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        std::filesystem::remove(temporaryPath, error);
        throw std::runtime_error("Could not replace ClientAppSettings.json (Windows error " + std::to_string(code) + ").");
    }
    return nlohmann::json{
        {"success", true},
        {"path", wideToUtf8(settingsPath.wstring())},
        {"written", written},
        {"skipped", skipped}
    };
}
#endif

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE /*hInst*/, HINSTANCE /*hPrevInst*/,
                    LPSTR lpCmdLine, int /*nCmdShow*/) {
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (arguments) {
        std::vector<std::wstring> parsedArguments;
        parsedArguments.reserve(static_cast<size_t>(argumentCount));
        for (int i = 0; i < argumentCount; ++i) parsedArguments.emplace_back(arguments[i]);
        LocalFree(arguments);
        std::wstring launchUri;
        const auto uriStatus = y4hr::bootstrapper::parseRobloxUriArgument(parsedArguments, launchUri);
        if (appProfileHasModule("bootstrapper") &&
            uriStatus != y4hr::bootstrapper::UriArgumentStatus::None) {
            if (uriStatus == y4hr::bootstrapper::UriArgumentStatus::Invalid) {
                MessageBoxW(nullptr, L"This Roblox link is invalid or unsupported.",
                            L"Y4hrware Roblox Launcher", MB_OK | MB_ICONWARNING);
                return 2;
            }
            g_pendingRobloxLaunchUri = std::move(launchUri);
        }
    }
    if (applyAppUpdateMode()) return 0;
    const bool launchedAtWindowsStartup =
        lpCmdLine && std::string(lpCmdLine).find("--startup") != std::string::npos;
#else
int main() {
    const bool launchedAtWindowsStartup = false;
#endif
#ifdef Y4H_APP_PROFILE_STANDALONE
    std::wstring profileMutexName = L"Local\\Y4hrware.";
    if (std::string_view(y4h_current_app_profile::id) == "macro") {
        profileMutexName += L"Macro.Instance";
    } else {
        for (const char* character = y4h_current_app_profile::id; *character; ++character)
            profileMutexName.push_back(static_cast<wchar_t>(*character));
        profileMutexName += L".Instance";
    }
    HANDLE profileInstanceMutex = CreateMutexW(nullptr, FALSE, profileMutexName.c_str());
    if (!profileInstanceMutex) {
        MessageBoxW(nullptr, L"Could not create this app's instance lock.",
                    L"Y4hrware", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(profileInstanceMutex);
        MessageBoxW(nullptr, L"This app is already running.",
                    L"Y4hrware", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    ShutdownGuard profileInstanceGuard([profileInstanceMutex]() {
        CloseHandle(profileInstanceMutex);
    });
    try {
        g_appStateDirectory = appStateDirectory();
        std::error_code profileDirectoryError;
        fs::create_directories(g_appStateDirectory, profileDirectoryError);
        if (profileDirectoryError)
            throw std::runtime_error("Could not create the app data folder: " +
                                     profileDirectoryError.message());
    } catch (const std::exception& error) {
        MessageBoxA(nullptr, error.what(), "Y4hrware", MB_OK | MB_ICONERROR);
        return 1;
    }
#endif
    // Install an unhandled-exception filter to write a minidump for post-mortem
#ifdef _WIN32
    SetUnhandledExceptionFilter([](struct _EXCEPTION_POINTERS* ep) -> LONG {
        try {
            const fs::path crashDirectory = appStateDirectory();
            std::error_code directoryError;
            fs::create_directories(crashDirectory, directoryError);
            if (directoryError) return EXCEPTION_EXECUTE_HANDLER;
            const std::string dumpPath = (crashDirectory / "y4hrware_crash.dmp").string();
            const std::string logPath = (crashDirectory / "y4hrware_crash_log.txt").string();
            HANDLE f = CreateFileA(dumpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION mei;
                mei.ThreadId = GetCurrentThreadId();
                mei.ExceptionPointers = ep;
                mei.ClientPointers = FALSE;
                MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f, MiniDumpNormal, &mei, nullptr, nullptr);
                CloseHandle(f);
            }
            std::ofstream log(logPath, std::ios::app);
            if (log) {
                log << "Unhandled exception code: 0x" << std::hex << (ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0) << "\n";
            }
        } catch (...) {}
        return EXCEPTION_EXECUTE_HANDLER;
    });
#endif

    try {
        g_sharedUserDataDirectory = sharedUserDataDirectory();
        std::error_code sharedDirectoryError;
        fs::create_directories(g_sharedUserDataDirectory, sharedDirectoryError);
        if (sharedDirectoryError)
            throw std::runtime_error("Could not create the shared user-data folder: " +
                                     sharedDirectoryError.message());
        g_sharedLocalDataPath = g_sharedUserDataDirectory / "local-data.json";
        migrateSharedUserContent();
        // Match Clip's settings source so every profile loads and saves the
        // same user settings file.
#ifdef _WIN32
        fs::path sharedSettingsDirectory;
        if (const char* roamingAppData = std::getenv("APPDATA");
            roamingAppData && *roamingAppData) {
            sharedSettingsDirectory = fs::path(roamingAppData) / "Y4hrware";
        } else {
            sharedSettingsDirectory = g_sharedUserDataDirectory;
        }
        std::error_code settingsDirectoryError;
        fs::create_directories(sharedSettingsDirectory, settingsDirectoryError);
        if (settingsDirectoryError)
            throw std::runtime_error("Could not create the shared settings folder: " +
                                     settingsDirectoryError.message());
        const fs::path sharedSettingsPath = sharedSettingsDirectory / "settings.json";
        std::vector<fs::path> legacySettingsCandidates;
        legacySettingsCandidates.push_back(g_sharedUserDataDirectory / "settings.json");
        if (!g_appStateDirectory.empty())
            legacySettingsCandidates.push_back(g_appStateDirectory / "settings.json");
        fs::path searchDirectory(exeDirectory());
        for (int depth = 0; depth < 5 && !searchDirectory.empty(); ++depth) {
            legacySettingsCandidates.push_back(searchDirectory / "settings.json");
            const fs::path parent = searchDirectory.parent_path();
            if (parent == searchDirectory) break;
            searchDirectory = parent;
        }
        if (const char* localAppData = std::getenv("LOCALAPPDATA"); localAppData && *localAppData) {
            const fs::path appRoot = fs::path(localAppData) / "Y4hrware";
            for (const char* profile : {"macro", "flags", "strap", "accounts", "server", "clip", "Y4hrware"})
                legacySettingsCandidates.push_back(appRoot / profile / "settings.json");
        }
        if (const char* appData = std::getenv("APPDATA"); appData && *appData)
            legacySettingsCandidates.push_back(fs::path(appData) / "Y4hrware" / "settings.json");
        for (const auto& candidate : legacySettingsCandidates) {
            if (!fs::is_regular_file(candidate, settingsDirectoryError)) {
                if (settingsDirectoryError && settingsDirectoryError != std::errc::no_such_file_or_directory)
                    throw std::runtime_error("Could not inspect legacy settings at " +
                                             candidate.string() + ": " + settingsDirectoryError.message());
                settingsDirectoryError.clear();
                continue;
            }
            const bool sameFile = fs::equivalent(candidate, sharedSettingsPath, settingsDirectoryError);
            settingsDirectoryError.clear();
            if (sameFile) continue;
            if (!fs::exists(sharedSettingsPath)) {
                fs::copy_file(candidate, sharedSettingsPath, fs::copy_options::skip_existing, settingsDirectoryError);
                if (settingsDirectoryError)
                    throw std::runtime_error("Could not copy legacy settings from " +
                                             candidate.string() + ": " + settingsDirectoryError.message());
            }
            if (!mergeMissingSettings(sharedSettingsPath.string(), candidate.string()))
                throw std::runtime_error("Could not merge legacy settings from " + candidate.string());
        }
        g_settingsPath = sharedSettingsPath.string();
        if (const char* appData = std::getenv("APPDATA"); appData && *appData) {
            const fs::path legacyLocalData = fs::path(appData) / "Y4hrware" / "local-data.json";
            if (fs::exists(legacyLocalData, settingsDirectoryError) &&
                !mergeMissingSharedLocalData(g_sharedLocalDataPath.string(), legacyLocalData.string()))
                throw std::runtime_error("Could not merge legacy shared local data from " +
                                         legacyLocalData.string());
            if (settingsDirectoryError &&
                settingsDirectoryError != std::errc::no_such_file_or_directory)
                throw std::runtime_error("Could not inspect legacy shared local data at " +
                                         legacyLocalData.string() + ": " +
                                         settingsDirectoryError.message());
        }
#else
        g_settingsPath = exeDirectory() + "/settings.json";
#endif
#ifdef _WIN32
        fs::path licenseDirectory = fs::path(g_settingsPath).parent_path();
        if (const char* local = std::getenv("LOCALAPPDATA")) licenseDirectory = fs::path(local) / "Y4hrware";
        std::error_code licenseDirectoryError;
        fs::create_directories(licenseDirectory, licenseDirectoryError);
        g_licensePath = (licenseDirectory / "license.dat").string();
#else
        g_licensePath = exeDirectory() + "/license.dat";
#endif
        {
            // Keep the launcher-visible version synchronized with the binary,
            // including after a manual install or replacement.
            std::ofstream versionFile(fs::path(exeDirectory()) / "version.txt", std::ios::trunc);
            if (versionFile) {
                versionFile << kY4hrwareVersion;
                appendStartupLog("installed version=" + std::string(kY4hrwareVersion) +
                    " source=Y4H_APP_VERSION compile definition from apps/apps.json; "
                    "version.txt is a launcher compatibility marker");
            } else {
                appendStartupLog("could not update version.txt; executable version resource remains authoritative");
            }
        }
        appendStartupLog("startup: before loadSettings");
        g_current = loadSettings(g_settingsPath);
        g_macroMergeRepeatedSendKeys.store(g_current.macroMergeRepeatedSendKeys, std::memory_order_relaxed);
        appendStartupLog("startup: after loadSettings");
#if defined(_WIN32)
        if (std::string_view(y4h_current_app_profile::id) == "strap") {
            const auto handlerStatus = y4hr::bootstrapper::getProtocolHandlerStatus();
            const auto actions = y4hr::bootstrapper::decideRobloxStartupActions(
                y4h_current_app_profile::id,
                g_current.robloxProtocolHandlerEnabled,
                g_current.robloxProtocolHandlerConfigured,
                handlerStatus.ownedByY4hrware,
                handlerStatus.currentExecutable,
                !g_pendingRobloxLaunchUri.empty());
            if (actions.reconcileProtocolHandler) {
                std::wstring executableBuffer(32768, L'\0');
                const DWORD executableLength = GetModuleFileNameW(
                    nullptr, executableBuffer.data(), static_cast<DWORD>(executableBuffer.size()));
                if (executableLength && executableLength < executableBuffer.size()) {
                    executableBuffer.resize(executableLength);
                    std::string reconcileError;
                    if (!y4hr::bootstrapper::setProtocolHandlerEnabled(
                            actions.enableProtocolHandler, fs::path(executableBuffer), reconcileError)) {
                        appendStartupLog("Could not reconcile Y4hrstrap Roblox link handling: " +
                                         reconcileError);
                    }
                } else {
                    appendStartupLog("Could not determine the current Y4hrstrap path to reconcile Roblox link handling.");
                }
            }
            if (!g_pendingRobloxLaunchUri.empty() && !actions.consumePendingUri)
                appendStartupLog("startup: ignored pending Roblox URI because Y4hrstrap link handling is not enabled");
        }
#endif
#ifdef _WIN32
        // Reconcile the registry entry on every launch so it always points to
        // the currently installed executable after an update or relocation.
        updateWindowsAutoStart(g_current.autoStart);
#endif
        g_multiInstance = g_current.multiInstance;
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
        g_license = License{};
        g_license.role = "member";
        g_licenseAuthorized.store(true, std::memory_order_release);
#else
        {
            license_state_lock::Guard sharedLicenseStateLock;
            g_license = loadLicense(g_licensePath);
            if (!g_license.activated) {
                // Migrate once from every location used by older builds. Keep the
                // source as a recovery copy; future launches only use LocalAppData.
                std::vector<fs::path> legacyLicenseCandidates = {
                    fs::path(exeDirectory()) / "license.dat",
                    fs::path(exeDirectory()) / "license.json"
                };
#ifdef _WIN32
#if !defined(Y4H_APP_PROFILE_STANDALONE)
                legacyLicenseCandidates.push_back(sharedSettingsDirectory / "license.dat");
#endif
#endif
                for (const auto& legacyPath : legacyLicenseCandidates) {
                    if (!fs::exists(legacyPath) || fs::path(g_licensePath) == legacyPath) continue;
                    const License migrated = loadLicense(legacyPath.string());
                    if (migrated.activated && saveLicense(g_licensePath, migrated)) {
                        g_license = migrated;
                        break;
                    }
                }
            }
        }
#endif
        appendStartupLog("startup: after license state initialization");
#ifdef _WIN32
        if (appProfileHasModule("macro") || appProfileHasModule("tech"))
            reserveProfileModuleLock("macro-hotkeys");
        if (appProfileHasModule("lagswitch") && moduleProcessLockAvailable("lag-switch"))
            reserveProfileModuleLock("lag-switch");
        if (appProfileHasModule("multi-instance"))
            reserveProfileModuleLock("multi-instance");
#endif
#ifdef Y4H_TEMPORARY_OFFLINE_MODE
        appendStartupLog("OFFLINE LICENSE MODE ENABLED");
        appendStartupLog("Y4H_TEMPORARY_OFFLINE_MODE=1");
#endif
#ifdef Y4H_LOCAL_NO_LICENSE_MODE
        appendStartupLog("NO LICENSE MODE ENABLED");
        appendStartupLog("Y4H_LOCAL_NO_LICENSE_MODE=1 role=member network=enabled");
#endif
#ifdef Y4H_DISABLE_AUTO_UPDATE
        appendStartupLog("Y4H_DISABLE_AUTO_UPDATE=1");
#endif
#ifdef Y4H_APP_PROFILE_STANDALONE
        appendStartupLog(std::string("profile: id=") + y4h_current_app_profile::id +
            " version=" + y4h_current_app_profile::version +
            " marker=" + y4h_current_app_profile::embeddedVersionMarker +
            " modules=" + y4h_current_app_profile::enabledModules);
#endif
        if (appProfileHasModule("fastflags"))
            appendStartupLog("startup: offsets deferred until after first paint");

        SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", nullptr);
#ifdef Y4H_CLIP_MANAGER_ONLY
        SetCurrentProcessExplicitAppUserModelID(L"Y4hrware.Clip");
#elif defined(Y4H_APP_PROFILE_STANDALONE)
        SetCurrentProcessExplicitAppUserModelID(
            std::wstring(y4h_current_app_profile::appUserModelId,
                         y4h_current_app_profile::appUserModelId +
                             std::strlen(y4h_current_app_profile::appUserModelId)).c_str());
#else
        SetCurrentProcessExplicitAppUserModelID(L"Y4hrware.Main");
#endif
#ifdef _WIN32
        bool showMainWindowAfterInitialization = false;
#endif
        ProfileWebview w(false /* devtools disabled in distributed builds */, nullptr);
#ifdef Y4H_CLIP_MANAGER_ONLY
        w.set_title("Y4hrware Clips");
#elif defined(Y4H_APP_PROFILE_STANDALONE)
        w.set_title(y4h_current_app_profile::windowTitle);
#else
        w.set_title("Y4hrware");
#endif
#ifdef _WIN32
        w.set_size(kMainWindowStartupWidth, kMainWindowStartupHeight, WEBVIEW_HINT_NONE);
#else
        w.set_size(1180, 760, WEBVIEW_HINT_NONE);
#endif
#ifdef _WIN32
        if (auto hwndResult = w.window(); hwndResult.ok()) {
            HWND hwnd = static_cast<HWND>(hwndResult.value());
            HICON appIcon = static_cast<HICON>(LoadImageW(
                GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
            HICON appIconSmall = static_cast<HICON>(LoadImageW(
                GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
            if (appIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(appIcon));
            if (appIconSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(appIconSmall));
            if (appIcon) SetClassLongPtrW(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(appIcon));
            if (appIconSmall) SetClassLongPtrW(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(appIconSmall));
            hideNativeTitleBar(hwnd);
            std::string centerError;
            if (!centerMainWindowOnPrimaryMonitor(hwnd, centerError))
                appendStartupLog("startup: " + centerError);
            std::string backdropError;
            if (!applyLiveDesktopBackdrop(hwnd, backdropError))
                appendStartupLog("startup: live desktop backdrop setup before WebView initialization unavailable: " +
                    backdropError);
        } else {
            appendStartupLog("startup: main window unavailable before WebView initialization");
        }
#endif
        std::string initScript = "window.__Y4H_SHARED_LOCAL_DATA__ = " +
            loadSharedLocalData(g_sharedLocalDataPath.string()).dump() +
            "; window.__Y4H_MODULE_LOCK_CONFLICTS__ = " +
            nlohmann::json(g_moduleLockConflicts).dump() + ";";
#ifdef Y4H_APP_PROFILE_STANDALONE
        initScript += std::string("window.__Y4H_APP_PROFILE__ = ") +
            y4h_current_app_profile::json + ";";
#elif defined(Y4H_APP_PROFILE_FULL)
        initScript += std::string("window.__Y4H_APP_VERSION__ = ") +
               nlohmann::json(kY4hrwareVersion).dump() + ";";
#endif
        w.init(initScript);
#ifdef _WIN32
        if (auto hwndResult = w.window(); hwndResult.ok()) {
            HWND hwnd = static_cast<HWND>(hwndResult.value());
            hideNativeTitleBar(hwnd);
            std::string backdropError;
            if (!applyLiveDesktopBackdrop(hwnd, backdropError))
                appendStartupLog("startup: live desktop backdrop refresh unavailable: " + backdropError);
            const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            appendStartupLog(std::string("startup: frame after WebView initialization caption=") +
                ((style & WS_CAPTION) ? "present" : "removed"));
        }
        if (auto controllerResult = w.browser_controller(); controllerResult.ok()) {
            auto* controller = static_cast<ICoreWebView2Controller*>(controllerResult.value());
            ICoreWebView2Controller2* controller2 = nullptr;
            if (controller &&
                SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&controller2))) &&
                controller2) {
                wchar_t debugBackgroundValue[2]{};
                const bool debugOpaqueBackground =
                    GetEnvironmentVariableW(L"Y4H_DEBUG_WEBVIEW_BACKGROUND",
                        debugBackgroundValue,
                        static_cast<DWORD>(std::size(debugBackgroundValue))) == 1 &&
                    debugBackgroundValue[0] == L'1';
                const COREWEBVIEW2_COLOR webViewBackground = debugOpaqueBackground
                    ? COREWEBVIEW2_COLOR{255, 255, 0, 255}
                    : COREWEBVIEW2_COLOR{0, 0, 0, 0};
                if (debugOpaqueBackground) {
                    appendStartupLog("startup: diagnostic mode uses opaque magenta WebView2 background");
                } else {
                    const HRESULT hideResult = controller->put_IsVisible(FALSE);
                    if (FAILED(hideResult)) {
                        appendStartupLog("startup: could not hide WebView2 before refreshing its transparent surface (HRESULT " +
                            std::to_string(static_cast<unsigned long>(hideResult)) + ")");
                    }
                }
                const HRESULT result = controller2->put_DefaultBackgroundColor(webViewBackground);
                if (FAILED(result)) {
                    appendStartupLog("startup: WebView2 transparent background failed with HRESULT " +
                        std::to_string(static_cast<unsigned long>(result)));
                } else {
                    COREWEBVIEW2_COLOR effectiveBackground{};
                    const HRESULT readbackResult =
                        controller2->get_DefaultBackgroundColor(&effectiveBackground);
                    if (FAILED(readbackResult)) {
                        appendStartupLog(
                            "startup: WebView2 background was set but could not be read back (HRESULT " +
                            std::to_string(static_cast<unsigned long>(readbackResult)) + ")");
                    } else {
                        appendStartupLog("startup: WebView2 background readback A=" +
                            std::to_string(effectiveBackground.A) + " R=" +
                            std::to_string(effectiveBackground.R) + " G=" +
                            std::to_string(effectiveBackground.G) + " B=" +
                            std::to_string(effectiveBackground.B));
                    }
                }
                if (!debugOpaqueBackground) {
                    const HRESULT showResult = controller->put_IsVisible(TRUE);
                    if (FAILED(showResult)) {
                        appendStartupLog("startup: could not show WebView2 after refreshing its transparent surface (HRESULT " +
                            std::to_string(static_cast<unsigned long>(showResult)) + ")");
                    }
                    const auto widgetResult = w.widget();
                    if (widgetResult.ok()) {
                        RedrawWindow(static_cast<HWND>(widgetResult.value()), nullptr, nullptr,
                            RDW_INVALIDATE | RDW_UPDATENOW);
                    }
                    const HRESULT flushResult = DwmFlush();
                    if (FAILED(flushResult)) {
                        appendStartupLog("startup: DWM could not flush the refreshed WebView2 surface (HRESULT " +
                            std::to_string(static_cast<unsigned long>(flushResult)) + ")");
                    }
                }
                controller2->Release();
            } else {
                appendStartupLog("startup: WebView2 transparent background is unavailable");
            }
        } else {
            appendStartupLog("startup: WebView2 controller is unavailable for transparent background");
        }
#endif
        g_primaryWebviewInstance = &w;
        auto webviewAlive = std::make_shared<std::atomic_bool>(true);
        auto webviewDispatchMutex = std::make_shared<std::mutex>();
        std::thread deferredOffsetsThread;
        std::thread selfUpdateThread;
        std::thread hotkeyThread;
        std::thread macroSystemHotkeyThread;
        std::thread replayHotkeyThread;
        std::thread licenseHeartbeatThread;
        std::thread macroHotkeysThread;
        std::thread multiInstanceThread;
        struct DiscordRpcRequest {
            std::string id;
            std::string payload;
            bool clear = false;
        };
        static y4hr::discord::Client discordRpcClient;
        std::mutex discordRpcQueueMutex;
        std::condition_variable discordRpcQueueCondition;
        std::deque<DiscordRpcRequest> discordRpcQueue;
        bool discordRpcWorkerStopping = false;
        std::thread discordRpcWorker;
        ShutdownGuard workerShutdown([&]() {
#ifdef _WIN32
            g_macroHotkeysThreadRunning = false;
            g_lagThreadRunning = false;
            g_multiInstanceThreadRunning = false;
            g_macroSystemEnabled = false;
            for (auto& flag : g_macroThreadFlags) flag.store(false);
#endif
            {
                std::lock_guard<std::mutex> dispatchLock(*webviewDispatchMutex);
                webviewAlive->store(false);
            }
            {
                std::lock_guard<std::mutex> lock(discordRpcQueueMutex);
                discordRpcWorkerStopping = true;
                discordRpcQueue.clear();
            }
            discordRpcQueueCondition.notify_one();
            auto stopWorker = [](const char* name, std::thread& worker) {
                if (!worker.joinable()) return;
                appendStartupLog(std::string("shutdown: waiting for ") + name);
                worker.join();
                appendStartupLog(std::string("shutdown: stopped ") + name);
            };
            stopWorker("Discord RPC", discordRpcWorker);
            std::thread* workers[] = {&deferredOffsetsThread,
#ifdef _WIN32
                &selfUpdateThread, &hotkeyThread, &macroSystemHotkeyThread, &replayHotkeyThread,
                &licenseHeartbeatThread, &macroHotkeysThread,
                &multiInstanceThread
#endif
            };
            const char* workerNames[] = {"deferred offsets", "self-update", "lag hotkey",
                "macro system hotkey", "replay hotkey", "license heartbeat", "macro hotkeys",
                "multi-instance"};
            for (size_t index = 0; index < std::size(workers); ++index)
                stopWorker(workerNames[index], *workers[index]);
            appendStartupLog("shutdown: all background workers stopped");
        });
        appendStartupLog("startup: after webview ctor");
        if (appProfileHasModule("discord")) discordRpcWorker = std::thread([&]() {
            for (;;) {
                DiscordRpcRequest request;
                {
                    std::unique_lock<std::mutex> lock(discordRpcQueueMutex);
                    discordRpcQueueCondition.wait(lock, [&]() {
                        return discordRpcWorkerStopping || !discordRpcQueue.empty();
                    });
                    if (discordRpcWorkerStopping) return;
                    request = std::move(discordRpcQueue.front());
                    discordRpcQueue.pop_front();
                }

                std::string response;
                try {
                    std::string error;
                    bool success = false;
                    if (request.clear) {
                        success = discordRpcClient.clearActivity(error);
                    } else {
                        const auto payload = nlohmann::json::parse(stripArrayWrapper(request.payload));
                        if (!payload.is_object())
                            throw std::runtime_error("Invalid Discord activity request.");
                        auto readTimestamp = [&payload](const char* key) -> std::optional<std::int64_t> {
                            const auto field = payload.find(key);
                            if (field == payload.end() || field->is_null()) return std::nullopt;
                            if (!field->is_number_integer())
                                throw std::runtime_error(std::string("Discord activity ") + key + " must be an integer.");
                            const auto value = field->get<std::int64_t>();
                            if (value < 0 || value > 253402300799LL)
                                throw std::runtime_error(std::string("Discord activity ") + key +
                                    " is outside the supported range.");
                            return value;
                        };
                        success = discordRpcClient.setActivity(
                            payload.value("details", std::string{}),
                            payload.value("state", std::string{}),
                            payload.value("joinUrl", std::string{}), error,
                            readTimestamp("timeStart"), readTimestamp("timeEnd"),
                            payload.value("largeImageUrl", std::string{}),
                            payload.value("largeImageText", std::string{}),
                            payload.value("smallImageUrl", std::string{}),
                            payload.value("smallImageText", std::string{}));
                    }
                    response = nlohmann::json({{"success", success}, {"error", error}}).dump();
                } catch (const std::exception& error) {
                    response = nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
                }
                if (webviewAlive->load()) w.resolve(request.id, 0, response);
            }
        });
        // The secondary transparent WebView may not initialize before the
        // primary WebView2 environment exists. Retry it now on the UI thread.
        g_primaryWebviewReady.store(true);

#ifdef _WIN32
        auto hwndResult = w.window();
        if (hwndResult.ok()) {
            HWND hwnd = static_cast<HWND>(hwndResult.value());
            synchronizePrimaryWebViewBounds(w, hwnd);
            std::string backdropError;
            if (!applyLiveDesktopBackdrop(hwnd, backdropError))
                appendStartupLog("startup: live desktop backdrop refresh after WebView bounds synchronization unavailable: " +
                    backdropError);
            const HRESULT flushResult = DwmFlush();
            if (FAILED(flushResult)) {
                appendStartupLog("startup: DWM could not flush after WebView bounds synchronization (HRESULT " +
                    std::to_string(static_cast<unsigned long>(flushResult)) + ")");
            }
            addTrayIcon(hwnd);
            if (!g_pendingRobloxLaunchUri.empty()) {
                if (!createRobloxBootstrapSplashWindow()) {
                    appendStartupLog("Could not create the standalone Roblox launch splash window.");
                    showMainWindowAfterInitialization = true;
                } else {
                    ShowWindow(hwnd, SW_HIDE);
                }
            } else if (launchedAtWindowsStartup) {
                ShowWindow(hwnd, SW_HIDE);
            } else {
                showMainWindowAfterInitialization = true;
            }
        }
#endif

        auto dispatchStartupResult = [&w, webviewAlive, webviewDispatchMutex](
            const std::string& method, const std::string& requestId, const nlohmann::json& result) {
            const std::string payload = nlohmann::json{
                {"method", method}, {"requestId", requestId}, {"result", result}
            }.dump();
            std::lock_guard<std::mutex> dispatchLock(*webviewDispatchMutex);
            if (!webviewAlive->load()) return;
            w.dispatch([&w, webviewAlive, webviewDispatchMutex, payload]() {
                std::lock_guard<std::mutex> callbackLock(*webviewDispatchMutex);
                if (!webviewAlive->load()) return;
                w.eval("if(typeof window.handleStartupNativeResult==='function')window.handleStartupNativeResult(" +
                       payload + ");");
            });
        };

        w.bind("nativeLoadSettings", [&](const std::string& /*req*/) -> std::string {
            Settings settings = loadSettings(g_settingsPath);
            {
                std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
                g_current = settings;
            }
            g_macroMergeRepeatedSendKeys.store(settings.macroMergeRepeatedSendKeys,
                                               std::memory_order_relaxed);
            return serializeSettings(settings);
        });

        w.bind("nativeGetMusicState", [](const std::string&) -> std::string {
            if (!appProfileHasModule("music")) {
                return nlohmann::json({
                    {"success", false},
                    {"error", "Music is not enabled in this app profile."}
                }).dump();
            }
            try {
                auto state = y4hrware::music::getState();
                state["lyricsOverlayVisible"] = g_musicLyricsOverlayVisible.load();
                return state.dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
        });

        w.bind("nativeControlMusic", [](const std::string& req) -> std::string {
            if (!appProfileHasModule("music")) {
                return nlohmann::json({
                    {"success", false},
                    {"error", "Music is not enabled in this app profile."}
                }).dump();
            }
            return submitMusicControlRequest(req).dump();
        });

        w.bind("nativeToggleMusicOverlay", [](const std::string&) -> std::string {
            if (!appProfileHasModule("music")) {
                return nlohmann::json({
                    {"success", false},
                    {"error", "Music is not enabled in this app profile."}
                }).dump();
            }
#ifdef _WIN32
            return toggleMusicOverlay().dump();
#else
            return nlohmann::json({
                {"success", false},
                {"error", "The music overlay is only available on Windows."}
            }).dump();
#endif
        });

        w.bind("nativeToggleMusicLyricsOverlay", [](const std::string&) -> std::string {
            if (!appProfileHasModule("music")) {
                return nlohmann::json({
                    {"success", false},
                    {"error", "Music is not enabled in this app profile."}
                }).dump();
            }
#ifdef _WIN32
            return toggleMusicLyricsOverlay().dump();
#else
            return nlohmann::json({
                {"success", false},
                {"error", "The lyrics overlay is only available on Windows."}
            }).dump();
#endif
        });

        w.bind("nativeUpdateMusicLyricsOverlay", [](const std::string& request) -> std::string {
            if (!appProfileHasModule("music")) {
                return nlohmann::json({
                    {"success", false},
                    {"error", "Music is not enabled in this app profile."}
                }).dump();
            }
            try {
                const auto update = nlohmann::json::parse(stripArrayWrapper(request));
                if (!update.is_object()) {
                    return nlohmann::json({
                        {"success", false},
                        {"error", "Invalid lyrics overlay update."}
                    }).dump();
                }
                const std::string text = update.value("text", std::string{});
                if (text.size() > 1024) {
                    return nlohmann::json({
                        {"success", false},
                        {"error", "Lyrics overlay text is too long."}
                    }).dump();
                }
                {
                    std::lock_guard<std::mutex> lock(g_musicLyricsOverlayStateMutex);
                    g_musicLyricsOverlayState = {
                        {"text", text},
                        {"available", update.value("available", false)}
                    };
                }
#ifdef _WIN32
                if (g_musicLyricsOverlayWindow && IsWindow(g_musicLyricsOverlayWindow))
                    PostMessageW(g_musicLyricsOverlayWindow, WM_APP + 2, 0, 0);
#endif
                return nlohmann::json({{"success", true}}).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
        });

        w.bind("nativeLoadSharedLocalData", [](const std::string&) -> std::string {
            try {
                return loadSharedLocalData(g_sharedLocalDataPath.string()).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
        });
        w.bind("nativeSaveSharedLocalData", [](const std::string& req) -> std::string {
            try {
                auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (payload.is_string())
                    payload = nlohmann::json::parse(payload.get<std::string>());
                if (!payload.is_object() || !payload.contains("key") ||
                    !payload["key"].is_string() || !payload.contains("remove") ||
                    !payload["remove"].is_boolean()) {
                    throw std::runtime_error("Invalid shared local-data update.");
                }
                const std::string key = payload["key"].get<std::string>();
                const bool remove = payload["remove"].get<bool>();
                std::string value;
                if (!remove) {
                    if (!payload.contains("value") || !payload["value"].is_string())
                        throw std::runtime_error("Shared local-data values must be strings.");
                    value = payload["value"].get<std::string>();
                }
                if (!saveSharedLocalDataEntry(g_sharedLocalDataPath.string(), key, value, remove))
                    throw std::runtime_error("Shared local data could not be written safely.");
                return nlohmann::json({{"success", true}}).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
        });

        w.bind("nativeLoadClipSettings", [](const std::string&) -> std::string {
            const Settings settings = currentSettingsSnapshot();
            return nlohmann::json({
                {"autoRecord", settings.clipAutoRecord}, {"hoverPreview", settings.clipHoverPreview},
                {"compactGrid", settings.clipCompactGrid}, {"sortOrder", settings.clipSortOrder},
                {"includeCursor", settings.clipIncludeCursor},
                {"compatibilityMode", settings.clipCompatibilityMode},
                {"debugFrameDump", settings.clipDebugFrameDump},
                {"enhancement", settings.clipEnhancement},
                {"captureMode", settings.clipCaptureMode}, {"targetGame", settings.clipTargetGame},
                {"seconds", settings.clipSeconds}, {"fps", settings.clipFps},
                {"height", settings.clipHeight}, {"hotkey", settings.clipHotkey},
                {"hotkeyLabel", settings.clipHotkeyLabel}
            }).dump();
        });

        w.bind("nativeSaveClipSettings", [](const std::string& req) -> std::string {
            try {
                const auto data = nlohmann::json::parse(stripArrayWrapper(req));
                Settings settings;
                {
                    std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
                    settings = g_current;
                    settings.clipAutoRecord = data.value("autoRecord", settings.clipAutoRecord);
                    settings.clipHoverPreview = data.value("hoverPreview", settings.clipHoverPreview);
                    settings.clipCompactGrid = data.value("compactGrid", settings.clipCompactGrid);
                    settings.clipSortOrder = data.value("sortOrder", settings.clipSortOrder);
                    settings.clipIncludeCursor = data.value("includeCursor", settings.clipIncludeCursor);
                    settings.clipCompatibilityMode =
                        data.value("compatibilityMode", settings.clipCompatibilityMode);
                    settings.clipDebugFrameDump =
                        data.value("debugFrameDump", settings.clipDebugFrameDump);
                    settings.clipEnhancement = data.value("enhancement", settings.clipEnhancement);
                    settings.clipCaptureMode = data.value("captureMode", settings.clipCaptureMode);
                    settings.clipTargetGame = data.value("targetGame", settings.clipTargetGame);
                    settings.clipSeconds = data.value("seconds", settings.clipSeconds) == 15 ? 15 : 30;
                    settings.clipFps = std::clamp(data.value("fps", settings.clipFps), 15, 240);
                    const int requestedHeight = data.value("height", settings.clipHeight);
                    settings.clipHeight = (requestedHeight == 0 || requestedHeight == 720 || requestedHeight == 1080 || requestedHeight == 1440 || requestedHeight == 2160) ? requestedHeight : 1080;
                    settings.clipHotkey = std::clamp(data.value("hotkey", settings.clipHotkey), 1, 255);
                    settings.clipHotkeyLabel = data.value("hotkeyLabel", settings.clipHotkeyLabel);
                    g_current = settings;
                }
                g_replayHotkey = settings.clipHotkey;
                saveSettings(g_settingsPath, settings);
                return "{\"success\":true}";
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
        });

        w.bind("nativeGetSystemToolsStatus", [](const std::string&) -> std::string {
#ifdef _WIN32
            auto readDword = [](HKEY root, const wchar_t* path, const wchar_t* name, DWORD fallback) {
                DWORD value = fallback, size = sizeof(value), type = 0;
                HKEY key = nullptr;
                if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
                    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(&value), &size) != ERROR_SUCCESS || type != REG_DWORD) value = fallback;
                    RegCloseKey(key);
                }
                return value;
            };
            bool running = false;
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W entry{}; entry.dwSize = sizeof(entry);
                if (Process32FirstW(snapshot, &entry)) do {
                    if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") == 0) { running = true; break; }
                } while (Process32NextW(snapshot, &entry));
                CloseHandle(snapshot);
            }
            nlohmann::json result;
            result["gameMode"] = readDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", L"AutoGameModeEnabled", 1) != 0;
            result["gameCapture"] = readDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR", L"HistoricalCaptureEnabled", 1) != 0;
            result["gameBar"] = readDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", L"ShowStartupPanel", 1) != 0;
            result["robloxRunning"] = running;
            return result.dump();
#else
            return R"({"gameMode":false,"gameCapture":false,"robloxRunning":false})";
#endif
        });

        w.bind("nativePickRobloxCompanionPrograms", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            return openRobloxCompanionPickerNative();
#else
            return nlohmann::json({{"success", false},
                {"error", "Companion programs can only be selected on Windows."}}).dump();
#endif
        });

        w.bind("nativeStartAntiCheatScan", [](const std::string& rawCatalogue) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(extractWebviewJsonPayload(rawCatalogue));
                if (!payload.contains("families") || !payload["families"].is_array())
                    return R"({"success":false,"error":"The anti-cheat catalogue is invalid."})";
                const std::string catalogueJson = payload.dump();
                const fs::path localRoot = std::getenv("LOCALAPPDATA")
                    ? fs::path(std::getenv("LOCALAPPDATA")) / "Y4hrware" : fs::path(exeDirectory());
                std::error_code directoryError; fs::create_directories(localRoot, directoryError);
                const fs::path reportPath = localRoot / "anticheat-report.json";
                const fs::path statusPath = localRoot / "anticheat-scan-status.json";
                std::error_code staleReportError;
                fs::remove(reportPath, staleReportError);
                {
                    std::ofstream status(statusPath, std::ios::binary | std::ios::trunc);
                    status << nlohmann::json{{"ready",false},{"state","preparing"},{"scannerVersion","1.3.5"}}.dump();
                }
                std::thread([catalogueJson, localRoot, reportPath, statusPath]() {
                  try {
                const fs::path scriptPath = fs::temp_directory_path() /
                    ("y4hrware-anticheat-" + std::to_string(GetCurrentProcessId()) + ".ps1");
                const fs::path cataloguePath = fs::temp_directory_path() /
                    ("y4hrware-anticheat-catalogue-" + std::to_string(GetCurrentProcessId()) + ".json");
                const fs::path parserZipPath = fs::temp_directory_path() /
                    ("y4hrware-anticheat-parser-" + std::to_string(GetCurrentProcessId()) + ".zip");
                { std::ofstream out(cataloguePath, std::ios::binary | std::ios::trunc); out << catalogueJson; }
                const std::string parserZip = decodeEmbeddedUi(AMCACHE_PARSER_ZIP_DATA, AMCACHE_PARSER_ZIP_DATA_SIZE);
                { std::ofstream out(parserZipPath, std::ios::binary | std::ios::trunc); out.write(parserZip.data(), static_cast<std::streamsize>(parserZip.size())); }
                const char* script = R"PS(param([string]$ParserZip,[string]$Catalogue,[string]$Report,[string]$Status)
$ErrorActionPreference='Stop'; $stamp=Get-Date -Format 'yyyyMMddHHmmss'
try { (Get-Process -Id $PID).PriorityClass='BelowNormal' } catch {}
$stage=Join-Path $env:TEMP "Y4hrware-AntiCheat-$stamp"; $mount=Join-Path $env:SystemDrive "Y4hrwareAC-$stamp"
$parserDir=Join-Path $env:TEMP "Y4hrware-ACParser-$stamp"; $shadow=$null
function Norm([object]$v){ return ([string]$v).ToLowerInvariant() -replace '\.exe$','' -replace '[^a-z0-9]','' }
$scanStarted=(Get-Date).ToUniversalTime().ToString('o');$lastProgressWrite=[DateTime]::MinValue
function WriteStatus([string]$state,[string]$stage,[string]$current,[int]$processed){
  if($current-and((Get-Date)-$lastProgressWrite).TotalMilliseconds-lt40){return}
  try {
    $json=[ordered]@{ready=$false;state=$state;stage=$stage;current=$current;processed=$processed;startedAt=$scanStarted;processId=$PID;adminApproved=$true;scannerVersion='1.3.5'}|ConvertTo-Json -Compress
    $temporary="$Status.$PID.tmp";[IO.File]::WriteAllText($temporary,$json,[Text.UTF8Encoding]::new($false));Move-Item -LiteralPath $temporary -Destination $Status -Force -ErrorAction Stop
    $script:lastProgressWrite=Get-Date
  } catch { Remove-Item -LiteralPath "$Status.$PID.tmp" -Force -ErrorAction SilentlyContinue }
}
try {
  WriteStatus 'scanning' 'Phase 1/2 · Preparing Windows Amcache' '' 0
  New-Item -ItemType Directory -Path $stage,$parserDir -Force|Out-Null
  $created=Invoke-CimMethod -ClassName Win32_ShadowCopy -MethodName Create -Arguments @{Volume='C:\';Context='ClientAccessible'}
  if(-not $created.ShadowID){throw 'Windows could not create a shadow copy.'}
  $shadow=Get-CimInstance Win32_ShadowCopy|Where-Object ID -eq $created.ShadowID|Select-Object -First 1
  & cmd.exe /d /c "mklink /d `"$mount`" `"$($shadow.DeviceObject)\`""|Out-Null
  $hive=Join-Path $mount 'Windows\AppCompat\Programs\Amcache.hve'; if(-not(Test-Path -LiteralPath $hive)){throw 'Amcache is unavailable.'}
  Copy-Item -LiteralPath $hive -Destination (Join-Path $stage 'Amcache.hve') -Force
  foreach($n in 'Amcache.hve.LOG1','Amcache.hve.LOG2'){$p=Join-Path $mount "Windows\AppCompat\Programs\$n";if(Test-Path $p){Copy-Item $p $stage -Force}}
  Expand-Archive -LiteralPath $ParserZip -DestinationPath $parserDir -Force
  $csv=Join-Path $stage 'csv';New-Item -ItemType Directory $csv -Force|Out-Null
  & (Join-Path $parserDir 'AmcacheParser.exe') -f (Join-Path $stage 'Amcache.hve') --csv $csv -i|Out-Null
  if($LASTEXITCODE -ne 0){throw "AmcacheParser failed ($LASTEXITCODE)."}
  $catalogueData=Get-Content -LiteralPath $Catalogue -Raw|ConvertFrom-Json
  $generic=@($catalogueData.genericAliases|ForEach-Object{Norm $_});$heuristicNames=New-Object 'System.Collections.Generic.HashSet[string]';foreach($nameValue in @($catalogueData.heuristicNameIndicators)){[void]$heuristicNames.Add((Norm $nameValue))};$found=@{};$rowsScanned=0
  $aliasOwners=@{};foreach($family in $catalogueData.families){foreach($aliasValue in $family.aliases){$alias=Norm $aliasValue;if(-not $alias-or$generic-contains$alias){continue};if(-not$aliasOwners.ContainsKey($alias)){$aliasOwners[$alias]=New-Object System.Collections.ArrayList};[void]$aliasOwners[$alias].Add($family)}}
  $aliasPattern=[regex]::new((@($aliasOwners.Keys|Sort-Object Length -Descending|ForEach-Object{[regex]::Escape($_)})-join'|'),[Text.RegularExpressions.RegexOptions]::Compiled)
  function CandidateAliases([string]$text){if(-not$text){return @()};return @($aliasPattern.Matches($text)|ForEach-Object{$_.Value}|Select-Object -Unique)}
  $fields=@{Name='filename';FileName='filename';ApplicationName='product_name';FullPath='path_component';LowerCaseLongPath='path_component';Path='path_component';OriginalFileName='original_filename';ProductName='product_name';FileDescription='file_description';Description='file_description';CompanyName='company_name';Publisher='company_name';PublisherName='company_name';SHA1='sha1';Hash='sha1';FileId='sha1'}
  $csvFiles=@(Get-ChildItem $csv -Filter '*.csv' -File)
  WriteStatus 'scanning' 'Phase 1/2 · Checking Amcache entries' '' 0
  $csvFiles|ForEach-Object{Import-Csv $_.FullName|ForEach-Object{
    $row=$_;$rowsScanned++
    if(((Get-Date)-$lastProgressWrite).TotalMilliseconds-ge 100){$display=[string]$row.Name;if(-not $display){$display=[string]$row.FileName};WriteStatus 'scanning' 'Phase 1/2 · Checking Amcache entries' ([IO.Path]::GetFileName($display)) $rowsScanned}
    $rowHits=@{};$hash=''
    foreach($property in $row.PSObject.Properties){
      if(-not $fields.ContainsKey($property.Name)){continue};$raw=[string]$property.Value;$value=Norm $raw;if(-not $value){continue}
      if($property.Name -in @('SHA1','Hash') -and $raw -match '^[a-fA-F0-9]{40}$'){$hash=$raw.ToLowerInvariant();continue}
      if($property.Name -eq 'FileId' -and $raw -match '^0000([a-fA-F0-9]{40})$'){$hash=$Matches[1].ToLowerInvariant();continue}
      $isPath=$property.Name -in @('FullPath','LowerCaseLongPath','Path');$isName=$property.Name -in @('Name','FileName','FullPath','LowerCaseLongPath','Path','OriginalFileName')
      $leaf=if($isName){Norm ([IO.Path]::GetFileNameWithoutExtension($raw))}else{$value};$parts=if($isPath){@($raw -split '[\\/]'|ForEach-Object{Norm $_})}else{@()}
      foreach($alias in CandidateAliases $value){foreach($family in $aliasOwners[$alias]){
        $suffix=if($leaf.StartsWith($alias)){$leaf.Substring($alias.Length)}else{''};$nameMatch=$leaf-eq$alias-or($leaf.StartsWith($alias)-and$suffix-match'^(v?[0-9]|x64|x86|release|client|loader|bootstrapper|ui)')
        $pathMatch=$false;if($isPath){foreach($part in $parts){$partSuffix=if($part.StartsWith($alias)){$part.Substring($alias.Length)}else{''};if($part-eq$alias-or($part.StartsWith($alias)-and$partSuffix-match'^(v?[0-9]|x64|x86|release|client|loader|bootstrapper|ui|hub|macro)')-or($alias.Length-ge5-and$part.Contains($alias))){$pathMatch=$true;break}}}
        $metadata=-not$isName-and$alias.Length-ge 6-and$value.Contains($alias);if(-not($nameMatch-or$pathMatch-or$metadata)){continue}
        $key=[string]$family.name;if(-not$rowHits.ContainsKey($key)){$rowHits[$key]=[ordered]@{family=$family;evidence=(New-Object System.Collections.Generic.HashSet[string])}};[void]$rowHits[$key].evidence.Add($fields[$property.Name])
      }}
    }
    foreach($hit in $rowHits.Values){$family=$hit.family;$evidence=$hit.evidence;$key=[string]$family.name;if(-not$found.ContainsKey($key)){$found[$key]=[ordered]@{family=$key;type=$family.type;confidence=if($evidence.Count-ge2){'high'}else{'medium'};evidence=@($evidence);sha1=$hash;firstSeen='';lastSeen=''}}else{$found[$key].evidence=@(($found[$key].evidence+$evidence)|Select-Object -Unique);if($found[$key].evidence.Count-ge2){$found[$key].confidence='high'};if($hash){$found[$key].sha1=$hash}}}
  }}
  $artifactDirectoriesFound=0
  foreach($artifact in @($catalogueData.artifactDirectories)){
    $artifactFamilyName=[string]$artifact.family;$family=$catalogueData.families|Where-Object{[string]$_.name -eq $artifactFamilyName}|Select-Object -First 1;if(-not$family){continue}
    foreach($base in @($env:LOCALAPPDATA,$env:APPDATA)){
      foreach($folderName in @($artifact.names)){
        if(-not$base-or-not$folderName){continue};$candidate=Join-Path $base ([string]$folderName)
        if(Test-Path -LiteralPath $candidate -PathType Container){$artifactDirectoriesFound++;$key=[string]$family.name;if(-not$found.ContainsKey($key)){$found[$key]=[ordered]@{family=$key;type=$family.type;confidence='medium';evidence=@('artifact_directory');sha1='';sha256='';firstSeen='';lastSeen=''}}elseif('artifact_directory'-notin$found[$key].evidence){$found[$key].evidence=@($found[$key].evidence+'artifact_directory'|Select-Object -Unique);if($found[$key].evidence.Count-ge2){$found[$key].confidence='high'}}}
      }
    }
  }
  $liveFilesScanned=0;$enumerationErrors=0;$signatureChecks=0;$seenFiles=New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
  WriteStatus 'scanning' 'Phase 2/2 · Checking local executables' '' 0
  $removableRoots=@(Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=2' -ErrorAction SilentlyContinue|ForEach-Object{"$($_.DeviceID)\"})
  $fixedRoots=@(Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=3' -ErrorAction SilentlyContinue|ForEach-Object{"$($_.DeviceID)\"})
  $roots=@($fixedRoots+$removableRoots|Where-Object{$_ -and (Test-Path -LiteralPath $_)}|Select-Object -Unique)
  function StreamExecutables([string]$root){
    $pending=New-Object 'System.Collections.Generic.Stack[string]';$pending.Push($root)
    while($pending.Count){
      $directory=$pending.Pop()
      try{$files=[IO.Directory]::GetFiles($directory,'*.exe',[IO.SearchOption]::TopDirectoryOnly)}catch{$script:enumerationErrors++;$files=@()}
      foreach($path in $files){[IO.FileInfo]::new($path)}
      try{$children=[IO.Directory]::GetDirectories($directory)}catch{$script:enumerationErrors++;$children=@()}
      foreach($child in $children){try{$attributes=[IO.File]::GetAttributes($child);if(($attributes-band[IO.FileAttributes]::ReparsePoint)-eq0){$pending.Push($child)}}catch{$script:enumerationErrors++}}
    }
  }
  $roots|ForEach-Object{StreamExecutables $_|ForEach-Object{
    $filePath=$_.FullName;if(-not$seenFiles.Add($filePath)){return}
    $file=$_;$liveFilesScanned++;WriteStatus 'scanning' 'Phase 2/2 · Checking local executables' $file.Name $liveFilesScanned;$leaf=Norm $file.BaseName;$parts=@($file.FullName -split '[\\/]'|ForEach-Object{Norm $_});$version=$null
    $fileHits=@{};try{$version=$file.VersionInfo}catch{$version=$null};$sources=@(@($leaf,'filename'));foreach($part in $parts){$sources+=,@($part,'path_component')}
    if($version){$sources+=,@((Norm $version.OriginalFilename),'original_filename'),@((Norm $version.ProductName),'product_name'),@((Norm $version.FileDescription),'file_description'),@((Norm $version.CompanyName),'company_name')}
    foreach($source in $sources){$text=[string]$source[0];$evidenceName=[string]$source[1];if(-not$text){continue};foreach($alias in CandidateAliases $text){
      $suffix=if($text.StartsWith($alias)){$text.Substring($alias.Length)}else{''};$strong=($text -eq $alias)-or($text.StartsWith($alias)-and($suffix -match '^(v?[0-9]|x64|x86|release|client|loader|bootstrapper|ui|hub|macro)'))
      if($evidenceName -eq 'path_component' -and $alias.Length -ge 5 -and $text.Contains($alias)){$strong=$true};if($evidenceName -notin @('filename','path_component','original_filename') -and $alias.Length -lt 6){$strong=$false};if(-not$strong){continue}
      foreach($family in $aliasOwners[$alias]){$key=[string]$family.name;if(-not$fileHits.ContainsKey($key)){$fileHits[$key]=[ordered]@{family=$family;evidence=(New-Object System.Collections.Generic.HashSet[string])}};[void]$fileHits[$key].evidence.Add($evidenceName)}
    }}
    if(-not$fileHits.Count){
      $rawBase=[string]$file.BaseName;$catalogueName=$heuristicNames.Contains($leaf);$randomName=$rawBase-match'(?i)^[a-f0-9]{16,}$';$doubleExtension=$rawBase-match'(?i)\.(pdf|jpg|png|txt|docx?)$';$systemImpersonation=$rawBase-match'(?i)^(svchost|csrss|lsass|services|runtimebroker|taskhost|conhost|winlogon|dwm|searchhost|sihost|smartscreen)$';$oddName=$catalogueName-or$randomName-or$doubleExtension-or$systemImpersonation
      $isRemovable=[bool]@($removableRoots|Where-Object{$file.FullName.StartsWith($_,[StringComparison]::OrdinalIgnoreCase)}).Count;$missingMetadata=-not$version-or(-not$version.CompanyName-and-not$version.ProductName-and-not$version.OriginalFilename)
      $baseScore=[int]$oddName+[int]$isRemovable+[int]$missingMetadata
      if($baseScore-ge2){$signatureChecks++;try{$unsigned=(Get-AuthenticodeSignature -LiteralPath $file.FullName).Status-ne'Valid'}catch{$unsigned=$true};$score=$baseScore+[int]$unsigned
        if($score-ge3){$heuristic=$catalogueData.families|Where-Object name-eq'Suspicious unknown executable'|Select-Object -First 1;$heuristicEvidence=New-Object System.Collections.Generic.HashSet[string];if($oddName){[void]$heuristicEvidence.Add('suspicious_name')};if($isRemovable){[void]$heuristicEvidence.Add('removable_media')};if($missingMetadata){[void]$heuristicEvidence.Add('missing_metadata')};if($unsigned){[void]$heuristicEvidence.Add('unsigned')};$fileHits['Suspicious unknown executable']=[ordered]@{family=$heuristic;evidence=$heuristicEvidence}}
      }
    }
    foreach($hit in $fileHits.Values){$family=$hit.family;$evidence=$hit.evidence;$key=[string]$family.name;$sha='';try{$sha=(Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}catch{};if(-not$found.ContainsKey($key)){$found[$key]=[ordered]@{family=$key;type=$family.type;confidence=if($evidence.Count-ge2){'high'}else{'medium'};evidence=@($evidence);sha1='';sha256=$sha;firstSeen='';lastSeen=''}}else{$found[$key].evidence=@(($found[$key].evidence+$evidence)|Select-Object -Unique);if($found[$key].evidence.Count-ge2){$found[$key].confidence='high'};if($sha){$found[$key].sha256=$sha}}}
  }}
  [ordered]@{scannerVersion='1.3.5';catalogueVersion=[string]$catalogueData.version;status='complete';detections=@($found.Values);scanStats=[ordered]@{rowsScanned=$rowsScanned;csvFiles=$csvFiles.Count;liveFilesScanned=$liveFilesScanned;artifactDirectoriesFound=$artifactDirectoriesFound;signatureChecks=$signatureChecks;scanRoots=$roots.Count;enumerationErrors=$enumerationErrors};createdAt=(Get-Date).ToUniversalTime().ToString('o')}|ConvertTo-Json -Depth 8|Set-Content -LiteralPath $Report -Encoding UTF8
}catch{[ordered]@{scannerVersion='1.3.5';catalogueVersion='';status='scan_failed';detections=@();error=$_.Exception.Message;createdAt=(Get-Date).ToUniversalTime().ToString('o')}|ConvertTo-Json -Depth 4|Set-Content -LiteralPath $Report -Encoding UTF8}
finally{if(Test-Path $mount){& cmd.exe /d /c "rmdir `"$mount`""|Out-Null};if($shadow){try{Invoke-CimMethod -InputObject $shadow -MethodName Delete|Out-Null}catch{}};Remove-Item $stage,$parserDir -Recurse -Force -ErrorAction SilentlyContinue;Remove-Item $ParserZip,$Catalogue,$PSCommandPath -Force -ErrorAction SilentlyContinue}
)PS";
                { std::ofstream out(scriptPath, std::ios::binary | std::ios::trunc); out.write(script, static_cast<std::streamsize>(std::strlen(script))); }
                const std::wstring arguments = L"-NoProfile -ExecutionPolicy Bypass -File \"" + scriptPath.wstring() +
                    L"\" -ParserZip \"" + parserZipPath.wstring() + L"\" -Catalogue \"" + cataloguePath.wstring() +
                    L"\" -Report \"" + reportPath.wstring() + L"\" -Status \"" + statusPath.wstring() + L"\"";
                {
                    std::ofstream status(statusPath, std::ios::binary | std::ios::trunc);
                    status << nlohmann::json{{"ready",false},{"state","waiting_for_admin"},{"scannerVersion","1.3.5"}}.dump();
                }
                const bool launched = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"runas",L"powershell.exe",arguments.c_str(),nullptr,SW_HIDE)) > 32;
                if (!launched) {
                    std::ofstream out(reportPath, std::ios::binary | std::ios::trunc);
                    out << nlohmann::json{{"scannerVersion","1.3.5"},{"catalogueVersion",""},{"status","scan_failed"},{"detections",nlohmann::json::array()},{"error","Administrator approval was cancelled."}}.dump();
                }
                  } catch (const std::exception& error) {
                    std::ofstream out(reportPath, std::ios::binary | std::ios::trunc);
                    out << nlohmann::json{{"scannerVersion","1.3.5"},{"catalogueVersion",""},{"status","scan_failed"},{"detections",nlohmann::json::array()},{"error",error.what()}}.dump();
                  }
                }).detach();
                return nlohmann::json{{"success",true},{"queued",true},{"reportPath",reportPath.string()}}.dump();
            } catch (const std::exception& error) { return nlohmann::json{{"success",false},{"error",error.what()}}.dump(); }
#else
            return R"({"success":false,"error":"Anti-cheat scanning is available on Windows only."})";
#endif
        });

        w.bind("nativeReadAntiCheatReport", [](const std::string&) -> std::string {
#ifdef _WIN32
            const fs::path path = std::getenv("LOCALAPPDATA") ? fs::path(std::getenv("LOCALAPPDATA")) / "Y4hrware" / "anticheat-report.json" : fs::path(exeDirectory()) / "anticheat-report.json";
            const fs::path statusPath = path.parent_path() / "anticheat-scan-status.json";
            if (!fs::exists(path)) {
                if (!fs::exists(statusPath)) return R"({"ready":false,"state":"idle"})";
                std::ifstream statusInput(statusPath, std::ios::binary); std::stringstream statusBuffer; statusBuffer << statusInput.rdbuf();
                try {
                    auto status=nlohmann::json::parse(statusBuffer.str());
                    if (status.value("state", "") == "scanning") {
                        const DWORD processId = static_cast<DWORD>(status.value("processId", 0));
                        bool running = false;
                        if (processId != 0) {
                            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
                            if (process) {
                                DWORD exitCode = 0;
                                running = GetExitCodeProcess(process, &exitCode) && exitCode == STILL_ACTIVE;
                                CloseHandle(process);
                            }
                        }
                        if (!running) {
                            std::error_code ignored; fs::remove(statusPath, ignored);
                            return R"({"ready":false,"state":"idle","interrupted":true})";
                        }
                    }
                    status["ready"]=false; return status.dump();
                }
                catch (...) { return R"({"ready":false,"state":"preparing"})"; }
            }
            std::ifstream input(path, std::ios::binary); std::stringstream buffer; buffer << input.rdbuf();
            try { auto result=nlohmann::json::parse(buffer.str()); result["ready"]=true; return result.dump(); }
            catch (...) { return R"({"ready":true,"status":"scan_failed","detections":[],"error":"The local scan report is invalid."})"; }
#else
            return R"({"ready":false})";
#endif
        });

        w.bind("nativeAcknowledgeAntiCheatReport", [](const std::string&) -> std::string {
#ifdef _WIN32
            const fs::path root = std::getenv("LOCALAPPDATA") ? fs::path(std::getenv("LOCALAPPDATA")) / "Y4hrware" : fs::path(exeDirectory());
            std::error_code reportError, statusError;
            fs::remove(root / "anticheat-report.json", reportError);
            fs::remove(root / "anticheat-scan-status.json", statusError);
            return nlohmann::json{{"success",!reportError && !statusError}}.dump();
#else
            return R"({"success":true})";
#endif
        });

        w.bind("nativeCreateForensicPackage", [](const std::string&) -> std::string {
#ifdef _WIN32
            try {
                const fs::path scriptPath = fs::temp_directory_path() /
                    ("y4hrware-forensic-export-" + std::to_string(GetCurrentProcessId()) + ".ps1");
                const fs::path parserZipPath = fs::temp_directory_path() /
                    ("y4hrware-amcache-parser-" + std::to_string(GetCurrentProcessId()) + ".zip");
                const std::string parserZip = decodeEmbeddedUi(AMCACHE_PARSER_ZIP_DATA, AMCACHE_PARSER_ZIP_DATA_SIZE);
                {
                    std::ofstream parserOutput(parserZipPath, std::ios::binary | std::ios::trunc);
                    if (!parserOutput) return R"({"success":false,"error":"Unable to prepare the embedded Amcache parser."})";
                    parserOutput.write(parserZip.data(), static_cast<std::streamsize>(parserZip.size()));
                }
                const char* script = R"PS(param([Parameter(Mandatory=$true)][string]$ParserZip)
$ErrorActionPreference = 'Stop'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$desktop = [Environment]::GetFolderPath('Desktop')
$stage = Join-Path $env:TEMP "Y4hrware-Forensic-$stamp"
$archive = Join-Path $desktop "Y4hrware-Forensic-$stamp.zip"
$shadow = $null
$mount = Join-Path $env:SystemDrive "Y4hrwareShadow-$stamp"
$parserDir = Join-Path $env:TEMP "Y4hrware-AmcacheParser-$stamp"
try {
  $Host.UI.RawUI.WindowTitle = 'Y4hrware forensic export'
  Write-Host '[1/5] Preparing the local export folder...' -ForegroundColor Cyan
  New-Item -ItemType Directory -Path $stage -Force | Out-Null
  @'
Y4hrware local forensic support package

This archive was created only after explicit user confirmation and Windows Administrator approval.
It contains parsed Windows Amcache data in CSV format and a textual export of the C: NTFS USN Journal.
The temporary raw Amcache hive and its logs were removed before this ZIP was created.
It was saved locally and was not uploaded automatically by Y4hrware.
'@ | Set-Content -LiteralPath (Join-Path $stage 'README.txt') -Encoding UTF8

  Write-Host '[2/5] Creating a Windows shadow copy...' -ForegroundColor Cyan
  $created = Invoke-CimMethod -ClassName Win32_ShadowCopy -MethodName Create -Arguments @{ Volume = 'C:\'; Context = 'ClientAccessible' }
  if (-not $created.ShadowID) { throw 'Windows could not create the required shadow copy.' }
  $shadow = Get-CimInstance Win32_ShadowCopy | Where-Object ID -eq $created.ShadowID | Select-Object -First 1
  if (-not $shadow) { throw 'The created shadow copy could not be opened.' }
  & cmd.exe /d /c "mklink /d `"$mount`" `"$($shadow.DeviceObject)\`"" | Out-Null
  if (-not (Test-Path -LiteralPath $mount)) { throw 'Windows could not mount the shadow copy.' }
  Write-Host '[3/5] Copying Amcache files...' -ForegroundColor Cyan
  $amcache = Join-Path $mount 'Windows\AppCompat\Programs'
  foreach ($name in @('Amcache.hve','Amcache.hve.LOG1','Amcache.hve.LOG2')) {
    $source = Join-Path $amcache $name
    if (Test-Path -LiteralPath $source) { Copy-Item -LiteralPath $source -Destination (Join-Path $stage $name) -Force }
  }

  $hiveFile = Join-Path $stage 'Amcache.hve'
  if (-not (Test-Path -LiteralPath $hiveFile)) { throw 'Amcache.hve was not found in the shadow copy.' }
  Write-Host '      Running the embedded official AmcacheParser...' -ForegroundColor Cyan
  New-Item -ItemType Directory -Path $parserDir -Force | Out-Null
  Expand-Archive -LiteralPath $ParserZip -DestinationPath $parserDir -Force
  $parserExe = Join-Path $parserDir 'AmcacheParser.exe'
  if (-not (Test-Path -LiteralPath $parserExe)) { throw 'The embedded AmcacheParser executable is missing.' }
  $amcacheOutput = Join-Path $stage 'AmcacheOutput'
  New-Item -ItemType Directory -Path $amcacheOutput -Force | Out-Null
  & $parserExe -f $hiveFile --csv $amcacheOutput -i
  if ($LASTEXITCODE -ne 0) { throw "AmcacheParser failed with exit code $LASTEXITCODE." }
  if (-not (Get-ChildItem -LiteralPath $amcacheOutput -Filter '*.csv' -File -ErrorAction SilentlyContinue)) {
    throw 'AmcacheParser did not create any CSV output.'
  }
  Get-ChildItem -LiteralPath $stage -Filter 'Amcache.hve*' -File -ErrorAction SilentlyContinue |
    ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue }

  Write-Host '[4/5] Exporting the USN Journal (this can take several minutes)...' -ForegroundColor Yellow
  & fsutil.exe usn readjournal C: | Out-File -LiteralPath (Join-Path $stage 'USNJournal.txt') -Encoding utf8 -Width 4096
  if ($LASTEXITCODE -ne 0) { throw "USN Journal export failed with exit code $LASTEXITCODE." }
  Write-Host '[5/5] Creating the ZIP archive...' -ForegroundColor Cyan
  Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $archive -CompressionLevel Optimal -Force
  Write-Host "Completed: $archive" -ForegroundColor Green
  Start-Sleep -Seconds 2
}
catch {
  Add-Type -AssemblyName PresentationFramework
  [System.Windows.MessageBox]::Show($_.Exception.Message, 'Y4hrware forensic export failed') | Out-Null
}
finally {
  if (Test-Path -LiteralPath $mount) { & cmd.exe /d /c "rmdir `"$mount`"" | Out-Null }
  if ($shadow) { try { Invoke-CimMethod -InputObject $shadow -MethodName Delete | Out-Null } catch {} }
  Remove-Item -LiteralPath $parserDir -Recurse -Force -ErrorAction SilentlyContinue
  Remove-Item -LiteralPath $ParserZip -Force -ErrorAction SilentlyContinue
  Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
  Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue
}
)PS";
                std::ofstream output(scriptPath, std::ios::binary | std::ios::trunc);
                if (!output) return R"({"success":false,"error":"Unable to prepare the local export helper."})";
                output.write(script, static_cast<std::streamsize>(std::strlen(script)));
                output.close();
                const std::wstring arguments = L"-NoProfile -ExecutionPolicy Bypass -File \"" + scriptPath.wstring() +
                    L"\" -ParserZip \"" + parserZipPath.wstring() + L"\"";
                const auto launched = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"runas", L"powershell.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
                if (!launched) {
                    std::error_code ignored; fs::remove(scriptPath, ignored); fs::remove(parserZipPath, ignored);
                    return R"({"success":false,"error":"Administrator approval was cancelled or PowerShell could not start."})";
                }
                return R"({"success":true,"message":"Administrator export started. The package will appear on your Desktop."})";
            } catch (const std::exception& error) {
                return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
            }
#else
            return R"({"success":false,"error":"Windows only."})";
#endif
        });

        w.bind("nativeSetWindowsTweak", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto data = nlohmann::json::parse(extractWebviewJsonPayload(req));
                const std::string name = data.value("name", std::string{});
                const bool enabled = data.value("enabled", false);
                const wchar_t* path = nullptr;
                const wchar_t* valueName = nullptr;
                DWORD value = enabled ? 1u : 0u;
                if (name == "gameMode") {
                    path = L"Software\\Microsoft\\GameBar";
                    valueName = L"AutoGameModeEnabled";
                } else if (name == "gameCapture") {
                    path = L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR";
                    valueName = L"HistoricalCaptureEnabled";
                    value = enabled ? 0u : 1u; // toggle represents disabling background capture
                } else if (name == "gameBar") {
                    path = L"Software\\Microsoft\\GameBar";
                    valueName = L"ShowStartupPanel";
                    value = enabled ? 0u : 1u; // toggle represents disabling Game Bar startup
                } else return R"({"success":false,"error":"Unknown Windows tweak."})";
                HKEY key = nullptr;
                if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
                    return R"({"success":false,"error":"Windows denied access to this setting."})";
                const LONG status = RegSetValueExW(key, valueName, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
                RegCloseKey(key);
                if (status == ERROR_SUCCESS && name == "gameCapture") {
                    auto restoreCaptureSetting = [](const wchar_t* settingPath, const wchar_t* settingName) {
                        HKEY settingKey = nullptr;
                        if (RegCreateKeyExW(HKEY_CURRENT_USER, settingPath, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &settingKey, nullptr) != ERROR_SUCCESS)
                            return false;
                        const DWORD enabledValue = 1;
                        const LONG setStatus = RegSetValueExW(settingKey, settingName, 0, REG_DWORD,
                            reinterpret_cast<const BYTE*>(&enabledValue), sizeof(enabledValue));
                        RegCloseKey(settingKey);
                        return setStatus == ERROR_SUCCESS;
                    };
                    const bool appCaptureRestored = restoreCaptureSetting(
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR", L"AppCaptureEnabled");
                    const bool gameDvrRestored = restoreCaptureSetting(
                        L"System\\GameConfigStore", L"GameDVR_Enabled");
                    if (!appCaptureRestored || !gameDvrRestored)
                        return R"({"success":false,"error":"The background capture preference was saved, but Windows did not allow all Game DVR capture settings to be re-enabled."})";
                }
                return status == ERROR_SUCCESS ? R"({"success":true})" : R"({"success":false,"error":"Unable to save this Windows setting."})";
            } catch (...) { return R"({"success":false,"error":"Invalid tweak request."})"; }
#else
            return R"({"success":false,"error":"Windows only."})";
#endif
        });

        w.bind("nativeRunRobloxRepair", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto data = nlohmann::json::parse(extractWebviewJsonPayload(req));
                const std::string action = data.value("action", std::string{});
                if (action != "cache" && action != "logs" && action != "processes" && action != "all" &&
                    action != "crashdumps" && action != "settings" && action != "compatibility" && action != "diagnostics")
                    return R"({"success":false,"error":"Unknown repair action."})";
                if (action == "processes" || action == "cache" || action == "all") {
                    std::lock_guard<std::mutex> injectorLock(g_fastFlagOperationMutex);
                    getInjector().killRoblox();
                }
                const char* local = std::getenv("LOCALAPPDATA");
                if (!local) return R"({"success":false,"error":"LOCALAPPDATA is unavailable."})";
                const fs::path robloxRoot = fs::path(local) / "Roblox";
                std::uintmax_t removed = 0;
                auto clearChildren = [&removed, &robloxRoot](const fs::path& target) {
                    std::error_code ec;
                    const fs::path normalizedRoot = robloxRoot.lexically_normal();
                    const fs::path normalizedTarget = target.lexically_normal();
                    const auto rootText = normalizedRoot.wstring();
                    const auto targetText = normalizedTarget.wstring();
                    if (targetText.size() <= rootText.size() || targetText.compare(0, rootText.size(), rootText) != 0 || !fs::exists(normalizedTarget, ec)) return;
                    for (const auto& entry : fs::directory_iterator(normalizedTarget, ec)) {
                        if (ec) break;
                        removed += fs::remove_all(entry.path(), ec);
                        ec.clear();
                    }
                };
                if (action == "cache" || action == "all") {
                    clearChildren(robloxRoot / "Downloads");
                    clearChildren(robloxRoot / "rbx-storage");
                    clearChildren(robloxRoot / "LocalStorage" / "http");
                }
                if (action == "logs" || action == "all") clearChildren(robloxRoot / "logs");
                if (action == "crashdumps" || action == "all") {
                    const fs::path dumps = fs::path(local) / "CrashDumps";
                    std::error_code ec;
                    if (fs::exists(dumps, ec)) for (const auto& entry : fs::directory_iterator(dumps, ec)) {
                        if (ec) break;
                        const std::wstring filename = entry.path().filename().wstring();
                        if (filename.rfind(L"RobloxPlayerBeta.exe.", 0) == 0 && entry.path().extension() == L".dmp") {
                            if (fs::remove(entry.path(), ec)) ++removed;
                            ec.clear();
                        }
                    }
                }
                if (action == "settings") {
                    const fs::path settings = robloxRoot / "GlobalBasicSettings_13.xml";
                    std::error_code ec;
                    if (fs::exists(settings, ec)) {
                        const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                        const fs::path backup = settings.parent_path() / ("GlobalBasicSettings_13.y4h-backup-" + std::to_string(stamp) + ".xml");
                        fs::copy_file(settings, backup, fs::copy_options::overwrite_existing, ec);
                        if (ec) return R"({"success":false,"error":"Unable to create the Roblox settings backup."})";
                        if (fs::remove(settings, ec)) ++removed;
                    }
                }
                if (action == "compatibility") {
                    HKEY key = nullptr;
                    const wchar_t* layers = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers";
                    if (RegOpenKeyExW(HKEY_CURRENT_USER, layers, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
                        std::vector<std::wstring> names;
                        for (DWORD index = 0;; ++index) {
                            wchar_t name[2048]{}; DWORD length = static_cast<DWORD>(std::size(name));
                            const LONG status = RegEnumValueW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr);
                            if (status == ERROR_NO_MORE_ITEMS) break;
                            if (status == ERROR_SUCCESS) {
                                std::wstring lowered(name, length);
                                std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
                                if (lowered.find(L"robloxplayerbeta.exe") != std::wstring::npos) names.emplace_back(name, length);
                            }
                        }
                        for (const auto& name : names) if (RegDeleteValueW(key, name.c_str()) == ERROR_SUCCESS) ++removed;
                        RegCloseKey(key);
                    }
                }
                if (action == "diagnostics") {
                    std::error_code ec;
                    std::size_t installs = 0, dumps = 0;
                    const fs::path versions = robloxRoot / "Versions";
                    if (fs::exists(versions, ec)) for (const auto& entry : fs::directory_iterator(versions, ec)) {
                        if (fs::exists(entry.path() / "RobloxPlayerBeta.exe", ec)) ++installs;
                        ec.clear();
                    }
                    const fs::path dumpRoot = fs::path(local) / "CrashDumps";
                    if (fs::exists(dumpRoot, ec)) for (const auto& entry : fs::directory_iterator(dumpRoot, ec)) {
                        const auto filename = entry.path().filename().wstring();
                        if (filename.rfind(L"RobloxPlayerBeta.exe.", 0) == 0 && entry.path().extension() == L".dmp") ++dumps;
                    }
                    const auto disk = fs::space(robloxRoot.parent_path(), ec);
                    const auto freeGb = ec ? 0 : disk.available / (1024ull * 1024ull * 1024ull);
                    nlohmann::json diagnostic{{"success", true}, {"installs", installs}, {"crashDumps", dumps}, {"freeGb", freeGb}};
                    diagnostic["message"] = std::to_string(installs) + " Roblox install(s) · " + std::to_string(dumps) + " crash dump(s) · " + std::to_string(freeGb) + " GB free.";
                    return diagnostic.dump();
                }
                nlohmann::json result{{"success", true}, {"removed", removed}};
                result["message"] = action == "processes" ? "Roblox processes closed." : "Roblox cleanup completed (" + std::to_string(removed) + " items removed).";
                return result.dump();
            } catch (const std::exception& error) {
                return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
            }
#else
            return R"({"success":false,"error":"Windows only."})";
#endif
        });

        w.bind("nativeSetUiStartupDuration", [](const std::string& req) -> std::string {
            try {
                const auto args = nlohmann::json::parse(req);
                const auto value = args.is_array() && !args.empty() && args[0].is_number_integer()
                    ? args[0].get<long long>() : -1;
                if (value < 0 || value > 120000) return R"({"success":false,"error":"startup duration is invalid"})";
                long long unset = -1;
                g_uiStartupDurationMs.compare_exchange_strong(unset, value);
                return R"({"success":true})";
            } catch (const std::exception& error) {
                return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
            }
        });

        w.bind("nativeExpandAppWindow", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto args = nlohmann::json::parse(req);
                const auto durationMs = args.is_array() && !args.empty() &&
                        args[0].is_number_integer()
                    ? args[0].get<long long>() : -1;
                if (durationMs < 0 || durationMs > 2000)
                    return R"({"success":false,"error":"window animation duration is invalid"})";
                std::string error;
                if (!expandMainWindow(static_cast<UINT>(durationMs), error))
                    return nlohmann::json{{"success", false}, {"error", error}}.dump();
                return R"({"success":true})";
            } catch (const std::exception& error) {
                return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
            }
#else
            return R"({"success":false,"error":"Windows only."})";
#endif
        });

        w.bind("nativeGetPerformanceSnapshot", [](const std::string&) -> std::string {
#ifdef _WIN32
            const auto snapshotStarted = std::chrono::steady_clock::now();
            auto toU64 = [](FILETIME value) {
                ULARGE_INTEGER result{}; result.LowPart=value.dwLowDateTime; result.HighPart=value.dwHighDateTime; return result.QuadPart;
            };
            const DWORD rootPid = GetCurrentProcessId();
            std::unordered_map<DWORD, std::wstring> names;
            std::unordered_map<DWORD, std::vector<DWORD>> children;
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W entry{}; entry.dwSize = sizeof(entry);
                if (Process32FirstW(snapshot, &entry)) {
                    do {
                        names[entry.th32ProcessID] = entry.szExeFile;
                        children[entry.th32ParentProcessID].push_back(entry.th32ProcessID);
                    } while (Process32NextW(snapshot, &entry));
                }
                CloseHandle(snapshot);
            }
            std::unordered_set<DWORD> appProcessIds{rootPid};
            std::vector<std::pair<DWORD, int>> pendingProcesses{{rootPid, 0}};
            while (!pendingProcesses.empty()) {
                const auto [pid, depth] = pendingProcesses.back();
                pendingProcesses.pop_back();
                if (depth >= 11) continue;
                const auto found = children.find(pid);
                if (found == children.end()) continue;
                for (const DWORD childPid : found->second) {
                    if (appProcessIds.insert(childPid).second)
                        pendingProcesses.emplace_back(childPid, depth + 1);
                }
            };
            auto belongsToApp = [&](DWORD pid) { return appProcessIds.count(pid) != 0; };
            SIZE_T totalWorkingSet = 0, webViewWorkingSet = 0;
            ULONGLONG kernelNow = 0, userNow = 0, webViewKernelNow = 0, webViewUserNow = 0;
            int processCount = 0, webViewProcessCount = 0;
            for (const auto& [pid, name] : names) {
                if (!belongsToApp(pid)) continue;
                HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
                if (!process) continue;
                PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory);
                FILETIME creation{}, exit{}, kernel{}, user{};
                const bool hasMemory = GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
                const bool hasTimes = GetProcessTimes(process, &creation, &exit, &kernel, &user);
                std::wstring lowerName = name;
                std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), ::towlower);
                const bool isWebView = lowerName.find(L"msedgewebview2") != std::wstring::npos;
                if (hasMemory) {
                    totalWorkingSet += memory.WorkingSetSize;
                    if (isWebView) webViewWorkingSet += memory.WorkingSetSize;
                }
                if (hasTimes) {
                    kernelNow += toU64(kernel); userNow += toU64(user);
                    if (isWebView) { webViewKernelNow += toU64(kernel); webViewUserNow += toU64(user); }
                }
                ++processCount;
                if (isWebView) ++webViewProcessCount;
                CloseHandle(process);
            }
            int appThreadCount = 0;
            HANDLE threadSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            if (threadSnapshot != INVALID_HANDLE_VALUE) {
                THREADENTRY32 threadEntry{};
                threadEntry.dwSize = sizeof(threadEntry);
                if (Thread32First(threadSnapshot, &threadEntry)) {
                    do {
                        if (belongsToApp(threadEntry.th32OwnerProcessID)) ++appThreadCount;
                    } while (Thread32Next(threadSnapshot, &threadEntry));
                }
                CloseHandle(threadSnapshot);
            }
            static ULONGLONG previousKernel = 0, previousUser = 0, previousWebViewKernel = 0,
                             previousWebViewUser = 0, previousTick = 0;
            const ULONGLONG now = GetTickCount64();
            const unsigned logicalProcessorCount = std::max(1u, std::thread::hardware_concurrency());
            double cpu = 0;
            double webViewCpu = 0;
            if (previousTick && now > previousTick) {
                const ULONGLONG totalDelta = kernelNow >= previousKernel && userNow >= previousUser
                    ? (kernelNow - previousKernel) + (userNow - previousUser) : 0;
                const ULONGLONG webViewDelta = webViewKernelNow >= previousWebViewKernel && webViewUserNow >= previousWebViewUser
                    ? (webViewKernelNow - previousWebViewKernel) + (webViewUserNow - previousWebViewUser) : 0;
                cpu = 100.0 * double(totalDelta) /
                    (double(now - previousTick) * 10000.0 * logicalProcessorCount);
                webViewCpu = 100.0 * double(webViewDelta) /
                    (double(now - previousTick) * 10000.0 * logicalProcessorCount);
            }
            previousTick=now; previousKernel=kernelNow; previousUser=userNow;
            previousWebViewKernel=webViewKernelNow; previousWebViewUser=webViewUserNow;
            return nlohmann::json({
                {"cpuPercent", std::clamp(cpu, 0.0, 100.0)},
                {"ramMb", double(totalWorkingSet) / (1024.0 * 1024.0)},
                {"webViewCpuPercent", std::clamp(webViewCpu, 0.0, 100.0)},
                {"webViewRamMb", double(webViewWorkingSet) / (1024.0 * 1024.0)},
                {"processCount", processCount},
                {"webViewProcessCount", webViewProcessCount},
                {"appThreadCount", appThreadCount},
                {"logicalProcessorCount", static_cast<int>(logicalProcessorCount)},
                {"uiStartupDurationMs", g_uiStartupDurationMs.load()},
                {"snapshotDurationMs", std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - snapshotStarted).count()}
            }).dump();
#else
            return R"({"cpuPercent":0,"ramMb":0,"webViewCpuPercent":0,"webViewRamMb":0,"webViewProcessCount":0,"threads":0})";
#endif
        });


        w.bind("nativeExportSafeDiagnostic", [](const std::string&) -> std::string {
#ifdef _WIN32
            try {
                wchar_t documents[MAX_PATH]{};
                if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents)))
                    return R"({"success":false,"error":"Documents folder is unavailable."})";
                const fs::path destination = fs::path(documents) / "Y4hrware-diagnostic.json";
                nlohmann::json report{
                    {"appVersion", kY4hrwareVersion},
                    {"platform", "Windows"},
                    {"settingsReadable", !g_settingsPath.empty()},
                    {"autoInjectEnabled", g_current.autoInject},
                    {"macroSystemEnabled", g_current.macroSystemEnabled},
                    {"disabledModules", g_current.disabledModules},
                    {"note", "This report excludes license keys, session tokens, usernames, macros and file paths."}
                };
                std::ofstream output(destination, std::ios::binary | std::ios::trunc);
                if (!output) return R"({"success":false,"error":"Diagnostic file could not be created."})";
                output << report.dump(2);
                output.flush();
                if (!output.good()) return R"({"success":false,"error":"Diagnostic file could not be completed."})";
                return nlohmann::json({{"success", true}, {"path", destination.string()}}).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return R"({"success":false,"error":"Windows only."})";
#endif
        });

        w.bind("nativeExportBackup", [](const std::string& req) -> std::string {
            try {
                nlohmann::json backup;
                backup["format"] = "y4hrware-backup-v1";
                backup["createdAt"] = std::time(nullptr);
                backup["settings"] = nlohmann::json::parse(serializeSettings(g_current));
                backup["localData"] = nlohmann::json::parse(stripArrayWrapper(req));
                backup["files"] = nlohmann::json::object();
                for (const char* folderName : {"presets", "macro", "macros"}) {
                    fs::path folder = fs::path(exeDirectory()) / folderName;
                    std::error_code ec;
                    if (!fs::exists(folder, ec)) continue;
                    for (const auto& entry : fs::recursive_directory_iterator(folder, ec)) {
                        if (!entry.is_regular_file() || entry.file_size() > 1024 * 1024) continue;
                        std::ifstream input(entry.path(), std::ios::binary);
                        std::ostringstream content; content << input.rdbuf();
                        backup["files"][fs::relative(entry.path(), exeDirectory()).generic_string()] = content.str();
                    }
                }
                const fs::path macroDisplayPath = fs::path(exeDirectory()) / "macro-display.json";
                if (fs::is_regular_file(macroDisplayPath) && fs::file_size(macroDisplayPath) <= 1024 * 1024) {
                    std::ifstream input(macroDisplayPath, std::ios::binary);
                    std::ostringstream content;
                    content << input.rdbuf();
                    backup["files"]["macro-display.json"] = content.str();
                }
                wchar_t documents[MAX_PATH]{};
                SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, documents);
                fs::path output = fs::path(documents) / "Y4hrware-backup.json";
                std::ofstream file(output, std::ios::binary | std::ios::trunc);
                file << backup.dump(2);
                return nlohmann::json({{"success",true},{"path",output.string()}}).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success",false},{"error",error.what()}}).dump();
            }
        });

        w.bind("nativeRestoreBackup", [](const std::string&) -> std::string {
            try {
                wchar_t documents[MAX_PATH]{};
                SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, documents);
                fs::path inputPath = fs::path(documents) / "Y4hrware-backup.json";
                std::ifstream file(inputPath, std::ios::binary);
                nlohmann::json backup; file >> backup;
                if (backup.value("format", "") != "y4hrware-backup-v1") throw std::runtime_error("Invalid backup format");
                if (backup.contains("settings")) {
                    Settings settings = parseSettings(backup["settings"].dump());
                    {
                        std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
                        g_current = settings;
                    }
                    g_macroMergeRepeatedSendKeys.store(
                        settings.macroMergeRepeatedSendKeys, std::memory_order_relaxed);
                    saveSettings(g_settingsPath, settings);
                }
                if (backup.contains("files") && backup["files"].is_object()) {
                    for (auto& [relative, content] : backup["files"].items()) {
                        fs::path rel(relative);
                        if (rel.is_absolute() || relative.find("..") != std::string::npos || !content.is_string()) continue;
                        fs::path output = fs::path(exeDirectory()) / rel;
                        fs::create_directories(output.parent_path());
                        std::ofstream restored(output, std::ios::binary | std::ios::trunc);
                        restored << content.get<std::string>();
                    }
                }
                return nlohmann::json({{"success",true},{"localData",backup.value("localData",nlohmann::json::object())}}).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success",false},{"error",error.what()}}).dump();
            }
        });

        // (debug bridge removed)

        w.bind("nativeConsumePendingRobloxLaunchUri", [](const std::string&) -> std::string {
#ifdef _WIN32
            std::wstring uri = std::move(g_pendingRobloxLaunchUri);
            g_pendingRobloxLaunchUri.clear();
            const auto settings = currentSettingsSnapshot();
            const auto actions = y4hr::bootstrapper::decideRobloxStartupActions(
                y4h_current_app_profile::id,
                settings.robloxProtocolHandlerEnabled,
                settings.robloxProtocolHandlerConfigured,
                false, false, !uri.empty());
            if (!uri.empty() && !actions.consumePendingUri) {
                return nlohmann::json({{"success", false},
                    {"error", "Y4hrstrap Roblox link handling is disabled."}}).dump();
            }
            return nlohmann::json({{"success", true}, {"uri", wideToUtf8(uri)}}).dump();
#else
            return nlohmann::json({{"success", false},
                {"error", "Roblox links can only be opened by the Windows desktop app."}}).dump();
#endif
        });

        w.bind("nativeLaunchRobloxUri", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (!payload.is_object() || !payload.contains("uri") ||
                    !payload["uri"].is_string()) {
                    throw std::runtime_error("The Roblox launch link is invalid.");
                }
                const std::string uriText = payload["uri"].get<std::string>();
                const int uriLength = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                    uriText.data(), static_cast<int>(uriText.size()), nullptr, 0);
                if (uriLength <= 0) throw std::runtime_error("The Roblox launch link is not valid UTF-8.");
                std::wstring uri(static_cast<size_t>(uriLength), L'\0');
                if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                        uriText.data(), static_cast<int>(uriText.size()), uri.data(), uriLength) != uriLength) {
                    throw std::runtime_error("The Roblox launch link could not be decoded.");
                }
                if (!g_robloxBootstrapSplashWindow) {
                    if (!createRobloxBootstrapSplashWindow()) {
                        throw std::runtime_error("Y4hrware could not create the Roblox launch splash.");
                    }
                    if (g_mainWindow) ShowWindow(g_mainWindow, SW_HIDE);
                }
                if (!g_robloxCloseAppWhenGameExits) {
                    g_robloxBootstrapPreexistingProcesses = snapshotRobloxProcessIds();
                    g_robloxBootstrapSawGameWindow = false;
                    g_robloxBootstrapSplashReady = false;
                    g_robloxBootstrapSplashTimedOut = false;
                }
                g_robloxBootstrapSplashStartedAt = GetTickCount64();
                g_robloxBootstrapSplashCloseAt = 0;
                ShowWindow(g_robloxBootstrapSplashWindow, SW_SHOWNOACTIVATE);
                std::string error;
                if (!y4hr::bootstrapper::launchRobloxUri(uri, error)) {
                    g_robloxCloseAppWhenGameExits = false;
                    setRobloxBootstrapSplashStatus(
                        L"Roblox could not be started. Check Y4hrware for details.", 7000);
                    showMainWindowFromTray();
                    throw std::runtime_error(error.empty() ? "Y4hrware could not start Roblox." : error);
                }
                g_robloxCloseAppWhenGameExits = true;
                g_robloxBootstrapMonitorDeadline = GetTickCount64() + 120000;
                SetTimer(g_robloxBootstrapSplashWindow, kRobloxBootstrapSplashTimer, 500, nullptr);
                return nlohmann::json({{"success", true}}).dump();
            } catch (const std::exception& error) {
                g_robloxCloseAppWhenGameExits = false;
                if (g_robloxBootstrapSplashWindow) {
                    setRobloxBootstrapSplashStatus(
                        L"Roblox could not be started. Check Y4hrware for details.", 7000);
                    showMainWindowFromTray();
                }
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return nlohmann::json({{"success", false},
                {"error", "Roblox links can only be opened by the Windows desktop app."}}).dump();
#endif
        });

        w.bind("nativeReportRobloxLaunchError", [](const std::string& req) -> std::string {
#ifdef _WIN32
            g_robloxCloseAppWhenGameExits = false;
            const std::string message = extractSingleStringArg(req);
            const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                message.data(), static_cast<int>(message.size()), nullptr, 0);
            std::wstring wideMessage;
            if (length > 0) {
                wideMessage.resize(static_cast<size_t>(length));
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                    message.data(), static_cast<int>(message.size()), wideMessage.data(), length);
            }
            setRobloxBootstrapSplashStatus(
                wideMessage.empty() ? L"Roblox could not be started. Check Y4hrware for details."
                                    : wideMessage,
                7000);
            showMainWindowFromTray();
            return nlohmann::json({{"success", true}}).dump();
#else
            return nlohmann::json({{"success", false},
                {"error", "Roblox launch errors can only be reported by the Windows desktop app."}}).dump();
#endif
        });

        w.bind("nativeGetRobloxProtocolHandler", [](const std::string&) -> std::string {
#ifdef _WIN32
            if (std::string_view(y4h_current_app_profile::id) != "strap") {
                return nlohmann::json({{"success", false},
                    {"error", "Roblox link handling is managed by Y4hrstrap."}}).dump();
            }
            const auto status = y4hr::bootstrapper::getProtocolHandlerStatus();
            return nlohmann::json({
                {"success", true},
                {"enabled", status.enabled && status.ownedByY4hrware},
                {"ownedByY4hrware", status.ownedByY4hrware}
            }).dump();
#else
            return nlohmann::json({{"success", false},
                {"error", "Roblox link handling is only available on Windows."}}).dump();
#endif
        });

        w.bind("nativeSetRobloxProtocolHandler", [&](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                if (std::string_view(y4h_current_app_profile::id) != "strap") {
                    return nlohmann::json({{"success", false},
                        {"error", "Roblox link handling can only be changed in Y4hrstrap."}}).dump();
                }
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (!payload.is_object() || !payload.contains("enabled") ||
                    !payload["enabled"].is_boolean()) {
                    return nlohmann::json({{"success", false},
                        {"error", "Choose whether Y4hrware should open Roblox links."}}).dump();
                }
                const bool enabled = payload["enabled"].get<bool>();
                const auto previousStatus = y4hr::bootstrapper::getProtocolHandlerStatus();
                const bool wasEnabled = previousStatus.enabled && previousStatus.ownedByY4hrware;
                std::wstring executableBuffer(32768, L'\0');
                const DWORD executableLength = GetModuleFileNameW(
                    nullptr, executableBuffer.data(), static_cast<DWORD>(executableBuffer.size()));
                if (!executableLength || executableLength >= executableBuffer.size()) {
                    return nlohmann::json({{"success", false},
                        {"error", "Could not determine the Y4hrware program location."}}).dump();
                }
                executableBuffer.resize(executableLength);
                std::string error;
                if (!y4hr::bootstrapper::setProtocolHandlerEnabled(
                        enabled, fs::path(executableBuffer), error)) {
                    return nlohmann::json({{"success", false},
                        {"error", error.empty() ? "Could not update Roblox link handling." : error}}).dump();
                }
                Settings updated = currentSettingsSnapshot();
                updated.robloxProtocolHandlerEnabled = enabled;
                updated.robloxProtocolHandlerConfigured = true;
                if (!saveSettings(g_settingsPath, updated)) {
                    std::string rollbackError;
                    y4hr::bootstrapper::setProtocolHandlerEnabled(
                        wasEnabled, fs::path(executableBuffer), rollbackError);
                    std::string message = "Roblox link handling changed, but the setting could not be saved.";
                    if (!rollbackError.empty()) message += " Rollback issue: " + rollbackError;
                    return nlohmann::json({{"success", false},
                        {"error", message}}).dump();
                }
                {
                    std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
                    g_current = updated;
                }
                const auto currentStatus = y4hr::bootstrapper::getProtocolHandlerStatus();
                return nlohmann::json({
                    {"success", true},
                    {"enabled", currentStatus.enabled && currentStatus.ownedByY4hrware},
                    {"ownedByY4hrware", currentStatus.ownedByY4hrware}
                }).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return nlohmann::json({{"success", false},
                {"error", "Roblox link handling is only available on Windows."}}).dump();
#endif
        });

        w.bind("nativeSaveSettings", [&](const std::string& req) -> std::string {
            std::string payload = stripArrayWrapper(req);
            const Settings previousSettings = currentSettingsSnapshot();
            const std::string preservedOwnerOverrides = previousSettings.ownerMacroOverridesJson;
            const std::string preservedOwnerCommands = previousSettings.ownerMacroCommandsJson;
            Settings parsed = parseSettings(payload);
            if (payload.find("\"ownerMacroOverridesJson\"") == std::string::npos) {
                parsed.ownerMacroOverridesJson = preservedOwnerOverrides;
            }
            if (payload.find("\"ownerMacroCommandsJson\"") == std::string::npos) {
                parsed.ownerMacroCommandsJson = preservedOwnerCommands;
            }
            if (payload.find("\"robloxProtocolHandlerEnabled\"") == std::string::npos) {
                parsed.robloxProtocolHandlerEnabled = previousSettings.robloxProtocolHandlerEnabled;
            }
            if (payload.find("\"robloxProtocolHandlerConfigured\"") == std::string::npos) {
                parsed.robloxProtocolHandlerConfigured = previousSettings.robloxProtocolHandlerConfigured;
            }
            if (payload.find("\"autoCleanRobloxCache\"") == std::string::npos) {
                parsed.autoCleanRobloxCache = previousSettings.autoCleanRobloxCache;
            }
            if (payload.find("\"robloxWindowTitle\"") == std::string::npos) {
                parsed.robloxWindowTitle = previousSettings.robloxWindowTitle;
            }
            if (payload.find("\"robloxWindowIconPath\"") == std::string::npos) {
                parsed.robloxWindowIconPath = previousSettings.robloxWindowIconPath;
            }
            if (payload.find("\"robloxAutoLaunchPrograms\"") == std::string::npos) {
                parsed.robloxAutoLaunchProgramsJson = previousSettings.robloxAutoLaunchProgramsJson;
            }
            if (payload.find("\"macroMergeRepeatedSendKeys\"") == std::string::npos) {
                parsed.macroMergeRepeatedSendKeys = previousSettings.macroMergeRepeatedSendKeys;
            }
            if (payload.find("\"overlayCaptureProtection\"") == std::string::npos) {
                parsed.overlayCaptureProtection = previousSettings.overlayCaptureProtection;
            }
            if (payload.find("\"overlayLiquidGlass\"") == std::string::npos) {
                parsed.overlayLiquidGlass = previousSettings.overlayLiquidGlass;
            }
            if (payload.find("\"musicOverlayX\"") == std::string::npos) {
                parsed.musicOverlayX = previousSettings.musicOverlayX;
            }
            if (payload.find("\"musicOverlayY\"") == std::string::npos) {
                parsed.musicOverlayY = previousSettings.musicOverlayY;
            }
            if (payload.find("\"musicLyricsOverlayX\"") == std::string::npos) {
                parsed.musicLyricsOverlayX = previousSettings.musicLyricsOverlayX;
            }
            if (payload.find("\"musicLyricsOverlayY\"") == std::string::npos) {
                parsed.musicLyricsOverlayY = previousSettings.musicLyricsOverlayY;
            }
            {
                std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
                g_current = parsed;
            }
            g_macroSystemHotkeyEnabled = parsed.macroSystemHotkeyEnabled;
            g_macroMergeRepeatedSendKeys.store(
                parsed.macroMergeRepeatedSendKeys, std::memory_order_relaxed);
#ifdef _WIN32
            updateWindowsAutoStart(parsed.autoStart);
            syncMacroOverlayFromSettings(parsed);
#endif
            g_multiInstance = parsed.multiInstance;
            g_macroOverlayVisible.store(parsed.macroOverlayEnabled);
            g_macroOverlayX.store(parsed.macroOverlayX);
            g_macroOverlayY.store(parsed.macroOverlayY);
            updateMacroOverlayWindow();
            if (!saveSettings(g_settingsPath, parsed)) {
                const Settings persisted = loadSettings(g_settingsPath);
                {
                    std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
                    g_current = persisted;
                }
#ifdef _WIN32
                updateExistingOverlayCaptureProtection(persisted.overlayCaptureProtection);
#endif
                return nlohmann::json({{"success", false}, {"error", "Settings could not be written safely."}}).dump();
            }
            const Settings persisted = loadSettings(g_settingsPath);
            {
                std::lock_guard<std::mutex> lock(g_currentSettingsMutex);
                g_current = persisted;
            }
#ifdef _WIN32
            updateExistingOverlayCaptureProtection(persisted.overlayCaptureProtection);
#endif
            return serializeSettings(persisted);
        });

        // ---- native <-> JS bridge: custom titlebar buttons ----
        w.bind("appMinimize", [&w](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            auto hwndResult = w.window();
            if (hwndResult.ok()) {
                ShowWindow(static_cast<HWND>(hwndResult.value()), SW_HIDE);
            }
#endif
            return "true";
        });

        w.bind("appClose", [&w](const std::string& /*req*/) -> std::string {
            if (!saveSettings(g_settingsPath, g_current)) {
                return "{\"success\":false,\"error\":\"settings could not be saved before closing\"}";
            }
#ifdef _WIN32
            g_macroHotkeysThreadRunning = false;
            g_lagThreadRunning = false;
            g_multiInstanceThreadRunning = false;
            g_macroSystemEnabled = false;
            for (auto& flag : g_macroThreadFlags) flag.store(false);
            const auto hwndResult = w.window();
            if (hwndResult.ok()) ShowWindow(static_cast<HWND>(hwndResult.value()), SW_HIDE);
#endif
            appendStartupLog("shutdown: close accepted; stopping background workers");
            w.terminate();
            return "true";
        });

        w.bind("nativeStartDrag", [&w](const std::string& /*req*/) -> std::string {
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

        w.bind("nativeOpenUrl", [](const std::string& req) -> std::string {
            openExternalUrl(extractSingleStringArg(req));
            return "true";
        });

        w.bind("nativeGetChangelog", [](const std::string&) -> std::string {
            return nlohmann::json({
                {"success", true},
                {"currentVersion", kY4hrwareVersion},
                {"markdown", decodeEmbeddedUi(CHANGELOG_MARKDOWN_DATA, CHANGELOG_MARKDOWN_DATA_SIZE)}
            }).dump();
        });

        w.bind("nativeOpenRobloxAccountProfile", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                return openRobloxAccountProfile(payload.value("profileId", ""), payload.value("placeId", "")).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativeResolveRobloxAccount", [](const std::string& req) -> std::string {
#ifdef _WIN32
            return resolveRobloxPublicAccount(extractSingleStringArg(req));
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativeDeleteRobloxAccountProfile", [](const std::string& req) -> std::string {
#ifdef _WIN32
            const std::wstring safeId = safeRobloxProfileId(extractSingleStringArg(req));
            if (safeId.empty()) return R"({"success":false,"error":"Invalid account profile."})";
            std::error_code error;
            const fs::path root = robloxAccountProfilesRoot();
            const fs::path target = root / safeId;
            fs::remove_all(target, error);
            return nlohmann::json({{"success", !error},
                {"error", error ? "Close the account window before removing it." : ""}}).dump();
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativeResolveRobloxPlayerServer", [](const std::string& req) -> std::string {
#ifdef _WIN32
            return resolveRobloxPlayerServer(extractSingleStringArg(req));
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativeFindBloxFruitsServer", [](const std::string&) -> std::string {
#ifdef _WIN32
            return findBloxFruitsPublicServer();
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativeGetRobloxServerStatus", [](const std::string&) -> std::string {
#ifdef _WIN32
            const auto snapshot = readCurrentRobloxServerLog();
            nlohmann::json rpcMessages = nlohmann::json::array();
            for (const auto& message : snapshot.rpcMessages) {
                nlohmann::json item{
                    {"id", message.id},
                    {"command", message.update.command == y4hr::robloxrpc::Command::SetRichPresence
                        ? "SetRichPresence" : "SetLaunchData"}
                };
                const auto serializeImage = [](const std::optional<y4hr::robloxrpc::Image>& image) {
                    nlohmann::json result = nlohmann::json::object();
                    if (!image) return result;
                    result["clear"] = image->clear;
                    result["reset"] = image->reset;
                    if (image->assetId) result["assetId"] = std::to_string(*image->assetId);
                    if (image->hoverText) result["hoverText"] = *image->hoverText;
                    return result;
                };
                if (message.update.details) item["details"] = *message.update.details;
                if (message.update.state) item["state"] = *message.update.state;
                if (message.update.smallImage) item["smallImage"] = serializeImage(message.update.smallImage);
                if (message.update.largeImage) item["largeImage"] = serializeImage(message.update.largeImage);
                if (message.update.hasTimeStart) {
                    item["timeStart"] = message.update.timeStart
                        ? nlohmann::json(*message.update.timeStart) : nlohmann::json(nullptr);
                }
                if (message.update.hasTimeEnd) {
                    item["timeEnd"] = message.update.timeEnd
                        ? nlohmann::json(*message.update.timeEnd) : nlohmann::json(nullptr);
                }
                if (message.update.launchData) item["data"] = *message.update.launchData;
                rpcMessages.push_back(std::move(item));
            }
            return nlohmann::json({
                {"success", true}, {"connected", snapshot.connected},
                {"jobId", snapshot.jobId}, {"placeId", snapshot.placeId},
                {"universeId", snapshot.universeId},
                {"datacenterId", snapshot.datacenterId},
                {"rpcMessages", std::move(rpcMessages)},
                {"hasInvalidRpcMessage", snapshot.hasInvalidRpcMessage}
            }).dump();
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativeResolveRobloxAssetThumbnail", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                const std::string assetId = payload.value("assetId", std::string{});
                if (assetId.empty() || assetId.size() > 20 ||
                    !std::all_of(assetId.begin(), assetId.end(), [](unsigned char ch) {
                        return std::isdigit(ch) != 0;
                    })) {
                    throw std::runtime_error("Invalid Roblox image asset ID.");
                }
                std::uint64_t numericAssetId = 0;
                const auto parsed = std::from_chars(
                    assetId.data(), assetId.data() + assetId.size(), numericAssetId);
                if (parsed.ec != std::errc{} || parsed.ptr != assetId.data() + assetId.size() ||
                    numericAssetId == 0) {
                    throw std::runtime_error("Invalid Roblox image asset ID.");
                }
                const std::wstring path = L"/v1/assets?assetIds=" +
                    std::to_wstring(numericAssetId) +
                    L"&size=512x512&format=Png&isCircular=false";
                const auto thumbnails = nlohmann::json::parse(
                    winHttpRobloxRequest(L"thumbnails.roblox.com", path));
                if (!thumbnails.contains("data") || !thumbnails["data"].is_array()) {
                    throw std::runtime_error("Roblox returned an invalid thumbnail response.");
                }
                for (const auto& thumbnail : thumbnails["data"]) {
                    if (!thumbnail.is_object() ||
                        thumbnail.value("targetId", std::uint64_t{0}) != numericAssetId ||
                        thumbnail.value("state", std::string{}) != "Completed") continue;
                    const std::string imageUrl = thumbnail.value("imageUrl", std::string{});
                    const auto pathStart = imageUrl.find('/', 8);
                    if (imageUrl.rfind("https://", 0) != 0 || pathStart == std::string::npos ||
                        pathStart == 8) {
                        throw std::runtime_error("Roblox returned an invalid thumbnail URL.");
                    }
                    const std::string host = imageUrl.substr(8, pathStart - 8);
                    if (host.size() <= 11 || host.find_first_of("@:\\/?#") != std::string::npos ||
                        host.compare(host.size() - 11, 11, ".rbxcdn.com") != 0) {
                        throw std::runtime_error("Roblox returned a thumbnail outside its CDN.");
                    }
                    return nlohmann::json({
                        {"success", true}, {"assetId", assetId}, {"imageUrl", imageUrl}
                    }).dump();
                }
                throw std::runtime_error("Roblox has not prepared a thumbnail for this asset.");
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativeSetDiscordActivity",
            [&discordRpcQueueMutex, &discordRpcQueueCondition, &discordRpcQueue, &discordRpcWorkerStopping]
            (std::string id, std::string req, void*) {
                {
                    std::lock_guard<std::mutex> lock(discordRpcQueueMutex);
                    if (discordRpcWorkerStopping) return;
                    discordRpcQueue.push_back({std::move(id), std::move(req), false});
                }
                discordRpcQueueCondition.notify_one();
            }, nullptr);

        w.bind("nativeClearDiscordActivity",
            [&discordRpcQueueMutex, &discordRpcQueueCondition, &discordRpcQueue, &discordRpcWorkerStopping]
            (std::string id, std::string, void*) {
                {
                    std::lock_guard<std::mutex> lock(discordRpcQueueMutex);
                    if (discordRpcWorkerStopping) return;
                    discordRpcQueue.push_back({std::move(id), {}, true});
                }
                discordRpcQueueCondition.notify_one();
            }, nullptr);

        w.bind("nativeGetRobloxServerDetails", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                return queueRobloxServerDetails(extractSingleStringArg(req));
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativeShowRobloxServerOverlay", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(extractWebviewJsonPayload(req));
                const std::string location = payload.value("location", std::string{});
                const std::string ping = payload.value("ping", std::string{});
                if (location.empty() || ping.empty())
                    return R"({"success":false,"error":"Server location and ping are required."})";
                const auto widen = [](const std::string& value) {
                    if (value.empty()) return std::wstring{};
                    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                        value.data(), static_cast<int>(value.size()), nullptr, 0);
                    if (length <= 0) throw std::runtime_error("Server details contain invalid UTF-8.");
                    std::wstring result(static_cast<size_t>(length), L'\0');
                    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                        value.data(), static_cast<int>(value.size()), result.data(), length);
                    return result;
                };
                showRobloxServerNotification(widen(location), widen(ping));
                return R"({"success":true})";
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return R"({"success":false,"error":"Only available on Windows."})";
#endif
        });

        w.bind("nativePickBackgroundFile", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            return openBackgroundFilePickerNative();
#else
            return "";
#endif
        });

        w.bind("nativePickRobloxIcon", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            return openRobloxIconPickerNative();
#else
            return nlohmann::json({{"success", false},
                {"error", "Roblox window icons can only be selected on Windows."}}).dump();
#endif
        });

        // ---- native <-> JS bridge: presets ----
        // Each preset is a plain .json file (the exact Fast Flags data the
        // UI sent us) living in the "presets" folder next to the exe.

        w.bind("nativeListPresets", [](const std::string& /*req*/) -> std::string {
            std::error_code ec;
            fs::create_directories(presetsDir(), ec);
            std::ostringstream oss;
            oss << "[";
            bool first = true;
            for (auto& entry : fs::directory_iterator(presetsDir(), ec)) {
                if (!entry.is_regular_file()) continue;
                if (entry.path().extension() != ".json") continue;
                if (!first) oss << ",";
                first = false;
                oss << "\"" << jsonEscapeSimple(entry.path().stem().string()) << "\"";
            }
            oss << "]";
            return oss.str();
        });

        w.bind("nativeLoadPreset", [](const std::string& req) -> std::string {
            std::string name = extractSingleStringArg(req);
            std::string path = presetsDir() + "/" + sanitizeFilename(name) + ".json";
            std::ifstream in(path, std::ios::binary);
            if (!in) return "null";
            std::ostringstream buf;
            buf << in.rdbuf();
            std::string content = buf.str();
            return content.empty() ? "null" : content;
        });

        w.bind("nativeSavePreset", [](const std::string& req) -> std::string {
            std::string inner = stripArrayWrapper(req); // {"name":"...","data":{...}}
            std::string name;
            if (!jsonExtractString(inner, "name", name) || name.empty()) {
                return "{\"success\":false,\"error\":\"missing name\"}";
            }
            std::string rawData;
            if (!jsonExtractRaw(inner, "data", rawData)) rawData = "{}";

            std::error_code ec;
            fs::create_directories(presetsDir(), ec);
            std::string safeName = sanitizeFilename(name);
            std::ofstream out(presetsDir() + "/" + safeName + ".json", std::ios::binary | std::ios::trunc);
            if (!out) return "{\"success\":false,\"error\":\"could not write file\"}";
            out << rawData;
            out.close();
            return "{\"success\":true,\"name\":\"" + jsonEscapeSimple(safeName) + "\"}";
        });

        w.bind("nativeDeletePreset", [](const std::string& req) -> std::string {
            std::string name = extractSingleStringArg(req);
            const std::string safeName = sanitizeFilename(name);
            std::string path = presetsDir() + "/" + safeName + ".json";
            std::error_code ec;
            bool removed = fs::remove(path, ec);
            fs::remove(presetsDir() + "/" + safeName + ".meta", ec);
            return removed ? "true" : "false";
        });

        w.bind("nativeLoadPresetMetadata", [](const std::string& req) -> std::string {
            const std::string name = extractSingleStringArg(req);
            std::ifstream in(presetsDir() + "/" + sanitizeFilename(name) + ".meta", std::ios::binary);
            if (!in) return "{}";
            std::ostringstream contents;
            contents << in.rdbuf();
            try {
                const auto metadata = nlohmann::json::parse(contents.str());
                if (!metadata.is_object()) return "{\"success\":false,\"error\":\"invalid preset metadata\"}";
                return metadata.dump();
            } catch (const std::exception& e) {
                return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(e.what()) + "\"}";
            }
        });

        w.bind("nativeSavePresetMetadata", [](const std::string& req) -> std::string {
            try {
                const auto metadata = nlohmann::json::parse(stripArrayWrapper(req));
                if (!metadata.is_object() || !metadata.contains("name") || !metadata["name"].is_string() ||
                    !metadata.contains("description") || !metadata["description"].is_string()) {
                    return "{\"success\":false,\"error\":\"invalid preset metadata\"}";
                }
                const std::string name = metadata["name"].get<std::string>();
                const std::string description = metadata["description"].get<std::string>();
                if (name.empty() || description.size() > 2000) {
                    return "{\"success\":false,\"error\":\"invalid preset metadata values\"}";
                }
                std::error_code ec;
                fs::create_directories(presetsDir(), ec);
                if (ec) return "{\"success\":false,\"error\":\"could not create presets folder\"}";
                std::ofstream out(presetsDir() + "/" + sanitizeFilename(name) + ".meta", std::ios::binary | std::ios::trunc);
                if (!out) return "{\"success\":false,\"error\":\"could not write preset metadata\"}";
                out << nlohmann::json{{"description", description}}.dump(2);
                out.close();
                if (!out) return "{\"success\":false,\"error\":\"could not finish writing preset metadata\"}";
                return "{\"success\":true}";
            } catch (const std::exception& e) {
                return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(e.what()) + "\"}";
            }
        });

        w.bind("nativeLoadMacroDisplayState", [](const std::string& /*req*/) -> std::string {
            const std::string path = exeDirectory() + "/macro-display.json";
            std::ifstream in(path, std::ios::binary);
            if (!in) return "{\"items\":[]}";
            std::ostringstream contents;
            contents << in.rdbuf();
            const std::string raw = contents.str();
            try {
                const auto state = nlohmann::json::parse(raw);
                if (!state.is_object() || !state.contains("items") || !state["items"].is_array()) {
                    return "{\"success\":false,\"error\":\"invalid macro display state\"}";
                }
            } catch (const std::exception& e) {
                return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(e.what()) + "\"}";
            }
            return raw;
        });

        w.bind("nativeSaveMacroDisplayState", [](const std::string& req) -> std::string {
            try {
                const auto state = nlohmann::json::parse(stripArrayWrapper(req));
                if (!state.is_object() || !state.contains("items") || !state["items"].is_array()) {
                    return "{\"success\":false,\"error\":\"invalid macro display state\"}";
                }
                nlohmann::json normalized = nlohmann::json::array();
                nlohmann::json groups = nlohmann::json::array();
                std::set<std::string> groupNames;
                if (state.contains("groups")) {
                    if (!state["groups"].is_array()) {
                        return "{\"success\":false,\"error\":\"invalid macro groups\"}";
                    }
                    for (const auto& group : state["groups"]) {
                        if (!group.is_string()) return "{\"success\":false,\"error\":\"invalid macro group\"}";
                        const std::string groupName = group.get<std::string>();
                        if (groupName.empty() || groupName.size() > 64 || !groupNames.insert(groupName).second) {
                            return "{\"success\":false,\"error\":\"macro groups must be unique names up to 64 characters\"}";
                        }
                        groups.push_back(groupName);
                    }
                }
                std::set<std::string> names;
                for (const auto& item : state["items"]) {
                    if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
                        !item.contains("pinned") || !item["pinned"].is_boolean() ||
                        !item.contains("order") || !item["order"].is_number_integer()) {
                        return "{\"success\":false,\"error\":\"invalid macro display entry\"}";
                    }
                    const std::string name = item["name"].get<std::string>();
                    if (name.empty() || !names.insert(name).second) {
                        return "{\"success\":false,\"error\":\"macro names must be non-empty and unique\"}";
                    }
                    std::string group;
                    if (item.contains("group")) {
                        if (!item["group"].is_string()) return "{\"success\":false,\"error\":\"invalid macro group\"}";
                        group = item["group"].get<std::string>();
                        if (group.size() > 64 || (!group.empty() && groupNames.find(group) == groupNames.end())) {
                            return "{\"success\":false,\"error\":\"macro entry references an invalid group\"}";
                        }
                    }
                    normalized.push_back({
                        {"name", name},
                        {"pinned", item["pinned"]},
                        {"order", item["order"]},
                        {"group", group}
                    });
                }
                const std::string path = exeDirectory() + "/macro-display.json";
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                if (!out) return "{\"success\":false,\"error\":\"could not write macro display state\"}";
                out << nlohmann::json{{"items", normalized}, {"groups", groups}}.dump(2);
                out.close();
                if (!out) return "{\"success\":false,\"error\":\"could not finish writing macro display state\"}";
                return "{\"success\":true}";
            } catch (const std::exception& e) {
                return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(e.what()) + "\"}";
            }
        });

        auto listMacros = []() -> std::string {
            std::error_code ec;
            fs::create_directories(macrosDir(), ec);
            std::ostringstream oss;
            oss << "[";
            bool first = true;
            std::set<std::string> listedMacroNames;
            for (auto& entry : fs::directory_iterator(macrosDir(), ec)) {
                if (!entry.is_regular_file()) continue;
                const auto extension = entry.path().extension();
                if (extension != ".y4hr" && extension != ".json") continue;
                if (extension == ".json" && hasValidY4hrMacro(entry.path())) continue;
                std::string ignoredContent;
                if (!readMacroDocument(entry.path(), ignoredContent, true)) continue;
                if (!listedMacroNames.insert(entry.path().stem().string()).second) continue;
                if (!first) oss << ",";
                first = false;
                oss << "\"" << jsonEscapeSimple(entry.path().stem().string()) << "\"";
            }
            oss << "]";
            return oss.str();
        };
        w.bind("nativeListMacros", [listMacros](const std::string& /*req*/) -> std::string {
            return listMacros();
        });
        w.bind("nativeListMacrosAsync",
            [listMacros, dispatchStartupResult](const std::string& req) -> std::string {
                try {
                    const auto request = nlohmann::json::parse(stripArrayWrapper(req));
                    const std::string requestId = request.value("requestId", std::string{});
                    if (requestId.empty() || requestId.size() > 128) {
                        return R"({"success":false,"error":"Invalid macro list request."})";
                    }
                    auto worker = makeGuardedThread("macro list loading",
                        [listMacros, dispatchStartupResult, requestId]() {
                            nlohmann::json result;
                            try {
                                result = nlohmann::json::parse(listMacros());
                            } catch (const std::exception& error) {
                                result = {{"success", false}, {"error", error.what()}};
                            } catch (...) {
                                result = {{"success", false}, {"error", "Unknown macro list error."}};
                            }
                            dispatchStartupResult("macro-list", requestId, result);
                        });
                    worker.detach();
                    return R"({"success":true,"pending":true})";
                } catch (const std::exception& error) {
                    return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
                }
            });

        w.bind("nativeListOwnerMacros", [](const std::string& /*req*/) -> std::string {
            if (!hasOwnerNativeLicense()) return "[]";
            // List names from settings-stored commands first, then fall back to owner_macros folder if empty
            std::vector<std::string> names;
            try {
                if (!g_current.ownerMacroCommandsJson.empty()) {
                    auto obj = nlohmann::json::parse(g_current.ownerMacroCommandsJson);
                    for (auto it = obj.begin(); it != obj.end(); ++it) names.push_back(it.key());
                }
            } catch (...) {}
            if (names.empty()) {
                std::error_code ec;
                fs::create_directories(ownerMacrosDir(), ec);
                for (auto& entry : fs::directory_iterator(ownerMacrosDir(), ec)) {
                    if (!entry.is_regular_file()) continue;
                    if (entry.path().extension() != ".json") continue;
                    names.push_back(entry.path().stem().string());
                }
            }
            std::sort(names.begin(), names.end());
            std::ostringstream oss;
            oss << "[";
            bool first = true;
            for (const auto& name : names) {
                if (!first) oss << ",";
                first = false;
                oss << "\"" << jsonEscapeSimple(name) << "\"";
            }
            oss << "]";
            return oss.str();
        });

        auto loadMacroByName = [](const std::string& name) -> std::string {
            fs::path path = macroFilePath(name, ".y4hr");
            std::string content;
            if (!readMacroDocument(path, content, false)) {
                path = macroFilePath(name, ".json");
                if (!readMacroDocument(path, content, true)) return "null";
            }

            // If the stored file contains raw newlines inside the "command" field,
            // repair them to valid JSON. This preserves old macro files saved before
            // the editor began escaping newlines properly.
            if (content.find("\n") != std::string::npos || content.find("\r") != std::string::npos) {
                const std::string commandKey = "\"command\":\"";
                auto commandPos = content.find(commandKey);
                if (commandPos != std::string::npos) {
                    commandPos += commandKey.size();
                    auto endQuote = content.rfind('"');
                    if (endQuote != std::string::npos && endQuote > commandPos) {
                        std::string rawCommand = content.substr(commandPos, endQuote - commandPos);
                        return "{\"name\":\"" + jsonEscapeSimple(name) + "\",\"command\":\"" + jsonEscapeSimple(rawCommand) + "\"}";
                    }
                }
            }

            return content;
        };
        w.bind("nativeLoadMacro", [loadMacroByName](const std::string& req) -> std::string {
            return loadMacroByName(extractSingleStringArg(req));
        });
        w.bind("nativeLoadMacroAsync",
            [loadMacroByName, dispatchStartupResult](const std::string& req) -> std::string {
                try {
                    const auto request = nlohmann::json::parse(stripArrayWrapper(req));
                    const std::string requestId = request.value("requestId", std::string{});
                    if (requestId.empty() || requestId.size() > 128 ||
                        !request.contains("name") || !request["name"].is_string()) {
                        return R"({"success":false,"error":"Invalid macro data request."})";
                    }
                    const std::string name = request["name"].get<std::string>();
                    auto worker = makeGuardedThread("macro data loading",
                        [loadMacroByName, dispatchStartupResult, requestId, name]() {
                            nlohmann::json result;
                            try {
                                const std::string raw = loadMacroByName(name);
                                result = raw == "null" ? nlohmann::json(nullptr)
                                                       : nlohmann::json::parse(raw);
                            } catch (const std::exception& error) {
                                result = {{"success", false}, {"error", error.what()}};
                            } catch (...) {
                                result = {{"success", false}, {"error", "Unknown macro data error."}};
                            }
                            dispatchStartupResult("macro-data", requestId, result);
                        });
                    worker.detach();
                    return R"({"success":true,"pending":true})";
                } catch (const std::exception& error) {
                    return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
                }
            });

        w.bind("nativeLoadOwnerMacro", [](const std::string& req) -> std::string {
            if (!hasOwnerNativeLicense()) return "{\"success\":false,\"error\":\"owner license required\"}";
            std::string name = extractSingleStringArg(req);
            std::string path = ownerMacrosDir() + "/" + sanitizeFilename(name) + ".json";
            std::ifstream in(path, std::ios::binary);
            std::string content;
            if (in) {
                std::ostringstream buf;
                buf << in.rdbuf();
                content = buf.str();
            }

            auto it = g_ownerMacroOverrides.find(name);
            std::string overrideJson = "{}";
            if (it != g_ownerMacroOverrides.end()) {
                overrideJson = "{\"trigger_key\":" + std::to_string(it->second.trigger_key) + ",\"enabled\":" + (it->second.enabled ? "true" : "false") + ",\"keyboard_layout\":\"" + jsonEscapeSimple(it->second.keyboard_layout) + "\"}";
            }
            // Prefer commands stored in settings.json (DB-backed sync will populate ownerMacroCommandsJson)
            std::string commandsJsonRaw = g_current.ownerMacroCommandsJson;
            std::string storedCommand = "";
            if (!commandsJsonRaw.empty() && commandsJsonRaw.front() == '{') {
                std::string rawVal;
                if (jsonExtractRaw(commandsJsonRaw, name, rawVal)) {
                    // rawVal will be a JSON string, e.g. "SENDKEY A\nWAIT 500"
                    if (!rawVal.empty() && rawVal.front() == '"') {
                        // strip quotes
                        rawVal = rawVal.substr(1, rawVal.size() - 2);
                        storedCommand = rawVal;
                    }
                }
            }
            if (storedCommand.empty()) {
                if (content.empty()) {
                    return "{\"name\":\"" + jsonEscapeSimple(name) + "\",\"content\":\"\",\"override\":" + overrideJson + "}";
                }
                return "{\"name\":\"" + jsonEscapeSimple(name) + "\",\"content\":\"" + jsonEscapeSimple(content) + "\",\"override\":" + overrideJson + "}";
            }
            return "{\"name\":\"" + jsonEscapeSimple(name) + "\",\"content\":\"" + jsonEscapeSimple(storedCommand) + "\",\"override\":" + overrideJson + "}";
        });

        w.bind("nativeMergeOwnerMacros", [](const std::string& req) -> std::string {
            if (!hasOwnerNativeLicense()) return "{\"success\":false,\"error\":\"owner license required\"}";
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (!payload.contains("rows") || !payload["rows"].is_array()) {
                    return "{\"success\":false,\"error\":\"missing rows\"}";
                }
                nlohmann::json commands = nlohmann::json::object();
                nlohmann::json overrides = nlohmann::json::object();
                try {
                    commands = nlohmann::json::parse(g_current.ownerMacroCommandsJson.empty() ? "{}" : g_current.ownerMacroCommandsJson);
                    overrides = nlohmann::json::parse(g_current.ownerMacroOverridesJson.empty() ? "{}" : g_current.ownerMacroOverridesJson);
                } catch (const nlohmann::json::exception&) {
                    return "{\"success\":false,\"error\":\"stored owner macros are invalid\"}";
                }
                if (!commands.is_object() || !overrides.is_object()) {
                    return "{\"success\":false,\"error\":\"stored owner macros are invalid\"}";
                }
                const std::string previousCommands = g_current.ownerMacroCommandsJson;
                const std::string previousOverrides = g_current.ownerMacroOverridesJson;
                const auto previousOverrideMap = g_ownerMacroOverrides;
                int added = 0;
                int updated = 0;
                for (const auto& row : payload["rows"]) {
                    if (!row.is_object() || !row.contains("name") || !row["name"].is_string()) continue;
                    const std::string name = row["name"].get<std::string>();
                    if (name.empty()) continue;
                    const std::string serverCommand = row.value("command", std::string{});
                    if (!commands.contains(name)) {
                        commands[name] = serverCommand;
                        ++added;
                    } else if (!commands[name].is_string() || commands[name].get<std::string>() != serverCommand) {
                        // Commands are owned by the server and must stay synchronized even
                        // when no new macro was added. Per-user hotkey/enabled/layout values
                        // remain stored separately in ownerMacroOverridesJson.
                        commands[name] = serverCommand;
                        ++updated;
                    }
                    if (!overrides.contains(name)) {
                        overrides[name] = {
                            {"trigger_key", row.value("trigger_key", 0)},
                            {"enabled", row.value("enabled", true)},
                            {"keyboard_layout", row.value("keyboard_layout", std::string("qwerty"))}
                        };
                    }
                }
                std::set<std::string> serverMacroNames;
                for (const auto& row : payload["rows"]) {
                    if (row.is_object() && row.contains("name") && row["name"].is_string()) {
                        const auto name = row["name"].get<std::string>();
                        if (!name.empty()) serverMacroNames.insert(name);
                    }
                }
                for (auto it = commands.begin(); it != commands.end();) {
                    if (serverMacroNames.count(it.key()) == 0) {
                        overrides.erase(it.key());
                        it = commands.erase(it);
                    } else {
                        ++it;
                    }
                }
                Settings updatedSettings = updateCurrentSettings([&](Settings& settings) {
                    settings.ownerMacroCommandsJson = commands.dump();
                    settings.ownerMacroOverridesJson = overrides.dump();
                });
                g_ownerMacroOverrides = parseOwnerMacroOverrides(updatedSettings.ownerMacroOverridesJson);
                if (!saveSettings(g_settingsPath, updatedSettings)) {
                    updateCurrentSettings([&](Settings& settings) {
                        settings.ownerMacroCommandsJson = previousCommands;
                        settings.ownerMacroOverridesJson = previousOverrides;
                    });
                    g_ownerMacroOverrides = previousOverrideMap;
                    return "{\"success\":false,\"error\":\"owner macros could not be saved\"}";
                }
#ifdef _WIN32
                loadMacroHotkeys();
#endif
                return std::string("{\"success\":true,\"added\":") + std::to_string(added) +
                       ",\"updated\":" + std::to_string(updated) + "}";
            } catch (const std::exception& e) {
                return std::string("{\"success\":false,\"error\":\"") + jsonEscapeSimple(e.what()) + "\"}";
            }
        });

        w.bind("nativeSaveOwnerMacroOverride", [](const std::string& req) -> std::string {
            if (!hasNativeLicense()) return "{\"success\":false,\"error\":\"license verification required\"}";
            std::string inner = stripArrayWrapper(req);
            std::string name;
            if (!jsonExtractString(inner, "name", name) || name.empty()) {
                return "{\"success\":false,\"error\":\"missing name\"}";
            }
            OwnerMacroOverride override;
            int trigger_key = 0;
            bool enabled = true;
            std::string keyboard_layout = "qwerty";
            size_t tkPos = inner.find("\"trigger_key\":");
            if (tkPos != std::string::npos) {
                size_t numStart = tkPos + 14;
                size_t numEnd = inner.find_first_not_of("0123456789", numStart);
                if (numEnd != std::string::npos) {
                    trigger_key = std::stoi(inner.substr(numStart, numEnd - numStart));
                }
            }
            size_t enabledPos = inner.find("\"enabled\":");
            if (enabledPos != std::string::npos) {
                std::string enabledStr = inner.substr(enabledPos + 10, 5);
                enabled = (enabledStr.find("true") != std::string::npos);
            }
            std::string tempLayout;
            if (jsonExtractString(inner, "keyboard_layout", tempLayout)) {
                keyboard_layout = normalizeLayoutName(tempLayout);
            }
            override.trigger_key = trigger_key;
            override.enabled = enabled;
            override.keyboard_layout = keyboard_layout;
            const auto previousOverrideMap = g_ownerMacroOverrides;
            const std::string previousOverrides = g_current.ownerMacroOverridesJson;
            g_ownerMacroOverrides[name] = override;
            std::string updatedOverrides = "{";
            bool first = true;
            for (const auto& [macroName, ov] : g_ownerMacroOverrides) {
                if (!first) updatedOverrides += ",";
                first = false;
                updatedOverrides += "\"" + jsonEscapeSimple(macroName) + "\":{\"trigger_key\":" + std::to_string(ov.trigger_key) + ",\"enabled\":" + (ov.enabled ? "true" : "false") + ",\"keyboard_layout\":\"" + jsonEscapeSimple(ov.keyboard_layout) + "\"}";
            }
            updatedOverrides += "}";
            const Settings updatedSettings = updateCurrentSettings([&](Settings& settings) {
                settings.ownerMacroOverridesJson = updatedOverrides;
            });
            if (!saveSettings(g_settingsPath, updatedSettings)) {
                g_ownerMacroOverrides = previousOverrideMap;
                updateCurrentSettings([&](Settings& settings) {
                    settings.ownerMacroOverridesJson = previousOverrides;
                });
                return "{\"success\":false,\"error\":\"owner macro settings could not be saved\"}";
            }
#ifdef _WIN32
            loadMacroHotkeys();
#endif
            return "{\"success\":true}";
        });

        w.bind("nativeSaveMacro", [](const std::string& req) -> std::string {
            try {
                const auto input = nlohmann::json::parse(stripArrayWrapper(req));
                if (!input.is_object() || !input.contains("name") || !input["name"].is_string() ||
                    !input.contains("command") || !input["command"].is_string()) {
                    return "{\"success\":false,\"error\":\"macro name and command are required\"}";
                }
                const int triggerKey = input.value("trigger_key", 0);
                const bool enabled = input.value("enabled", true);
                const std::string executionMode = input.value("execution_mode", std::string("once"));
                if (triggerKey < 0 || triggerKey > 255 ||
                    (executionMode != "once" && executionMode != "hold" && executionMode != "loop")) {
                    return "{\"success\":false,\"error\":\"macro trigger or execution mode is invalid\"}";
                }
                const std::string name = input["name"].get<std::string>();
                if (name.find_first_not_of(" .") == std::string::npos) {
                    return "{\"success\":false,\"error\":\"macro name is invalid\"}";
                }
                const std::string command = input["command"].get<std::string>();
                if ((input.contains("description") && !input["description"].is_string()) ||
                    (input.contains("tags") && !input["tags"].is_array())) {
                    return "{\"success\":false,\"error\":\"macro description or tags are invalid\"}";
                }
                const std::string description = input.value("description", std::string{});
                const auto tags = input.value("tags", nlohmann::json::array());
                if (description.size() > 1000 || !tags.is_array() || tags.size() > 32 ||
                    !std::all_of(tags.begin(), tags.end(), [](const auto& tag) {
                        return tag.is_string() && tag.get<std::string>().size() <= 64;
                    })) {
                    return "{\"success\":false,\"error\":\"macro description or tags are invalid\"}";
                }
                std::string existingContent;
                bool commandUnchanged = false;
                nlohmann::json createdAt = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                std::string preservedDescription;
                nlohmann::json preservedTags = nlohmann::json::array();
                if (readMacroDocument(macroFilePath(name, ".y4hr"), existingContent, false)) {
                    try {
                        const auto existingDocument = nlohmann::json::parse(existingContent);
                        commandUnchanged = existingDocument.value("command", std::string{}) == command;
                        if (existingDocument.contains("createdAt") && existingDocument["createdAt"].is_number_integer())
                            createdAt = existingDocument["createdAt"];
                        if (existingDocument.contains("description") && existingDocument["description"].is_string())
                            preservedDescription = existingDocument["description"].get<std::string>();
                        if (existingDocument.contains("tags") && existingDocument["tags"].is_array())
                            preservedTags = existingDocument["tags"];
                    } catch (const nlohmann::json::exception&) {
                        commandUnchanged = false;
                    }
                }
                if (const auto validationError = validateMacroCommandText(command)) {
                    if (!commandUnchanged || enabled) {
                        return nlohmann::json({{"success", false}, {"error", *validationError}}).dump();
                    }
                }
                if (enabled) {
                    const auto conflict = findMacroTriggerConflict(name, triggerKey);
                    if (conflict) {
                        return nlohmann::json({
                            {"success", false},
                            {"error", "This trigger is already assigned to macro \"" + *conflict + "\"."}
                        }).dump();
                    }
                }
                nlohmann::json macroDocument = {
                    {"format", "y4hr-macro"},
                    {"schemaVersion", 1},
                    {"name", name},
                    {"command", command},
                    {"trigger_key", triggerKey},
                    {"enabled", enabled},
                    {"execution_mode", executionMode}
                };
                if (!description.empty() || input.contains("description")) macroDocument["description"] = description;
                else if (!preservedDescription.empty()) macroDocument["description"] = preservedDescription;
                if (!tags.empty() || input.contains("tags")) macroDocument["tags"] = tags;
                else if (!preservedTags.empty()) macroDocument["tags"] = preservedTags;
                macroDocument["createdAt"] = createdAt;
                if (input.contains("createdAt") && input["createdAt"].is_number_integer())
                    macroDocument["createdAt"] = input["createdAt"];
                macroDocument["modifiedAt"] = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                macroDocument["applicationVersion"] = kY4hrwareVersion;

                std::error_code ec;
                fs::create_directories(macrosDir(), ec);
                if (ec || !y4hr::macro::writeDocument(macroFilePath(name, ".y4hr"), macroDocument))
                    return "{\"success\":false,\"error\":\"could not safely write the macro file\"}";

#ifdef _WIN32
                loadMacroHotkeys();
#endif

                return nlohmann::json({{"success", true}, {"name", name}}).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
        });

        w.bind("nativeSaveOwnerMacro", [](const std::string& req) -> std::string {
            if (!hasOwnerNativeLicense()) return "{\"success\":false,\"error\":\"owner license required\"}";
            std::string inner = stripArrayWrapper(req);
            std::string name;
            if (!jsonExtractString(inner, "name", name) || name.empty()) {
                return "{\"success\":false,\"error\":\"missing name\"}";
            }
            std::string command;
            jsonExtractString(inner, "command", command);

            int trigger_key = 0;
            bool enabled = true;
            std::string execution_mode = "once";

            size_t tkPos = inner.find("\"trigger_key\":");
            if (tkPos != std::string::npos) {
                size_t numStart = tkPos + 14;
                size_t numEnd = inner.find_first_not_of("0123456789", numStart);
                if (numEnd != std::string::npos) {
                    trigger_key = std::stoi(inner.substr(numStart, numEnd - numStart));
                }
            }

            size_t enabledPos = inner.find("\"enabled\":");
            if (enabledPos != std::string::npos) {
                std::string enabledStr = inner.substr(enabledPos + 10, 5);
                enabled = (enabledStr.find("true") != std::string::npos);
            }

            std::string temp_mode;
            if (jsonExtractString(inner, "execution_mode", temp_mode)) {
                execution_mode = temp_mode;
            }

            std::string outJson = "{\"name\":\"" + jsonEscapeSimple(name) +
                                 "\",\"command\":\"" + jsonEscapeSimple(command) +
                                 "\",\"trigger_key\":" + std::to_string(trigger_key) +
                                 ",\"enabled\":" + (enabled ? "true" : "false") +
                                 ",\"execution_mode\":\"" + jsonEscapeSimple(execution_mode) + "\"}";

            // Persist the owner macro command to settings.json so it becomes the app's canonical copy
            // for DB-synced owner macros. ownerMacroOverridesJson continues to store overrides.
            std::string rawCommands = g_current.ownerMacroCommandsJson;
            nlohmann::json commandsObj;
            try {
                if (!rawCommands.empty()) commandsObj = nlohmann::json::parse(rawCommands);
            } catch (const nlohmann::json::exception&) {
                return "{\"success\":false,\"error\":\"stored owner macros are invalid\"}";
            }
            if (!commandsObj.is_object()) {
                return "{\"success\":false,\"error\":\"stored owner macros are invalid\"}";
            }
            const std::string previousCommands = currentSettingsSnapshot().ownerMacroCommandsJson;
            commandsObj[name] = command;
            const std::string updatedCommands = commandsObj.dump();
            const Settings updatedSettings = updateCurrentSettings([&](Settings& settings) {
                settings.ownerMacroCommandsJson = updatedCommands;
            });
            if (!saveSettings(g_settingsPath, updatedSettings)) {
                updateCurrentSettings([&](Settings& settings) {
                    settings.ownerMacroCommandsJson = previousCommands;
                });
                return "{\"success\":false,\"error\":\"owner macro could not be saved\"}";
            }

#ifdef _WIN32
            loadMacroHotkeys();
#endif
            return "{\"success\":true,\"name\":\"" + jsonEscapeSimple(name) + "\"}";
        });

        w.bind("nativeDeleteMacro", [](const std::string& req) -> std::string {
            std::string name = extractSingleStringArg(req);
            std::error_code ec;
            const bool removedJson = fs::remove(macroFilePath(name, ".json"), ec);
            if (ec) return "{\"success\":false,\"error\":\"could not remove the legacy macro file\"}";
            ec.clear();
            const bool removedY4hr = fs::remove(macroFilePath(name, ".y4hr"), ec);
            if (ec) return "{\"success\":false,\"error\":\"could not remove the Y4hr macro file\"}";
            const bool removed = removedJson || removedY4hr;
            if (!removed) return "{\"success\":false,\"error\":\"macro file was not found\"}";
            
#ifdef _WIN32
            if (removed) loadMacroHotkeys();
#endif
            
            return removed ? "true" : "false";
        });

        w.bind("nativeDeleteOwnerMacro", [](const std::string& req) -> std::string {
            if (!hasOwnerNativeLicense()) return "{\"success\":false,\"error\":\"owner license required\"}";
            std::string name = extractSingleStringArg(req);
            // Remove from settings-stored commands if present
            std::string rawCommands = g_current.ownerMacroCommandsJson;
            nlohmann::json commandsObj;
            try {
                if (!rawCommands.empty()) commandsObj = nlohmann::json::parse(rawCommands);
            } catch (const nlohmann::json::exception&) {
                return "{\"success\":false,\"error\":\"stored owner macros are invalid\"}";
            }
            if (!commandsObj.is_object()) {
                return "{\"success\":false,\"error\":\"stored owner macros are invalid\"}";
            }
            if (name.empty() || !commandsObj.contains(name)) {
                return "{\"success\":false,\"error\":\"owner macro was not found\"}";
            }
            commandsObj.erase(name);
            const auto previousOverrideMap = g_ownerMacroOverrides;
            const std::string previousOverrides = g_current.ownerMacroOverridesJson;
            g_ownerMacroOverrides.erase(name);
            nlohmann::json overrides;
            try {
                overrides = nlohmann::json::parse(previousOverrides.empty() ? "{}" : previousOverrides);
            } catch (const nlohmann::json::exception&) {
                g_ownerMacroOverrides = previousOverrideMap;
                return "{\"success\":false,\"error\":\"stored owner macro settings are invalid\"}";
            }
            if (!overrides.is_object()) {
                g_ownerMacroOverrides = previousOverrideMap;
                return "{\"success\":false,\"error\":\"stored owner macro settings are invalid\"}";
            }
            overrides.erase(name);
            const std::string previousCommands = g_current.ownerMacroCommandsJson;
            const std::string previousOverridesJson = g_current.ownerMacroOverridesJson;
            const Settings updatedSettings = updateCurrentSettings([&](Settings& settings) {
                settings.ownerMacroCommandsJson = commandsObj.dump();
                settings.ownerMacroOverridesJson = overrides.dump();
            });
            if (!saveSettings(g_settingsPath, updatedSettings)) {
                updateCurrentSettings([&](Settings& settings) {
                    settings.ownerMacroCommandsJson = previousCommands;
                    settings.ownerMacroOverridesJson = previousOverridesJson;
                });
                g_ownerMacroOverrides = previousOverrideMap;
                return "{\"success\":false,\"error\":\"owner macro deletion could not be saved\"}";
            }
#ifdef _WIN32
            loadMacroHotkeys();
#endif
            return "{\"success\":true,\"deleted\":true}";
        });

        w.bind("nativeOpenMacroFolder", [](const std::string& /*req*/) -> std::string {
            std::error_code ec;
            fs::create_directories(macrosDir(), ec);
            openExternalUrl(macrosDir());
            return "true";
        });

#ifdef _WIN32
        w.bind("nativeRefreshMacroHotkeys", [](const std::string& /*req*/) -> std::string {
            std::string error;
            try {
                std::string logPath = exeDirectory() + "/y4hrware_macro_log.txt";
                std::ofstream log(logPath, std::ios::app);
                if (log) log << "nativeRefreshMacroHotkeys: invoked\n";
                if (!loadMacroHotkeys(&error)) {
                    if (log) log << "nativeRefreshMacroHotkeys: failed: " << error << "\n";
                    return nlohmann::json({{"success", false}, {"error", error}}).dump();
                }
                if (log) log << "nativeRefreshMacroHotkeys: completed\n";
            } catch (const std::exception& e) {
                return nlohmann::json({
                    {"success", false},
                    {"error", std::string("Could not refresh macro hotkeys: ") + e.what()}
                }).dump();
            } catch (...) {
                return nlohmann::json({
                    {"success", false},
                    {"error", "Could not refresh macro hotkeys due to an unknown error."}
                }).dump();
            }
            return nlohmann::json({{"success", true}}).dump();
        });

        w.bind("nativeEnsureMacroEngine", [&macroHotkeysThread](const std::string& /*req*/) -> std::string {
            std::string error;
            const bool success = ensureMacroHotkeysEngine(macroHotkeysThread, error);
            return nlohmann::json({
                {"success", success},
                {"error", success ? "" : error}
            }).dump();
        });

        w.bind("nativeGetMacroStartupStatus", [](const std::string& /*req*/) -> std::string {
            return macroHotkeysStartupStatus().dump();
        });
#endif

        w.bind(Y4H_OBF("nativeRunMacro"), [](const std::string& req) -> std::string {
            if (!hasNativeLicense()) return Y4H_OBF(R"({"success":false,"error":"License verification required"})");
#ifdef _WIN32
            std::string inner = stripArrayWrapper(req);
            std::string command;
            std::string baseLayout;
            std::string userLayout;
            if (!jsonExtractString(inner, "command", command)) {
                return "{\"success\":false,\"error\":\"missing command\"}";
            }
            jsonExtractString(inner, "base_layout", baseLayout);
            jsonExtractString(inner, "keyboard_layout", userLayout);
            return runMacroAsync(command, baseLayout, userLayout.empty() ? g_current.keyboardLayout : userLayout);
#else
            return "{\"success\":false,\"error\":\"macro execution only supported on Windows\"}";
#endif
        });

        w.bind("nativeOpenPresetsFolder", [](const std::string& /*req*/) -> std::string {
            std::error_code ec;
            fs::create_directories(presetsDir(), ec);
            openExternalUrl(presetsDir());
            return "true";
        });

        // Opens the Roblox cursor textures folder in Windows Explorer.
        // The path is the standard Roblox installation location.
        w.bind("nativeOpenCursorFolder", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            // Dynamic lookup for the cursor folder
            std::string target;
            fs::file_time_type latestTime{};
            
            auto checkDir = [&](const std::string& basePath) {
                std::error_code ec;
                if (!fs::exists(basePath, ec)) return;
                for (auto& entry : fs::directory_iterator(basePath, ec)) {
                    if (entry.is_directory()) {
                        std::string candidateExe = entry.path().string() + "\\RobloxPlayerBeta.exe";
                        std::string candidateCursor = entry.path().string() + "\\content\\textures\\Cursors\\KeyboardMouse";
                        if (fs::exists(candidateExe) && fs::exists(candidateCursor)) {
                            auto time = fs::last_write_time(entry, ec);
                            if (time > latestTime) {
                                latestTime = time;
                                target = candidateCursor;
                            }
                        }
                    }
                }
            };

            char* localAppData = nullptr;
            size_t len = 0;
            if (_dupenv_s(&localAppData, &len, "LOCALAPPDATA") == 0 && localAppData) {
                checkDir(std::string(localAppData) + "\\Roblox\\Versions");
                free(localAppData);
            }
            
            char* programFiles = nullptr;
            if (_dupenv_s(&programFiles, &len, "ProgramFiles(x86)") == 0 && programFiles) {
                checkDir(std::string(programFiles) + "\\Roblox\\Versions");
                free(programFiles);
            }

            if (!target.empty()) {
                openExternalUrl(target);
                return "true";
            }
            
            // If all else fails, open the main Roblox Versions folder if it exists
            return "false";
#else
            return "false";
#endif
        });

        w.bind("nativeGetRobloxVersions", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            try {
                return buildRobloxVersionsJson();
            } catch (const std::exception& error) {
                return nlohmann::json({
                    {"success", false},
                    {"status", "unknown"},
                    {"error", error.what()},
                    {"versions", nlohmann::json::array()}
                }).dump();
            }
#else
            return "{\"success\":false,\"status\":\"unknown\",\"error\":\"Roblox version detection is only available on Windows.\",\"versions\":[]}";
#endif
        });

        w.bind("nativeGetRobloxVersionsAsync", [dispatchStartupResult](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto request = nlohmann::json::parse(stripArrayWrapper(req));
                const std::string requestId = request.value("requestId", std::string{});
                if (requestId.empty() || requestId.size() > 128) {
                    return R"({"success":false,"error":"Invalid Roblox version request."})";
                }
                auto worker = makeGuardedThread("Roblox version check",
                    [dispatchStartupResult, requestId]() {
                        nlohmann::json result;
                        try {
                            result = nlohmann::json::parse(buildRobloxVersionsJson());
                        } catch (const std::exception& error) {
                            result = {{"success", false}, {"status", "unknown"},
                                {"error", error.what()}, {"versions", nlohmann::json::array()}};
                        } catch (...) {
                            result = {{"success", false}, {"status", "unknown"},
                                {"error", "Unknown Roblox version check error."},
                                {"versions", nlohmann::json::array()}};
                        }
                        dispatchStartupResult("roblox-versions", requestId, result);
                    });
                worker.detach();
                return R"({"success":true,"pending":true})";
            } catch (const std::exception& error) {
                return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
            }
#else
            (void)req;
            return R"({"success":false,"status":"unknown","error":"Roblox version detection is only available on Windows.","versions":[]})";
#endif
        });

        static y4hr::deployment::LiveInstaller robloxLiveInstaller;
        w.bind("nativeGetRobloxLiveInstallStatus", [](const std::string&) -> std::string {
            const auto status = robloxLiveInstaller.status();
            return nlohmann::json({
                {"success", true}, {"running", status.running},
                {"complete", status.complete}, {"installed", status.success},
                {"progress", status.progress}, {"versionId", status.versionId},
                {"message", status.message}, {"error", status.error}
            }).dump();
        });

        w.bind("nativeInstallRobloxLive", [](const std::string&) -> std::string {
            std::string error;
            const bool started = robloxLiveInstaller.start(error);
            return nlohmann::json({
                {"success", started}, {"pending", started}, {"error", error}
            }).dump();
        });

        w.bind("nativeSetRobloxStaticDirectory", [](const std::string& req) -> std::string {
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (!payload.is_object()) throw std::runtime_error("Invalid stable Roblox directory request.");
                return setRobloxStableDirectory(payload.value("enabled", false),
                                                payload.value("versionId", std::string{})).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
        });

        w.bind("nativeGetRobloxAppearanceStatus", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            try {
                return y4hr::appearance::buildStatusJson(
                    detectRobloxAppearanceVersions(), robloxAppearanceBackupRoot(), isRobloxPlayerRunning());
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()},
                                       {"versions", nlohmann::json::array()}}).dump();
            }
#else
            return "{\"success\":false,\"error\":\"Roblox appearance customization is only available on Windows.\",\"versions\":[]}";
#endif
        });

        w.bind("nativeGetRobloxClassicDeathSound", [](const std::string&) -> std::string {
#ifdef _WIN32
            try {
                const auto versions = detectRobloxAppearanceVersions();
                for (const auto& version : versions) {
                    const fs::path classicSound = version / "content" / "sounds" / "oof.ogg";
                    std::error_code ec;
                    const auto size = fs::file_size(classicSound, ec);
                    if (ec == std::errc::no_such_file_or_directory) continue;
                    if (ec) throw fs::filesystem_error("Could not inspect Roblox's bundled classic sound", classicSound, ec);
                    if (size == 0 || size > 20U * 1024U * 1024U) {
                        throw std::runtime_error("Roblox's bundled classic sound is empty or too large.");
                    }
                    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
                    std::ifstream input(classicSound, std::ios::binary);
                    if (!input) throw std::runtime_error("Could not read Roblox's bundled classic sound.");
                    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                    if (!input || static_cast<std::size_t>(input.gcount()) != bytes.size()) {
                        throw std::runtime_error("Could not read the complete Roblox classic sound file.");
                    }
                    std::string validationError;
                    if (!y4hr::appearance::validateAsset("deathSound", "classic-oof.ogg",
                                                        bytes, validationError)) {
                        throw std::runtime_error("Roblox's bundled classic sound is invalid: " + validationError);
                    }
                    return nlohmann::json({
                        {"success", true}, {"name", "classic-oof.ogg"}, {"data", encodeBase64(bytes)}
                    }).dump();
                }
                throw std::runtime_error("Roblox's bundled oof.ogg classic sound was not found in the installed versions.");
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return "{\"success\":false,\"error\":\"Roblox appearance customization is only available on Windows.\"}";
#endif
        });

        w.bind("nativeSaveRobloxAppearanceSelection", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (!payload.is_object()) throw std::runtime_error("Invalid Roblox appearance selection.");
                const std::string kind = payload.value("kind", std::string{});
                const std::string fileName = payload.value("name", std::string{});
                const auto bytes = decodeBase64Strict(payload.value("data", std::string{}));
                std::string validationError;
                if (!y4hr::appearance::validateAsset(kind, fileName, bytes, validationError)) {
                    throw std::runtime_error(validationError);
                }

                const fs::path root = robloxAppearanceBackupRoot() / "Selections";
                std::error_code ec;
                fs::create_directories(root, ec);
                if (ec) throw fs::filesystem_error("Could not create the Roblox appearance selection folder", root, ec);
                const std::string stem = kind == "font" ? "font" :
                    kind == "cursor" ? "cursor" :
                    (kind == "deathSound" || kind == "animationR6" || kind == "animationR15") ? kind : "";
                if (stem.empty()) throw std::runtime_error("Choose a font, cursor, death sound, or animation set.");
                const fs::path assetPath = root / (stem + ".asset");
                const fs::path metadataPath = root / (stem + ".json");
                const std::wstring suffix = L".tmp-" + std::to_wstring(GetTickCount64());
                const fs::path temporaryAsset = assetPath.wstring() + suffix;
                const fs::path temporaryMetadata = metadataPath.wstring() + suffix;
                {
                    std::ofstream out(temporaryAsset, std::ios::binary | std::ios::trunc);
                    if (!out) throw std::runtime_error("Could not save the selected Roblox appearance file.");
                    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                    out.close();
                    if (!out) throw std::runtime_error("Could not finish saving the selected Roblox appearance file.");
                }
                {
                    std::ofstream out(temporaryMetadata, std::ios::binary | std::ios::trunc);
                    if (!out) throw std::runtime_error("Could not save the Roblox appearance selection name.");
                    out << nlohmann::json{{"name", fileName}}.dump();
                    out.close();
                    if (!out) throw std::runtime_error("Could not finish saving the Roblox appearance selection name.");
                }
                if (!MoveFileExW(temporaryAsset.c_str(), assetPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ||
                    !MoveFileExW(temporaryMetadata.c_str(), metadataPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    const DWORD error = GetLastError();
                    fs::remove(temporaryAsset, ec);
                    fs::remove(temporaryMetadata, ec);
                    throw std::system_error(static_cast<int>(error), std::system_category(),
                                            "Could not store the Roblox appearance selection");
                }
                return "{\"success\":true}";
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return "{\"success\":false,\"error\":\"Roblox appearance customization is only available on Windows.\"}";
#endif
        });

        w.bind("nativeLoadRobloxAppearanceSelection", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const std::string kind = extractSingleStringArg(req);
                if (kind != "font" && kind != "cursor" && kind != "deathSound" &&
                    kind != "animationR6" && kind != "animationR15") {
                    throw std::runtime_error("Choose a font, cursor, death sound, or animation set.");
                }
                const fs::path root = robloxAppearanceBackupRoot() / "Selections";
                const std::string stem = kind;
                const fs::path assetPath = root / (stem + ".asset");
                const fs::path metadataPath = root / (stem + ".json");
                std::error_code ec;
                if (!fs::exists(assetPath, ec) || !fs::exists(metadataPath, ec)) {
                    return "{\"success\":true,\"selected\":false}";
                }
                const auto size = fs::file_size(assetPath, ec);
                const std::uintmax_t maxSize = kind == "cursor" ? 4U * 1024U * 1024U : 20U * 1024U * 1024U;
                if (ec || size > maxSize) {
                    throw std::runtime_error("The saved Roblox appearance selection is invalid or too large.");
                }
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
                std::ifstream asset(assetPath, std::ios::binary);
                if (!asset) throw std::runtime_error("Could not read the saved Roblox appearance file.");
                asset.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                if (!asset || static_cast<std::size_t>(asset.gcount()) != bytes.size()) {
                    throw std::runtime_error("Could not read the complete saved Roblox appearance file.");
                }
                std::ifstream metadataFile(metadataPath, std::ios::binary);
                if (!metadataFile) throw std::runtime_error("Could not read the saved Roblox appearance file name.");
                const auto metadata = nlohmann::json::parse(metadataFile);
                if (!metadata.is_object() || !metadata.contains("name") || !metadata["name"].is_string()) {
                    throw std::runtime_error("The saved Roblox appearance file name is invalid.");
                }
                const std::string fileName = metadata["name"].get<std::string>();
                std::string validationError;
                if (!y4hr::appearance::validateAsset(kind, fileName, bytes, validationError)) {
                    throw std::runtime_error(validationError);
                }
                return nlohmann::json({
                    {"success", true}, {"selected", true}, {"name", fileName}, {"data", encodeBase64(bytes)}
                }).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return "{\"success\":false,\"error\":\"Roblox appearance customization is only available on Windows.\"}";
#endif
        });

        w.bind("nativeApplyRobloxAppearance", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (!payload.is_object()) throw std::runtime_error("Invalid Roblox appearance request.");
                const std::string kind = payload.value("kind", std::string{});
                const std::string fileName = payload.value("name", std::string{});
                const std::string encoded = payload.value("data", std::string{});
                const auto bytes = decodeBase64Strict(encoded);
                const auto result = y4hr::appearance::apply(
                    kind, fileName, bytes, detectRobloxAppearanceVersions(),
                    robloxAppearanceBackupRoot(), isRobloxPlayerRunning());
                return nlohmann::json({
                    {"success", true}, {"versions", result.versions}, {"files", result.files}
                }).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return "{\"success\":false,\"error\":\"Roblox appearance customization is only available on Windows.\"}";
#endif
        });

        w.bind("nativeRestoreRobloxAppearance", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                const std::string kind = payload.is_string() ? payload.get<std::string>()
                    : payload.value("kind", std::string{});
                const auto result = y4hr::appearance::restore(
                    kind, detectRobloxAppearanceVersions(), robloxAppearanceBackupRoot(),
                    isRobloxPlayerRunning());
                return nlohmann::json({
                    {"success", true}, {"versions", result.versions}, {"files", result.files}
                }).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return "{\"success\":false,\"error\":\"Roblox appearance customization is only available on Windows.\"}";
#endif
        });

        w.bind("nativeLaunchRobloxVersion", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                std::string versionId;
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (payload.is_string()) versionId = payload.get<std::string>();
                else if (payload.is_object()) versionId = payload.value("id", std::string{});
                if (versionId.empty() || versionId.rfind("version-", 0) != 0 ||
                    versionId.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != std::string::npos) {
                    return "{\"success\":false,\"error\":\"Invalid Roblox version identifier.\"}";
                }
                const auto versions = detectInstalledRobloxVersions();
                const auto found = std::find_if(versions.begin(), versions.end(), [&](const auto& version) {
                    return version.id == versionId;
                });
                if (found == versions.end() || !fs::exists(found->executable)) {
                    return "{\"success\":false,\"error\":\"This Roblox version is no longer installed.\"}";
                }
                const HINSTANCE launched = ShellExecuteW(
                    nullptr, L"open", found->executable.c_str(), nullptr, found->directory.c_str(), SW_SHOWNORMAL
                );
                if (reinterpret_cast<INT_PTR>(launched) <= 32) {
                    return "{\"success\":false,\"error\":\"Windows could not launch this Roblox installation. It may be corrupted.\"}";
                }
                return "{\"success\":true}";
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return "{\"success\":false,\"error\":\"Roblox launching is only available on Windows.\"}";
#endif
        });

        w.bind("nativeApplyRobloxWindowCustomization", [](const std::string&) -> std::string {
#ifdef _WIN32
            try {
                return applyRobloxWindowCustomization().dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return nlohmann::json({{"success", false},
                {"error", "Roblox window customization is only available on Windows."}}).dump();
#endif
        });

        w.bind("nativeLaunchRobloxCompanions", [](const std::string&) -> std::string {
#ifdef _WIN32
            try {
                return launchRobloxCompanionPrograms().dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return nlohmann::json({{"success", false},
                {"error", "Companion program launching is only available on Windows."}}).dump();
#endif
        });

        w.bind("nativeCleanRobloxCache", [](const std::string&) -> std::string {
#ifdef _WIN32
            try {
                if (isRobloxPlayerRunning()) {
                    return nlohmann::json({
                        {"success", false},
                        {"error", "Close every Roblox Player window before automatic cleanup. No files were changed."}
                    }).dump();
                }
                const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
                if (!localAppData || !*localAppData) {
                    return nlohmann::json({
                        {"success", false},
                        {"error", "Windows did not provide the local application data folder."}
                    }).dump();
                }
                const auto cleanup = y4hr::bootstrapper::cleanRobloxTemporaryFiles(localAppData);
                return nlohmann::json({
                    {"success", cleanup.success},
                    {"removedEntries", cleanup.removedEntries},
                    {"error", cleanup.error}
                }).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return nlohmann::json({
                {"success", false},
                {"error", "Roblox cache cleanup is only available on Windows."}
            }).dump();
#endif
        });

        w.bind("nativeDownloadCurrentRoblox", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            std::string error;
            const bool started = robloxLiveInstaller.start(error);
            return nlohmann::json({
                {"success", started}, {"pending", started}, {"error", error}
            }).dump();
#else
            return "{\"success\":false,\"error\":\"Roblox download is only available on Windows.\"}";
#endif
        });

        // ---- native <-> JS bridge: account session ----
        // Discord OAuth runs in the system browser; native persistence always
        // verifies the returned signed session with the account server.

        auto verifyAndSaveLicense = [](const std::string& serializedLicense) -> nlohmann::json {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
            (void)serializedLicense;
            return nlohmann::json{{"activated", false},
                {"error", "License sign-in is temporarily disabled."}};
#else
            license_state_lock::Guard sharedLicenseStateLock;
            License candidate = parseLicense(stripArrayWrapper(serializedLicense));
            std::string refreshedToken;
            std::string verifiedRole;
            std::string verificationError;
            const DWORD status = sendLicenseHeartbeat(
                candidate.sessionToken, refreshedToken, nullptr, &verifiedRole, &verificationError);
            if (status < 200 || status >= 300 || verifiedRole.empty()) {
                g_licenseAuthorized = false;
                return nlohmann::json{
                    {"activated", false},
                    {"error", verificationError.empty()
                        ? "Native license verification failed" : verificationError}
                };
            }
            if (!refreshedToken.empty()) candidate.sessionToken = refreshedToken;
            candidate.role = verifiedRole;
            std::string savedLicense;
            {
                std::lock_guard<std::mutex> lock(g_licenseMutex);
                g_license = std::move(candidate);
                g_licenseAuthorized = true;
                saveLicense(g_licensePath, g_license);
                savedLicense = serializeLicense(g_license);
            }
            loadMacroHotkeys();
            return nlohmann::json::parse(savedLicense);
#endif
        };

        w.bind(Y4H_OBF("nativeLoadLicense"), [](const std::string& /*req*/) -> std::string {
            std::lock_guard<std::mutex> lock(g_licenseMutex);
            return serializeLicense(g_license);
        });

        w.bind(Y4H_OBF("nativeSaveLicense"), [verifyAndSaveLicense](const std::string& req) -> std::string {
            return verifyAndSaveLicense(req).dump();
        });

        w.bind("nativeVerifyLicenseAsync",
            [dispatchStartupResult, verifyAndSaveLicense](const std::string& req) -> std::string {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
                try {
                    const auto request = nlohmann::json::parse(stripArrayWrapper(req));
                    return verifyAndSaveLicense(request.at("license").dump()).dump();
                } catch (const std::exception& error) {
                    return nlohmann::json{{"activated", false}, {"error", error.what()}}.dump();
                }
#else
                try {
                    const auto request = nlohmann::json::parse(stripArrayWrapper(req));
                    const std::string requestId = request.value("requestId", std::string{});
                    if (requestId.empty() || requestId.size() > 128 ||
                        !request.contains("license") || !request["license"].is_object()) {
                        return R"({"success":false,"error":"Invalid Discord session verification request."})";
                    }
                    const std::string serializedLicense = request["license"].dump();
                    auto worker = makeGuardedThread("Discord session verification",
                        [dispatchStartupResult, verifyAndSaveLicense, requestId, serializedLicense]() {
                            nlohmann::json result;
                            try {
                                result = verifyAndSaveLicense(serializedLicense);
                            } catch (const std::exception& error) {
                                result = {{"activated", false}, {"error", error.what()}};
                            } catch (...) {
                                result = {{"activated", false},
                                    {"error", "Unknown Discord session verification error."}};
                            }
                            dispatchStartupResult("license-session", requestId, result);
                        });
                    worker.detach();
                    return R"({"success":true,"pending":true})";
                } catch (const std::exception& error) {
                    return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
                }
#endif
        });

        w.bind(Y4H_OBF("nativeClearLicense"), [](const std::string& /*req*/) -> std::string {
#ifdef Y4H_LOCAL_NO_LICENSE_MODE
            return R"({"activated":true,"role":"member","type":"local-no-license-test"})";
#elif defined(Y4H_TEMPORARY_OFFLINE_MODE)
            return R"({"activated":true,"role":"member","type":"temporary-offline"})";
#else
            license_state_lock::Guard sharedLicenseStateLock;
            std::string result;
            {
                std::lock_guard<std::mutex> lock(g_licenseMutex);
                g_license = License{};
                g_licenseAuthorized = false;
                saveLicense(g_licensePath, g_license);
                result = serializeLicense(g_license);
            }
            return result;
#endif
        });

        // ---- native <-> JS bridge: Fast Flags injection ----
        // nativeApplyFlags receives a JSON object  { "FlagName": value, ... }
        // and uses WriteProcessMemory to set each flag in the running Roblox process.
        // Returns { "ok": <n>, "fail": <n>, "error": "<msg>" }.

        w.bind("nativeGetDebugLogs", [](const std::string&) -> std::string {
            return appDebugLogJson();
        });
        w.bind("nativeClearDebugLogs", [](const std::string&) -> std::string {
            clearAppDebugLog();
            appendAppDebugLog("[console] Log history cleared");
            return "true";
        });
        w.bind("nativeAppendDebugLog", [](const std::string& req) -> std::string {
            const std::string message = extractSingleStringArg(req);
            if (message.empty()) return "false";
            appendAppDebugLog("[ui] " + message.substr(0, 2000));
            return "true";
        });
        w.bind("nativeAppendProfileSelfCheck", [](const std::string& req) -> std::string {
            const std::string message = extractSingleStringArg(req);
            if (message.empty()) return "false";
            appendStartupLog("PROFILE UI " + message.substr(0, 1000));
            return "true";
        });

        w.bind(Y4H_OBF("nativeApplyFlags"), [](const std::string& req) -> std::string {
            if (!hasNativeLicense()) {
                appendAppDebugLog("[inject] Rejected: license verification required");
                return Y4H_OBF(R"({"ok":0,"fail":0,"error":"License verification required"})");
            }
#ifdef _WIN32
            const bool alreadyOwned = ownsModuleProcessLock("fastflag-injection");
            if (!acquireModuleProcessLock("fastflag-injection")) {
                const std::string message = g_moduleLockConflicts["fastflag-injection"];
                appendStartupLog("module lock unavailable: " + message);
                return nlohmann::json({{"ok", 0}, {"fail", 0}, {"error", message}}).dump();
            }
            if (!alreadyOwned) appendStartupLog("module lock acquired: fastflag-injection");
            // req arrives as [{"FlagName": value, ...}] — strip outer array wrapper
            std::string inner = stripArrayWrapper(req);
            // Strip a possible extra array layer (some webview versions double-wrap)
            if (!inner.empty() && inner.front() == '[')
                inner = inner.substr(1, inner.size() >= 2 ? inner.size() - 2 : 0);

            // Parse the flat JSON object into a name->value map
            std::unordered_map<std::string, std::string> flags;
            // Simple hand-rolled parser (same as the rest of the codebase —
            // no third-party JSON dependency).
            {
                size_t pos = 0;
                while (pos < inner.size() && inner[pos] != '{') pos++;
                pos++; // skip '{'
                while (pos < inner.size() && inner[pos] != '}') {
                    while (pos < inner.size() &&
                           (inner[pos] == ',' || std::isspace((unsigned char)inner[pos])))
                        pos++;
                    if (pos >= inner.size() || inner[pos] == '}') break;
                    // key
                    if (inner[pos] != '"') { pos++; continue; }
                    pos++;
                    size_t ks = pos;
                    while (pos < inner.size() && inner[pos] != '"') {
                        if (inner[pos] == '\\') pos++;
                        pos++;
                    }
                    std::string key = inner.substr(ks, pos - ks);
                    if (pos < inner.size()) pos++;
                    // colon
                    while (pos < inner.size() && inner[pos] != ':') pos++;
                    pos++;
                    while (pos < inner.size() && std::isspace((unsigned char)inner[pos])) pos++;
                    // value
                    std::string val;
                    if (pos < inner.size() && inner[pos] == '"') {
                        pos++;
                        size_t vs = pos;
                        while (pos < inner.size() && inner[pos] != '"') {
                            if (inner[pos] == '\\') pos++;
                            pos++;
                        }
                        val = inner.substr(vs, pos - vs);
                        if (pos < inner.size()) pos++;
                    } else {
                        size_t vs = pos;
                        while (pos < inner.size() && inner[pos] != ',' && inner[pos] != '}') pos++;
                        val = inner.substr(vs, pos - vs);
                        while (!val.empty() && std::isspace((unsigned char)val.back()))
                            val.pop_back();
                    }
                    if (!key.empty()) flags[key] = val;
                }
            }

            if (flags.empty()) {
                appendAppDebugLog("[inject] Rejected: request contained no parseable flags");
                return "{\"ok\":0,\"fail\":0,\"error\":\"No flags parsed from input\"}";
            }

            appendAppDebugLog("[inject] Request received: " + std::to_string(flags.size()) +
                              " flag(s)");
            for (const auto& [name, value] : flags)
                appendAppDebugLog("[inject] Requested " + name + "=" + value);
            InjectResult r = runInjectWithMessagePumping([&]() {
                std::lock_guard<std::mutex> offsetLock(g_fastFlagOperationMutex);
                return getInjector().applyAll(flags);
            });
            if (r.ok > 0) g_usageFlagsApplied.fetch_add(1);
            appendAppDebugLog("[inject] Request finished: writes accepted=" +
                              std::to_string(r.ok) + ", failed=" + std::to_string(r.fail) +
                              ", skipped=" + std::to_string(r.skipped) +
                              (r.lastError.empty() ? std::string{} : ", detail=" + r.lastError));
            std::ostringstream oss;
            oss << "{\"ok\":" << r.ok
                << ",\"fail\":" << r.fail
                << ",\"skipped\":" << r.skipped
                << ",\"error\":\"" << jsonEscapeSimple(r.lastError) << "\"}";
            return oss.str();
#else
            return "{\"ok\":0,\"fail\":0,\"error\":\"Injection is Windows-only\"}";
#endif
        });

        w.bind("nativeStartAutoInject", [&w, webviewAlive, webviewDispatchMutex](const std::string& req) -> std::string {
#ifdef _WIN32
            if (!hasNativeLicense()) {
                return R"({"success":false,"error":"License verification required"})";
            }
            const bool alreadyOwned = ownsModuleProcessLock("fastflag-injection");
            if (!acquireModuleProcessLock("fastflag-injection")) {
                const std::string message = g_moduleLockConflicts["fastflag-injection"];
                appendStartupLog("module lock unavailable: " + message);
                return nlohmann::json({{"success", false}, {"error", message}}).dump();
            }
            if (!alreadyOwned) appendStartupLog("module lock acquired: fastflag-injection");

            if (g_autoInjectionWorkerActive.exchange(true)) {
                return R"({"success":false,"busy":true,"error":"Automatic Fast Flag application is already running."})";
            }

            try {
                nlohmann::json payload = nlohmann::json::parse(stripArrayWrapper(req));
                if (payload.is_array() && payload.size() == 1) payload = payload.front();
                if (!payload.is_object() || payload.empty()) {
                    g_autoInjectionWorkerActive.store(false);
                    return R"({"success":false,"error":"No Fast Flags were provided."})";
                }

                std::unordered_map<std::string, std::string> flags;
                for (auto item = payload.begin(); item != payload.end(); ++item) {
                    flags[item.key()] = item.value().is_string()
                        ? item.value().get<std::string>()
                        : item.value().dump();
                }

                auto worker = makeGuardedThread("automatic Fast Flag application",
                    [&w, webviewAlive, webviewDispatchMutex, flags = std::move(flags)]() mutable {
                        nlohmann::json response;
                        try {
                            if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST)) {
                                appendStartupLog("Automatic Fast Flag worker could not lower its thread priority.");
                            }

                            InjectResult bestResult;
                            const int attempts = isRobloxPlayerRunning() ? 1 : 0;
                            int successfulAttempts = 0;
                            if (attempts > 0) {
                                InjectResult result;
                                {
                                    std::lock_guard<std::mutex> injectorLock(g_fastFlagOperationMutex);
                                    result = getInjector().applyAll(flags, false);
                                }
                                if (result.ok > 0) {
                                    successfulAttempts = 1;
                                    bestResult = std::move(result);
                                } else if (bestResult.lastError.empty()) {
                                    bestResult = std::move(result);
                                }
                            }

                            if (attempts == 0) {
                                response = {
                                    {"success", false},
                                    {"ok", 0},
                                    {"fail", static_cast<int>(flags.size())},
                                    {"attempts", 0},
                                    {"successfulAttempts", 0},
                                    {"error", "Roblox closed before Fast Flags could be applied."}
                                };
                            } else {
                                if (successfulAttempts > 0) g_usageFlagsApplied.fetch_add(1);
                                response = {
                                    {"success", successfulAttempts > 0},
                                    {"ok", bestResult.ok},
                                    {"fail", bestResult.fail},
                                    {"skipped", bestResult.skipped},
                                    {"attempts", attempts},
                                    {"successfulAttempts", successfulAttempts},
                                    {"error", bestResult.lastError}
                                };
                            }
                        } catch (const std::exception& error) {
                            response = {
                                {"success", false},
                                {"ok", 0},
                                {"fail", static_cast<int>(flags.size())},
                                {"error", error.what()}
                            };
                        } catch (...) {
                            response = {
                                {"success", false},
                                {"ok", 0},
                                {"fail", static_cast<int>(flags.size())},
                                {"error", "Automatic Fast Flag application failed unexpectedly."}
                            };
                        }

                        response["flags"] = nlohmann::json::object();
                        for (const auto& [name, value] : flags)
                            response["flags"][name] = value;
                        g_autoInjectionWorkerActive.store(false);
                        const std::string resultJson = response.dump();
                        std::lock_guard<std::mutex> dispatchLock(*webviewDispatchMutex);
                        if (!webviewAlive->load()) return;
                        w.dispatch([&w, webviewAlive, webviewDispatchMutex, resultJson]() {
                            std::lock_guard<std::mutex> callbackLock(*webviewDispatchMutex);
                            if (!webviewAlive->load()) return;
                            w.eval("if(typeof window.handleAutoInjectResult==='function')window.handleAutoInjectResult(" +
                                   resultJson + ");");
                        });
                    });
                worker.detach();
                return R"({"success":true,"pending":true})";
            } catch (const std::exception& error) {
                g_autoInjectionWorkerActive.store(false);
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            } catch (...) {
                g_autoInjectionWorkerActive.store(false);
                return R"({"success":false,"error":"Could not start automatic Fast Flag application."})";
            }
#else
            return R"({"success":false,"error":"Automatic Fast Flag application is Windows-only."})";
#endif
        });

        // Offset refresh never blocks WebView's UI thread. The lifetime token
        // prevents a late network completion from reaching a closed WebView.
        w.bind(Y4H_OBF("nativeFetchOffsets"), [&w, webviewAlive, webviewDispatchMutex](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            static std::atomic_bool refreshActive{false};
            if (refreshActive.exchange(true)) return R"({"success":false,"pending":true})";
            auto dispatchResult = [&w, webviewAlive, webviewDispatchMutex](const nlohmann::json& result) {
                const std::string payload = result.dump();
                std::lock_guard<std::mutex> dispatchLock(*webviewDispatchMutex);
                if (!webviewAlive->load()) return;
                w.dispatch([&w, webviewAlive, webviewDispatchMutex, payload]() {
                    std::lock_guard<std::mutex> callbackLock(*webviewDispatchMutex);
                    if (!webviewAlive->load()) return;
                    w.eval("if(typeof window.handleOffsetRefreshResult==='function')window.handleOffsetRefreshResult(" + payload + ");");
                });
            };
            makeGuardedThread("offset refresh", [&w, webviewAlive, webviewDispatchMutex, dispatchResult]() {
                try {
                    const std::string path = exeDirectory() + "/" + kFFlagsFile;
                    OffsetInfo r;
                    {
                        std::lock_guard<std::mutex> offsetLock(g_fastFlagOperationMutex);
                        r = fetchOffsetsFromRemote(path, currentRobloxLiveVersionId());
                        if (r.success && !getInjector().loadOffsets(path)) {
                            r.success = false;
                            r.error = "Downloaded offsets could not be loaded: " + getInjector().lastError();
                        }
                    }
                    nlohmann::json result{{"success",r.success},{"pending",false},{"totalOffsets",r.totalOffsets},
                        {"robloxVersion",r.robloxVersion},{"dumpedAt",r.dumpedAt},{"source",r.source},{"error",r.error}};
                    refreshActive = false;
                    dispatchResult(result);
                } catch (const std::exception& error) {
                    refreshActive = false;
                    appendStartupLog(std::string("offset refresh failed: ") + error.what());
                    dispatchResult({{"success",false},{"pending",false},{"robloxVersion","Unavailable"},
                        {"dumpedAt","Unavailable"},{"error",error.what()}});
                } catch (...) {
                    refreshActive = false;
                    appendStartupLog("offset refresh failed with an unknown exception");
                    dispatchResult({{"success",false},{"pending",false},{"robloxVersion","Unavailable"},
                        {"dumpedAt","Unavailable"},{"error","Offset refresh failed with an unknown exception."}});
                }
            }).detach();
            return R"({"success":true,"pending":true})";
#else
            return "{\"success\":false,\"error\":\"Windows only\"}";
#endif
        });

        w.bind("nativeApiMonitorLoadWebhook", [](const std::string&) -> std::string {
#ifdef _WIN32
            try {
                return nlohmann::json({{"success", true}, {"webhook", loadApiMonitorWebhook()}}).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return R"({"success":false,"error":"Secure webhook storage is available on Windows only."})";
#endif
        });

        w.bind("nativeApiMonitorSaveWebhook", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto input = nlohmann::json::parse(extractWebviewJsonPayload(req));
                const auto webhook = input.find("webhook");
                if (webhook == input.end() || !webhook->is_string()) {
                    throw std::runtime_error("The Discord webhook value is invalid.");
                }
                saveApiMonitorWebhook(webhook->get<std::string>());
                return R"({"success":true})";
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return R"({"success":false,"error":"Secure webhook storage is available on Windows only."})";
#endif
        });

        w.bind("nativeApiMonitorSendWebhook", [&w, webviewAlive, webviewDispatchMutex](const std::string& req) -> std::string {
#ifdef _WIN32
            static std::atomic_uint activeRequests{0};
            try {
                const auto input = nlohmann::json::parse(extractWebviewJsonPayload(req));
                const std::string requestId = input.value("requestId", std::string{});
                const std::string url = input.value("url", std::string{});
                const std::string body = input.value("body", std::string{});
                if (requestId.empty() || requestId.size() > 128 || url.empty() || body.empty() ||
                    body.size() > 1024 * 1024 || !nlohmann::json::accept(body)) {
                    return R"({"accepted":false,"error":"Invalid webhook request ID, URL, or JSON body."})";
                }
                if (activeRequests.fetch_add(1) >= 4) {
                    activeRequests.fetch_sub(1);
                    return R"({"accepted":false,"error":"Too many Discord webhook requests are in progress."})";
                }
                std::thread worker;
                try {
                    worker = makeGuardedThread("Discord webhook request", [&w, webviewAlive,
                        webviewDispatchMutex, requestId, url, body]() {
                    struct ActiveRequestGuard {
                        std::atomic_uint& count;
                        ~ActiveRequestGuard() { count.fetch_sub(1); }
                    } activeRequestGuard{activeRequests};

                    nlohmann::json result{{"requestId", requestId}, {"success", false}};
                    try {
                        const ApiMonitorHttpResponse response = postDiscordWebhookJson(url, body);
                        result["status"] = response.status;
                        result["success"] = response.status >= 200 && response.status < 300;
                        if (!result["success"].get<bool>()) result["error"] = "Discord returned HTTP " + std::to_string(response.status);
                    } catch (const std::exception& error) {
                        result["error"] = error.what();
                    } catch (...) {
                        result["error"] = "The Discord webhook request failed with an unknown error.";
                    }

                    const std::string payload = result.dump();
                    std::lock_guard<std::mutex> dispatchLock(*webviewDispatchMutex);
                    if (!webviewAlive->load()) return;
                    w.dispatch([&w, webviewAlive, webviewDispatchMutex, payload]() {
                        std::lock_guard<std::mutex> callbackLock(*webviewDispatchMutex);
                        if (!webviewAlive->load()) return;
                        w.eval("if(typeof window.handleApiMonitorWebhookResult==='function')window.handleApiMonitorWebhookResult(" +
                               payload + ");");
                    });
                    });
                } catch (...) {
                    activeRequests.fetch_sub(1);
                    throw;
                }
                worker.detach();
                return R"({"accepted":true})";
            } catch (const std::exception& error) {
                return nlohmann::json({{"accepted", false}, {"error", error.what()}}).dump();
            } catch (...) {
                return R"({"accepted":false,"error":"Could not start the Discord webhook request."})";
            }
#else
            return R"({"accepted":false,"error":"Discord webhook delivery is available on Windows only."})";
#endif
        });

        w.bind("nativeApiMonitorCheckBloxPresence", [&w, webviewAlive, webviewDispatchMutex](const std::string& req) -> std::string {
#ifdef _WIN32
            static std::atomic_uint activeRequests{0};
            try {
                const auto input = nlohmann::json::parse(extractWebviewJsonPayload(req));
                const std::string requestId = input.value("requestId", std::string{});
                const auto identities = input.value("identities", nlohmann::json::array());
                if (requestId.empty() || requestId.size() > 128 || !identities.is_array() ||
                    identities.empty() || identities.size() > 200) {
                    return R"({"accepted":false,"error":"Invalid request ID or Roblox player list."})";
                }
                if (activeRequests.fetch_add(1) >= 2) {
                    activeRequests.fetch_sub(1);
                    return R"({"accepted":false,"error":"Too many Roblox presence checks are in progress."})";
                }
                std::thread worker;
                try {
                    worker = makeGuardedThread("Blox Fruits presence check", [&w, webviewAlive,
                        webviewDispatchMutex, requestId, identities]() {
                        struct ActiveRequestGuard {
                            std::atomic_uint& count;
                            ~ActiveRequestGuard() { count.fetch_sub(1); }
                        } activeRequestGuard{activeRequests};

                        nlohmann::json result{{"requestId", requestId}, {"success", false}};
                        try {
                            result["results"] = checkBloxFruitsPlayerPresence(identities);
                            result["success"] = true;
                        } catch (const std::exception& error) {
                            result["error"] = error.what();
                        } catch (...) {
                            result["error"] = "Roblox player presence could not be checked.";
                        }

                        const std::string payload = result.dump();
                        std::lock_guard<std::mutex> dispatchLock(*webviewDispatchMutex);
                        if (!webviewAlive->load()) return;
                        w.dispatch([&w, webviewAlive, webviewDispatchMutex, payload]() {
                            std::lock_guard<std::mutex> callbackLock(*webviewDispatchMutex);
                            if (!webviewAlive->load()) return;
                            w.eval("if(typeof window.handleApiMonitorBloxPresence==='function')window.handleApiMonitorBloxPresence(" +
                                   payload + ");");
                        });
                    });
                } catch (...) {
                    activeRequests.fetch_sub(1);
                    throw;
                }
                worker.detach();
                return R"({"accepted":true})";
            } catch (const std::exception& error) {
                return nlohmann::json({{"accepted", false}, {"error", error.what()}}).dump();
            } catch (...) {
                return R"({"accepted":false,"error":"Could not start the Roblox presence check."})";
            }
#else
            return R"({"accepted":false,"error":"Roblox presence checks are available on Windows only."})";
#endif
        });

        // nativeGetOffsetInfo — returns current in-memory offset stats
        // (useful to read the count without re-downloading).
        w.bind("nativeGetOffsetInfo", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            std::lock_guard<std::mutex> offsetLock(g_fastFlagOperationMutex);
            FastFlagInjector& inj = getInjector();
            std::ostringstream oss;
            oss << "{\"totalOffsets\":" << inj.offsetCount()
                << ",\"hasOffsets\":"   << (inj.hasOffsets() ? "true" : "false")
                << "}";
            return oss.str();
#else
            return "{\"totalOffsets\":0,\"hasOffsets\":false}";
#endif
        });

        w.bind("nativeGetFastFlagCatalog", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            try {
                return buildFastFlagCatalog().dump();
            } catch (const std::exception& error) {
                return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
            }
#else
            return R"({"success":false,"error":"Fast Flag offsets are available in the Windows app."})";
#endif
        });

        w.bind("nativeGetFastFlagCatalogAsync",
            [dispatchStartupResult](const std::string& req) -> std::string {
#ifdef _WIN32
                try {
                    const auto request = nlohmann::json::parse(stripArrayWrapper(req));
                    const std::string requestId = request.value("requestId", std::string{});
                    if (requestId.empty() || requestId.size() > 128) {
                        return R"({"success":false,"error":"Invalid Fast Flag catalog request."})";
                    }
                    auto worker = makeGuardedThread("Fast Flag catalog loading",
                        [dispatchStartupResult, requestId]() {
                            nlohmann::json result;
                            try {
                                std::lock_guard<std::mutex> operationLock(g_fastFlagOperationMutex);
                                result = buildFastFlagCatalog();
                            } catch (const std::exception& error) {
                                result = {{"success", false}, {"error", error.what()}};
                            } catch (...) {
                                result = {{"success", false},
                                    {"error", "Unknown Fast Flag catalog loading error."}};
                            }
                            dispatchStartupResult("fastflag-catalog", requestId, result);
                        });
                    worker.detach();
                    return R"({"success":true,"pending":true})";
                } catch (const std::exception& error) {
                    return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
                }
#else
                (void)req;
                return R"({"success":false,"error":"Fast Flag offsets are available in the Windows app."})";
#endif
            });

        w.bind("nativeRefreshFastFlagAllowlist", [&w, webviewAlive, webviewDispatchMutex](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            static std::atomic_bool refreshActive{false};
            if (refreshActive.exchange(true)) return R"({"success":false,"pending":true})";
            makeGuardedThread("Fast Flag allowlist refresh", [&w, webviewAlive, webviewDispatchMutex]() {
                nlohmann::json result;
                try {
                    const std::string response = winHttpRobloxRequest(
                        L"devforum.roblox.com",
                        L"/t/allowlist-for-local-client-configuration-via-fast-flags/3966569.json");
                    result = parseOfficialRobloxFastFlagAllowlist(response);
                    std::lock_guard<std::mutex> allowlistLock(g_fastFlagAllowlistMutex);
                    const std::filesystem::path cachePath = fastFlagAllowlistCachePath();
                    std::error_code error;
                    std::filesystem::create_directories(cachePath.parent_path(), error);
                    if (error) throw std::runtime_error("Could not create offsets folder: " + error.message());
                    const std::filesystem::path temporaryPath = cachePath.wstring() + L".tmp";
                    {
                        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
                        if (!output) throw std::runtime_error("Could not create the allowlist cache file.");
                        output << result.dump(2) << '\n';
                        output.close();
                        if (!output) throw std::runtime_error("Could not finish writing the allowlist cache file.");
                    }
                    if (!MoveFileExW(temporaryPath.c_str(), cachePath.c_str(),
                                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                        const DWORD code = GetLastError();
                        std::filesystem::remove(temporaryPath, error);
                        throw std::runtime_error("Could not update the allowlist cache (Windows error " + std::to_string(code) + ").");
                    }
                    result = {{"success", true}, {"count", result.at("flags").size()}};
                } catch (const std::exception& error) {
                    result = {{"success", false}, {"error", error.what()}};
                    appendStartupLog(std::string("Fast Flag allowlist refresh failed: ") + error.what());
                } catch (...) {
                    result = {{"success", false}, {"error", "Unknown allowlist refresh error."}};
                    appendStartupLog("Fast Flag allowlist refresh failed with an unknown error.");
                }
                refreshActive = false;
                std::lock_guard<std::mutex> dispatchLock(*webviewDispatchMutex);
                if (!webviewAlive->load()) return;
                w.dispatch([&w, webviewAlive, webviewDispatchMutex, payload=result.dump()]() {
                    std::lock_guard<std::mutex> callbackLock(*webviewDispatchMutex);
                    if (!webviewAlive->load()) return;
                    w.eval("if(typeof window.handleFastFlagAllowlistRefresh==='function')window.handleFastFlagAllowlistRefresh(" + payload + ");");
                });
            }).detach();
            return R"({"success":true,"pending":true})";
#else
            return R"({"success":false,"error":"Fast Flag allowlist refresh is Windows-only."})";
#endif
        });

        w.bind("nativeWriteRobloxClientSettings", [](const std::string& req) -> std::string {
#ifdef _WIN32
            try {
                const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                return saveRobloxClientAppSettings(payload.at("flags")).dump();
            } catch (const std::exception& error) {
                return nlohmann::json{{"success", false}, {"error", error.what()}}.dump();
            }
#else
            return R"({"success":false,"error":"Writing Roblox ClientAppSettings.json is Windows-only."})";
#endif
        });

        // nativeKillRoblox — terminates the Roblox process.
        w.bind(Y4H_OBF("nativeKillRoblox"), [](const std::string& /*req*/) -> std::string {
            if (!hasNativeLicense()) return "false";
#ifdef _WIN32
            std::lock_guard<std::mutex> injectorLock(g_fastFlagOperationMutex);
            bool ok = getInjector().killRoblox();
            return ok ? "true" : "false";
#else
            return "false";
#endif
        });

        // nativeIsRobloxRunning — lightweight process-list check (no handle open).
        // Used by the JS Auto Inject polling loop every 5 s to detect a fresh
        // Roblox launch and trigger automatic flag injection.
        w.bind("nativeIsRobloxRunning", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap == INVALID_HANDLE_VALUE) return "false";
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            bool found = false;
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (wcscmp(pe.szExeFile, L"RobloxPlayerBeta.exe") == 0) {
                        found = true; break;
                    }
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
            return found ? "true" : "false";
#else
            return "false";
#endif
        });

        w.bind("nativeIsRobloxWindowReady", [](const std::string& /*req*/) -> std::string {
#ifdef _WIN32
            struct WindowSearch {
                std::unordered_set<DWORD> processIds;
                bool found = false;
            } search;

            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot == INVALID_HANDLE_VALUE) return "false";
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            if (Process32FirstW(snapshot, &entry)) {
                do {
                    if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") == 0)
                        search.processIds.insert(entry.th32ProcessID);
                } while (Process32NextW(snapshot, &entry));
            }
            CloseHandle(snapshot);
            if (search.processIds.empty()) return "false";

            EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
                auto* state = reinterpret_cast<WindowSearch*>(parameter);
                if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
                DWORD processId = 0;
                GetWindowThreadProcessId(window, &processId);
                if (state->processIds.find(processId) == state->processIds.end()) return TRUE;
                RECT client{};
                if (!GetClientRect(window, &client) ||
                    client.right - client.left < 320 ||
                    client.bottom - client.top < 200) return TRUE;
                state->found = true;
                return FALSE;
            }, reinterpret_cast<LPARAM>(&search));
            return search.found ? "true" : "false";
#else
            return "false";
#endif
        });

        // Ensure required data folders exist on first launch so the app doesn't complain
        std::error_code ec;
        fs::create_directories(g_sharedUserDataDirectory / "presets", ec);
        if (!ec) fs::create_directories(g_sharedUserDataDirectory / "macros", ec);
        if (!ec) fs::create_directories(g_sharedUserDataDirectory / "owner_macros", ec);
#ifndef Y4H_APP_PROFILE_STANDALONE
        fs::create_directories(fs::path(exeDirectory()) / "offsets", ec);
#endif
        
        // The UI source is embedded in the executable. WebView2 needs a file://
        // origin to play local clips and display local images, so materialize a
        // private runtime cache file and remove it when the app closes.
        fs::path uiCacheDirectory;
        std::vector<fs::path> uiCacheCandidates;
#ifdef _WIN32
#ifdef Y4H_APP_PROFILE_STANDALONE
        uiCacheCandidates.push_back(g_appStateDirectory / "cache");
#else
        if (const char* localAppData = std::getenv("LOCALAPPDATA")) {
            uiCacheCandidates.push_back(fs::path(localAppData) / "Y4hrware" / "cache");
        }
#endif
#ifdef Y4H_APP_PROFILE_STANDALONE
        uiCacheCandidates.push_back(fs::temp_directory_path(ec) / "Y4hrware" /
            y4h_current_app_profile::dataFolderName / "cache");
#else
        uiCacheCandidates.push_back(fs::temp_directory_path(ec) / "Y4hrware" / "cache");
#endif
#else
#ifdef Y4H_APP_PROFILE_STANDALONE
        uiCacheCandidates.push_back(fs::temp_directory_path(ec) / "Y4hrware" /
            y4h_current_app_profile::dataFolderName / "cache");
#else
        uiCacheCandidates.push_back(fs::temp_directory_path(ec) / "Y4hrware" / "cache");
#endif
#endif
        for (const auto& candidate : uiCacheCandidates) {
            ec.clear();
            fs::create_directories(candidate, ec);
            if (ec) continue;
            const fs::path probe = candidate / ".ui-write-test";
            std::ofstream probeFile(probe, std::ios::binary | std::ios::trunc);
            if (!probeFile) continue;
            probeFile << '1';
            probeFile.close();
            fs::remove(probe, ec);
            uiCacheDirectory = candidate;
            break;
        }
        if (uiCacheDirectory.empty()) throw std::runtime_error("No writable WebView UI cache directory is available");
        const std::string runtimeUiName = "ui." + std::to_string(GetCurrentProcessId()) + "." +
            std::to_string(GetTickCount64()) + ".runtime.html";
        fs::path uiCachePath = uiCacheDirectory / runtimeUiName;
        {
            std::ofstream cachedUi(uiCachePath, std::ios::binary | std::ios::trunc);
            if (!cachedUi) throw std::runtime_error("Unable to create the private UI cache");
            std::string decodedUi =
#ifdef Y4H_CLIP_MANAGER_ONLY
                decodeEmbeddedUi(CLIP_MANAGER_HTML_DATA, CLIP_MANAGER_HTML_DATA_SIZE);
#else
                decodeEmbeddedUi(UI_HTML_DATA, UI_HTML_DATA_SIZE);
#endif

#ifdef Y4H_TEMPORARY_OFFLINE_MODE
            constexpr std::string_view offlineModePlaceholder =
                "window.__Y4HRWARE_TEMPORARY_OFFLINE_MODE__ = false;";
            const size_t offlineModePosition = decodedUi.find(offlineModePlaceholder);
            if (offlineModePosition == std::string::npos)
                throw std::runtime_error("The embedded UI is missing its offline-mode setting");
            decodedUi.replace(offlineModePosition, offlineModePlaceholder.size(),
                "window.__Y4HRWARE_TEMPORARY_OFFLINE_MODE__ = true;");
#endif
#ifdef Y4H_LOCAL_NO_LICENSE_MODE
            constexpr std::string_view noLicenseModePlaceholder =
                "window.__Y4HRWARE_NO_LICENSE_MODE__ = false;";
            const size_t noLicenseModePosition = decodedUi.find(noLicenseModePlaceholder);
            if (noLicenseModePosition == std::string::npos)
                throw std::runtime_error("The embedded UI is missing its no-license mode setting");
            decodedUi.replace(noLicenseModePosition, noLicenseModePlaceholder.size(),
                "window.__Y4HRWARE_NO_LICENSE_MODE__ = true;");
#endif
            if (decodedUi.size() < 256 || decodedUi.find("<html") == std::string::npos)
                throw std::runtime_error("The embedded UI is invalid");
            cachedUi.write(decodedUi.data(), static_cast<std::streamsize>(decodedUi.size()));
            cachedUi.flush();
            if (!cachedUi.good()) throw std::runtime_error("Unable to finish writing the private UI cache");
        }
        appendStartupLog("startup: embedded UI prepared in private cache");

        // ---- Clips storage helpers & bindings ----
        auto clipsDir = []() -> std::string {
#ifdef _WIN32
            const char* appdata = std::getenv("APPDATA");
            if (appdata && std::strlen(appdata) > 0) {
                std::string p = std::string(appdata) + "\\Y4hrware\\clips";
                return p;
            }
            return exeDirectory() + "\\clips";
#else
            return exeDirectory() + "/clips";
#endif
        };

        auto clipImportJobs = std::make_shared<std::unordered_map<std::string, std::shared_ptr<ClipImportJob>>>();
        auto clipImportJobsMutex = std::make_shared<std::mutex>();
        auto clipImportSequence = std::make_shared<std::atomic<unsigned long long>>(0);
        auto clipShareJobs = std::make_shared<std::unordered_map<std::string, std::shared_ptr<ClipShareJob>>>();
        auto clipShareJobsMutex = std::make_shared<std::mutex>();
        auto clipShareSequence = std::make_shared<std::atomic<unsigned long long>>(0);
        auto clipRecorder = std::make_shared<ClipRecorder>();

        w.bind("nativeGetClipShareAuthorization", [](const std::string&) -> std::string {
            std::lock_guard<std::mutex> lock(g_licenseMutex);
            if (!g_license.activated || g_license.sessionToken.empty())
                return R"({"success":false,"error":"Sign in to Y4hrware before sharing a clip."})";
            return nlohmann::json({
                {"success", true},
                {"server", "https://y4hrware.vercel.app"},
                {"token", g_license.sessionToken}
            }).dump();
        });

        w.bind(Y4H_OBF("nativeStartClipRecording"), [clipRecorder, &clipsDir](const std::string& req) -> std::string {
            if (!hasNativeLicense()) return Y4H_OBF(R"({"success":false,"error":"License verification required"})");
#ifdef _WIN32
            try {
                if (isModuleDisabled(g_current, "clips"))
                    return R"({"success":false,"error":"Clip Manager is disabled."})";
                if (clipRecorder->isRecording())
                    return R"({"success":false,"error":"A recording is already running."})";
                int fps = 60;
                int outputHeight = 1080;
                bool includeCursor = true;
                bool compatibilityMode = false;
                bool debugFrameDump = false;
                std::string enhancement = "off";
                std::string captureMode = "screen";
                std::string game = "auto";
                try {
                    const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                    if (payload.is_object()) {
                        fps = std::clamp(payload.value("fps", 60), 15, 240);
                        const int requestedHeight = payload.value("height", 1080);
                        outputHeight = requestedHeight == 0 ? 0 : std::clamp(requestedHeight, 720, 2160);
                        includeCursor = payload.value("includeCursor", true);
                        compatibilityMode = payload.value("compatibilityMode", false);
                        debugFrameDump = payload.value("debugFrameDump", false);
                        enhancement = payload.value("enhancement", std::string("off"));
                        captureMode = payload.value("captureMode", std::string("screen"));
                        game = payload.value("game", std::string("auto"));
                    }
                } catch (...) {}
                int seconds = 30;
                int hotkey = VK_F10;
                try {
                    const auto payload = nlohmann::json::parse(stripArrayWrapper(req));
                    if (payload.is_object()) {
                        seconds = payload.value("seconds", 30) == 15 ? 15 : 30;
                        hotkey = std::clamp(payload.value("hotkey", static_cast<int>(VK_F10)), 1, 255);
                    }
                } catch (...) {}
                g_replaySeconds = seconds;
                g_replayHotkey = hotkey;
                const fs::path replayDir = fs::path(clipsDir()) / ".replay";
                fs::create_directories(replayDir);
                const fs::path path = replayDir / "active-buffer.mp4";
                std::error_code removeError;
                fs::remove(path, removeError);
                if (!clipRecorder->start(path.string(), fps, outputHeight, includeCursor,
                                         enhancement, captureMode, game, false,
                                         compatibilityMode, debugFrameDump))
                    return R"({"success":false,"error":"The recorder could not start."})";
                return nlohmann::json({{"success", true}, {"path", path.string()}}).dump();
            } catch (const std::exception& error) {
                return nlohmann::json({{"success", false}, {"error", error.what()}}).dump();
            }
#else
            return R"({"success":false,"error":"Native recording is only available on Windows."})";
#endif
        });

        w.bind("nativeStopClipRecording", [clipRecorder](const std::string&) -> std::string {
            clipRecorder->stop();
            return clipRecorder->statusJson();
        });

        w.bind(Y4H_OBF("nativeSaveReplayClip"), [clipRecorder, &clipsDir](const std::string&) -> std::string {
            if (!hasNativeLicense()) return Y4H_OBF(R"({"success":false,"error":"License verification required"})");
#ifdef _WIN32
            if (!clipRecorder->isRecording())
                return R"({"success":false,"error":"Replay Buffer is turned off."})";
            const auto now = std::chrono::system_clock::now();
            const auto time = std::chrono::system_clock::to_time_t(now);
            std::tm localTime{};
            localtime_s(&localTime, &time);
            std::ostringstream filename;
            filename << "Replay_" << std::put_time(&localTime, "%Y-%m-%d_%H-%M-%S") << ".mp4";
            const fs::path replayDestination = fs::path(clipsDir()) / "Replays";
            std::error_code createError;
            fs::create_directories(replayDestination, createError);
            const fs::path destination = replayDestination / filename.str();
            const bool saved = clipRecorder->saveReplay(destination.string(), g_replaySeconds.load());
            if (saved) {
                try {
                    const fs::path thumbnail = destination.parent_path() /
                        (destination.stem().string() + ".thumb.jpg");
                    generateThumbnailIfVideo(destination, thumbnail);
                } catch (...) {}
                showReplaySavedNotification(destination.filename().wstring());
            }
            return nlohmann::json({
                {"success", saved},
                {"path", destination.string()},
                {"seconds", g_replaySeconds.load()},
                {"error", saved ? "" : "The replay clip could not be finalized."}
            }).dump();
#else
            return R"({"success":false,"error":"Replay Buffer is only available on Windows."})";
#endif
        });

        w.bind("nativeClipRecordingStatus", [clipRecorder](const std::string&) -> std::string {
            return clipRecorder->statusJson();
        });

        w.bind("nativePickClips", [](const std::string& req) -> std::string {
#ifdef _WIN32
            std::string inner = stripArrayWrapper(req);
            std::string mode;
            jsonExtractString(inner, "mode", mode);
            IFileOpenDialog* dialog = nullptr;
            if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return "[]";
            DWORD options = 0;
            dialog->GetOptions(&options);
            options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
            if (mode == "folder") options |= FOS_PICKFOLDERS;
            else options |= FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST;
            dialog->SetOptions(options);
            if (mode != "folder") {
                COMDLG_FILTERSPEC filters[] = {
                    {L"Video files", L"*.mp4;*.mkv;*.webm;*.mov;*.avi;*.m4v;*.wmv"},
                    {L"All files", L"*.*"}
                };
                dialog->SetFileTypes(2, filters);
            }
            std::ostringstream result;
            result << "[";
            bool first = true;
            if (SUCCEEDED(dialog->Show(nullptr))) {
                if (mode == "folder") {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&item))) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                            result << "\"" << jsonEscapeSimple(std::filesystem::path(path).string()) << "\"";
                            CoTaskMemFree(path);
                        }
                        item->Release();
                    }
                } else {
                    IShellItemArray* items = nullptr;
                    if (SUCCEEDED(dialog->GetResults(&items))) {
                        DWORD count = 0;
                        items->GetCount(&count);
                        for (DWORD i = 0; i < count; ++i) {
                            IShellItem* item = nullptr;
                            if (FAILED(items->GetItemAt(i, &item))) continue;
                            PWSTR path = nullptr;
                            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                                if (!first) result << ",";
                                first = false;
                                result << "\"" << jsonEscapeSimple(std::filesystem::path(path).string()) << "\"";
                                CoTaskMemFree(path);
                            }
                            item->Release();
                        }
                        items->Release();
                    }
                }
            }
            result << "]";
            dialog->Release();
            return result.str();
#else
            (void)req;
            return "[]";
#endif
        });

        w.bind("nativeStartClipImport", [clipImportJobs, clipImportJobsMutex, clipImportSequence, &clipsDir](const std::string& req) -> std::string {
            std::string inner = stripArrayWrapper(req);
            std::string source;
            std::string destination;
            jsonExtractString(inner, "path", source);
            jsonExtractString(inner, "destFolder", destination);
            if (source.empty()) return "{\"success\":false,\"error\":\"missing source\"}";
            auto job = std::make_shared<ClipImportJob>();
            const std::string id = std::to_string(++(*clipImportSequence));
            {
                std::lock_guard<std::mutex> lock(*clipImportJobsMutex);
                (*clipImportJobs)[id] = job;
            }
            const std::string destinationRoot = clipsDir();
            std::thread([job, source, destination, destinationRoot]() {
                try {
                    fs::path sourcePath(source);
                    std::vector<fs::path> files;
                    if (fs::is_directory(sourcePath)) {
                        for (const auto& child : fs::directory_iterator(sourcePath)) {
                            if (child.is_regular_file() && isClipVideoFile(child.path())) files.push_back(child.path());
                        }
                    } else if (fs::is_regular_file(sourcePath) && isClipVideoFile(sourcePath)) {
                        files.push_back(sourcePath);
                    }
                    job->total = static_cast<int>(files.size());
                    if (files.empty()) throw std::runtime_error("No supported video file found");
                    std::string folderName = destination.empty()
                        ? (fs::is_directory(sourcePath) ? sanitizeFilename(sourcePath.filename().string()) : "Imported")
                        : sanitizeFilename(destination);
                    fs::path targetFolder = fs::path(destinationRoot) / folderName;
                    std::error_code ec;
                    fs::create_directories(targetFolder, ec);
                    if (ec) throw std::runtime_error("Unable to create destination folder");
                    for (const auto& file : files) {
                        {
                            std::lock_guard<std::mutex> lock(job->messageMutex);
                            job->message = "Importing " + file.filename().string();
                        }
                        fs::path target = targetFolder / file.filename();
                        fs::copy_file(file, target, fs::copy_options::overwrite_existing, ec);
                        if (ec) throw std::runtime_error("Unable to copy " + file.filename().string());
                        fs::path thumbnail = target.parent_path() / (target.stem().string() + ".thumb.jpg");
                        generateThumbnailIfVideo(target, thumbnail);
                        ++job->completed;
                    }
                } catch (const std::exception& error) {
                    job->failed = true;
                    std::lock_guard<std::mutex> lock(job->messageMutex);
                    job->message = error.what();
                }
                job->finished = true;
            }).detach();
            return std::string("{\"success\":true,\"jobId\":\"") + id + "\"}";
        });

        w.bind("nativeClipImportStatus", [clipImportJobs, clipImportJobsMutex](const std::string& req) -> std::string {
            std::string inner = stripArrayWrapper(req);
            std::string id;
            jsonExtractString(inner, "jobId", id);
            std::shared_ptr<ClipImportJob> job;
            {
                std::lock_guard<std::mutex> lock(*clipImportJobsMutex);
                auto it = clipImportJobs->find(id);
                if (it == clipImportJobs->end()) return "{\"success\":false,\"error\":\"unknown job\"}";
                job = it->second;
            }
            std::string message;
            {
                std::lock_guard<std::mutex> lock(job->messageMutex);
                message = job->message;
            }
            std::ostringstream response;
            response << "{\"success\":true,\"finished\":" << (job->finished ? "true" : "false")
                     << ",\"failed\":" << (job->failed ? "true" : "false")
                     << ",\"completed\":" << job->completed << ",\"total\":" << job->total
                     << ",\"message\":\"" << jsonEscapeSimple(message) << "\"}";
            if (job->finished) {
                std::lock_guard<std::mutex> lock(*clipImportJobsMutex);
                clipImportJobs->erase(id);
            }
            return response.str();
        });

        w.bind("nativeListClips", [&clipsDir](const std::string& /*req*/) -> std::string {
            std::error_code ec;
            std::string dir = clipsDir();
            fs::create_directories(dir, ec);
            std::ostringstream oss;
            oss << "[";
            bool firstFolder = true;
            for (auto& entry : fs::directory_iterator(dir, ec)) {
                if (!entry.is_directory()) continue;
                if (entry.path().filename() == ".replay" || entry.path().filename() == ".trash") continue;
                if (!firstFolder) oss << ",";
                firstFolder = false;
                std::string folderName = entry.path().filename().string();
                oss << "{\"folder\":\"" << jsonEscapeSimple(folderName) << "\",\"clips\":[";
                bool firstClip = true;
                for (auto& f : fs::directory_iterator(entry.path(), ec)) {
                    if (!f.is_regular_file() || !isClipVideoFile(f.path())) continue;
                    if (!firstClip) oss << ",";
                    firstClip = false;
                    std::string fname = f.path().filename().string();
                    std::string full = f.path().string();
                    // check for thumbnail file next to clip: <stem>.thumb.jpg
                    fs::path thumb = f.path().parent_path() / (f.path().stem().string() + std::string(".thumb.jpg"));
                    std::error_code sizeError, timeError;
                    const auto clipSize = fs::file_size(f.path(), sizeError);
                    const auto fileTime = fs::last_write_time(f.path(), timeError);
                    std::int64_t modifiedAt = 0;
                    if (!timeError) {
                        const auto systemTime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                            fileTime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
                        modifiedAt = std::chrono::duration_cast<std::chrono::milliseconds>(systemTime.time_since_epoch()).count();
                    }
                    oss << "{\"name\":\"" << jsonEscapeSimple(fname) << "\",\"filename\":\"" << jsonEscapeSimple(full)
                        << "\",\"size\":" << (sizeError ? 0 : clipSize) << ",\"modifiedAt\":" << modifiedAt;
                    if (fs::exists(thumb)) {
                        std::string turl = toFileUrl(thumb);
                        oss << ",\"thumbnail\":\"" << jsonEscapeSimple(turl) << "\"";
                    }
                    oss << "}";
                }
                oss << "]}";
            }
            oss << "]";
            return oss.str();
        });

        w.bind("nativeOpenClipsFolder", [&clipsDir](const std::string& /*req*/) -> std::string {
            std::error_code ec;
            fs::create_directories(clipsDir(), ec);
            openExternalUrl(clipsDir());
            return "true";
        });

        w.bind("nativeGetClipManagerStatus", [](const std::string&) -> std::string {
#ifdef _WIN32
            bool processScanAvailable = false;
            const bool running = isClipManagerRunning(processScanAvailable);
            if (!processScanAvailable) {
                return nlohmann::json({
                    {"success", false}, {"error", "Windows could not check running applications."}
                }).dump();
            }
            const fs::path executable = findClipManagerExecutable();
            return nlohmann::json({
                {"success", true}, {"installed", !executable.empty()}, {"running", running}
            }).dump();
#else
            return nlohmann::json({
                {"success", false}, {"error", "Clip Manager status is only available on Windows."}
            }).dump();
#endif
        });

        w.bind("nativeLaunchClipManager", [](const std::string&) -> std::string {
#ifdef _WIN32
            const fs::path executable = findClipManagerExecutable();
            if (executable.empty()) {
                return nlohmann::json({
                    {"success", false}, {"error", "Y4hrware Clip is not installed next to this app."}
                }).dump();
            }
            const HINSTANCE launched = ShellExecuteW(
                nullptr, L"open", executable.c_str(), nullptr,
                executable.parent_path().c_str(), SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(launched) <= 32) {
                return nlohmann::json({
                    {"success", false}, {"error", "Windows could not open Y4hrware Clip."}
                }).dump();
            }
            return "{\"success\":true}";
#else
            return nlohmann::json({
                {"success", false}, {"error", "Launching Clip Manager is only available on Windows."}
            }).dump();
#endif
        });

        w.bind("nativeGetClipStorageStatus", [&clipsDir](const std::string&) -> std::string {
            std::uintmax_t used = 0;
            std::error_code ec;
            const fs::path root(clipsDir());
            if (fs::exists(root, ec)) {
                for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
                    if (ec) { ec.clear(); continue; }
                    if (entry.is_regular_file(ec) && isClipVideoFile(entry.path())) {
                        const auto size = entry.file_size(ec);
                        if (!ec) used += size;
                        ec.clear();
                    }
                }
            }
            const auto disk = fs::space(root, ec);
            return nlohmann::json({
                {"used", used}, {"free", ec ? 0 : disk.available},
                {"capacity", ec ? 0 : disk.capacity}, {"path", root.string()}
            }).dump();
        });

        w.bind("nativeStartClipShare", [clipShareJobs, clipShareJobsMutex, clipShareSequence, &clipsDir](const std::string& req) -> std::string {
#ifdef _WIN32
            std::string path, cloudName, apiKey, publicId, timestamp, signature;
            const std::string inner = stripArrayWrapper(req);
            jsonExtractString(inner, "path", path);
            jsonExtractString(inner, "cloudName", cloudName);
            jsonExtractString(inner, "apiKey", apiKey);
            jsonExtractString(inner, "publicId", publicId);
            jsonExtractString(inner, "timestamp", timestamp);
            jsonExtractString(inner, "signature", signature);
            if (path.empty() || cloudName.empty() || apiKey.empty() || publicId.empty() ||
                timestamp.empty() || signature.empty()) {
                return R"({"success":false,"error":"Missing secure upload parameters."})";
            }
            std::error_code ec;
            const fs::path source = fs::weakly_canonical(fs::path(path), ec);
            const fs::path root = fs::weakly_canonical(fs::path(clipsDir()), ec);
            if (ec || !fs::is_regular_file(source) || !isClipVideoFile(source)) {
                return R"({"success":false,"error":"Clip file not found."})";
            }
            auto rootIt = root.begin();
            auto sourceIt = source.begin();
            for (; rootIt != root.end() && sourceIt != source.end() && *rootIt == *sourceIt; ++rootIt, ++sourceIt) {}
            if (rootIt != root.end()) {
                return R"({"success":false,"error":"Only files inside Clip Manager can be shared."})";
            }
            const auto size = fs::file_size(source, ec);
            if (ec || size == 0 || size > 100ULL * 1024ULL * 1024ULL) {
                return R"({"success":false,"error":"Clip must be smaller than 100 MB."})";
            }
            const std::string jobId = std::to_string(++(*clipShareSequence));
            auto job = std::make_shared<ClipShareJob>();
            {
                std::lock_guard<std::mutex> lock(*clipShareJobsMutex);
                (*clipShareJobs)[jobId] = job;
            }
            std::thread([job, source, cloudName, apiKey, publicId, timestamp, signature]() {
                const bool ok = uploadClipToCloudinary(
                    source, cloudName, apiKey, publicId, timestamp, signature, job);
                job->failed = !ok;
                job->finished = true;
            }).detach();
            return std::string(R"({"success":true,"jobId":")") + jsonEscapeSimple(jobId) + R"("})";
#else
            return R"({"success":false,"error":"Clip sharing is only available on Windows."})";
#endif
        });

        w.bind("nativeClipShareStatus", [clipShareJobs, clipShareJobsMutex](const std::string& req) -> std::string {
            std::string jobId;
            jsonExtractString(stripArrayWrapper(req), "jobId", jobId);
            std::shared_ptr<ClipShareJob> job;
            {
                std::lock_guard<std::mutex> lock(*clipShareJobsMutex);
                const auto found = clipShareJobs->find(jobId);
                if (found == clipShareJobs->end()) return R"({"success":false,"error":"Upload job not found."})";
                job = found->second;
            }
            std::string message, url;
            {
                std::lock_guard<std::mutex> lock(job->resultMutex);
                message = job->message;
                url = job->url;
            }
            std::ostringstream response;
            response << R"({"success":true,"finished":)" << (job->finished ? "true" : "false")
                     << R"(,"failed":)" << (job->failed ? "true" : "false")
                     << R"(,"progress":)" << job->progress.load()
                     << R"(,"message":")" << jsonEscapeSimple(message)
                     << R"(","url":")" << jsonEscapeSimple(url) << R"("})";
            if (job->finished) {
                std::lock_guard<std::mutex> lock(*clipShareJobsMutex);
                clipShareJobs->erase(jobId);
            }
            return response.str();
        });

        w.bind("nativeImportClip", [&clipsDir](const std::string& req) -> std::string {
            // Accept either a single string arg (source path) or an object { path: "C:/..", destFolder: "Name" }
            std::string inner = stripArrayWrapper(req);
            std::string src;
            std::string destFolderName;
            // try object keys
            jsonExtractString(inner, "path", src);
            jsonExtractString(inner, "destFolder", destFolderName);
            // fallback: maybe caller passed a plain string
            if (src.empty() && inner.size() >= 2 && inner.front() == '"' && inner.back() == '"') src = inner.substr(1, inner.size()-2);
            if (src.empty()) return "{\"success\":false,\"error\":\"missing source\"}";
            std::error_code ec;
            fs::path p(src);
            fs::create_directories(clipsDir(), ec);
            try {
                if (fs::is_directory(p)) {
                    // if caller provided destFolderName use it, otherwise use sanitized dropped folder name
                    std::string folderName = destFolderName.empty() ? sanitizeFilename(p.filename().string()) : sanitizeFilename(destFolderName);
                    fs::path destFolder = fs::path(clipsDir()) / folderName;
                    fs::create_directories(destFolder, ec);
                    for (auto& child : fs::directory_iterator(p, ec)) {
                        if (!child.is_regular_file() || !isClipVideoFile(child.path())) continue;
                        fs::path dest = destFolder / child.path().filename();
                        fs::copy_file(child.path(), dest, fs::copy_options::skip_existing, ec);
                        // try generate thumbnail alongside copied file
                        try {
                            fs::path thumb = dest.parent_path() / (dest.stem().string() + std::string(".thumb.jpg"));
                            generateThumbnailIfVideo(dest, thumb);
                        } catch(...) {}
                    }
                    return "{\"success\":true}";
                } else if (fs::is_regular_file(p)) {
                    if (!isClipVideoFile(p)) return "{\"success\":false,\"error\":\"unsupported video format\"}";
                    std::string folderName = destFolderName.empty() ? "Imported" : sanitizeFilename(destFolderName);
                    fs::path destFolder = fs::path(clipsDir()) / folderName;
                    fs::create_directories(destFolder, ec);
                    fs::path dest = destFolder / p.filename();
                    fs::copy_file(p, dest, fs::copy_options::skip_existing, ec);
                    // generate thumbnail next to file
                    try {
                        fs::path thumb = dest.parent_path() / (dest.stem().string() + std::string(".thumb.jpg"));
                        generateThumbnailIfVideo(dest, thumb);
                    } catch(...) {}
                    return "{\"success\":true}";
                } else {
                    return "{\"success\":false,\"error\":\"not a file or directory\"}";
                }
            } catch (const std::exception& e) {
                std::ostringstream err; err << "{\"success\":false,\"error\":\"" << jsonEscapeSimple(e.what()) << "\"}";
                return err.str();
            }
        });

        w.bind("nativeCreateClipFolder", [&clipsDir](const std::string& req) -> std::string {
            std::string inner = stripArrayWrapper(req);
            std::string name;
            if (!jsonExtractString(inner, "name", name)) {
                if (inner.size() >= 2 && inner.front() == '"' && inner.back() == '"') name = inner.substr(1, inner.size()-2);
            }
            if (name.empty()) return "{\"success\":false,\"error\":\"missing name\"}";
            std::error_code ec;
            fs::path dest = fs::path(clipsDir()) / sanitizeFilename(name);
            fs::create_directories(dest, ec);
            return ec ? "{\"success\":false}" : "{\"success\":true}";
        });

        // Import a clip uploaded from the WebView as base64. Accepts { name: "clip.mp4", data: "<base64>", destFolder: "Name" }
        w.bind("nativeImportClipFromBase64", [&clipsDir](const std::string& req) -> std::string {
            std::string inner = stripArrayWrapper(req);
            std::string name;
            std::string data;
            std::string destFolderName;
            jsonExtractString(inner, "name", name);
            jsonExtractString(inner, "data", data);
            jsonExtractString(inner, "destFolder", destFolderName);
            if (name.empty() || data.empty()) return "{\"success\":false,\"error\":\"missing name or data\"}";
            if (data.size() > 140ULL * 1024ULL * 1024ULL) return "{\"success\":false,\"error\":\"clip is too large\"}";
            try {
                std::string folderName = destFolderName.empty() ? std::string("Imported") : sanitizeFilename(destFolderName);
                fs::path destDir = fs::path(clipsDir()) / folderName;
                std::error_code ec;
                fs::create_directories(destDir, ec);
                // decode base64
                static const std::string b64_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                auto is_base64 = [](unsigned char c){ return (isalnum(c) || (c == '+') || (c == '/')); };
                std::string in = data;
                std::vector<unsigned char> out;
                std::vector<int> T(256, -1);
                for (int i = 0; i < 64; i++) T[(unsigned char)b64_chars[i]] = i;
                int val=0, valb=-8;
                for (unsigned char c : in) {
                    if (T[c] == -1) break;
                    val = (val<<6) + T[c];
                    valb += 6;
                    if (valb>=0) {
                        out.push_back((unsigned char)((val>>valb)&0xFF));
                        valb-=8;
                    }
                }
                const fs::path requestedName(sanitizeFilename(fs::path(name).filename().string()));
                if (!isClipVideoFile(requestedName)) return "{\"success\":false,\"error\":\"unsupported video format\"}";
                fs::path destFile = destDir / requestedName;
                if (out.empty() || out.size() > 100ULL * 1024ULL * 1024ULL)
                    return "{\"success\":false,\"error\":\"invalid clip data\"}";
                if (fs::exists(destFile)) return "{\"success\":false,\"error\":\"a clip with this name already exists\"}";
                std::ofstream outFile(destFile, std::ios::binary | std::ios::trunc);
                if (!outFile) return "{\"success\":false,\"error\":\"unable to create clip file\"}";
                outFile.write(reinterpret_cast<const char*>(out.data()), out.size());
                outFile.close();
                if (!outFile.good()) {
                    fs::remove(destFile, ec);
                    return "{\"success\":false,\"error\":\"unable to save clip file\"}";
                }
                // attempt thumbnail
                try {
                    fs::path thumb = destFile.parent_path() / (destFile.stem().string() + std::string(".thumb.jpg"));
                    generateThumbnailIfVideo(destFile, thumb);
                } catch(...) {}
                return "{\"success\":true}";
            } catch (const std::exception& e) {
                return std::string("{\"success\":false,\"error\":\"") + jsonEscapeSimple(e.what()) + "\"}";
            }
        });

        // Rename a clip file. Accepts { path: "C:/.../clip.mp4", name: "New name" } or a single argument object.
        w.bind("nativeRenameClip", [&clipsDir](const std::string& req) -> std::string {
            std::string inner = stripArrayWrapper(req);
            std::string path;
            std::string name;
            // Try object with keys
            jsonExtractString(inner, "path", path);
            jsonExtractString(inner, "name", name);
            // If path not found, maybe the caller passed a plain string
            if (path.empty() && inner.size() >= 2 && inner.front() == '"' && inner.back() == '"') path = inner.substr(1, inner.size()-2);
            if (path.empty() || name.empty()) return "{\"success\":false,\"error\":\"missing path or name\"}";
            try {
                fs::path src(path);
                if (!isClipPathInsideRoot(src, fs::path(clipsDir())) || !fs::is_regular_file(src) || !isClipVideoFile(src))
                    return "{\"success\":false,\"error\":\"source not found\"}";
                std::string safeName = sanitizeFilename(name);
                fs::path requestedName(safeName);
                // A clip title may contain dots. Only strip an extension when it is
                // the clip's actual video extension, then always preserve that extension.
                std::string title = safeName;
                if (!requestedName.extension().empty()) {
                    std::string requestedExt = requestedName.extension().string();
                    std::string sourceExt = src.extension().string();
                    std::transform(requestedExt.begin(), requestedExt.end(), requestedExt.begin(), ::tolower);
                    std::transform(sourceExt.begin(), sourceExt.end(), sourceExt.begin(), ::tolower);
                    if (requestedExt == sourceExt) title = requestedName.stem().string();
                }
                fs::path dest = src.parent_path() / (title + src.extension().string());
                if (dest == src) return "{\"success\":true,\"path\":\"" + jsonEscapeSimple(dest.string()) + "\",\"name\":\"" + jsonEscapeSimple(dest.filename().string()) + "\"}";
                if (fs::exists(dest)) return "{\"success\":false,\"error\":\"a clip with this name already exists\"}";
                fs::path oldThumb = src.parent_path() / (src.stem().string() + std::string(".thumb.jpg"));
                fs::path newThumb = dest.parent_path() / (dest.stem().string() + std::string(".thumb.jpg"));
                std::error_code ec;
                fs::rename(src, dest, ec);
                if (ec) return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(ec.message()) + "\"}";
                if (fs::exists(oldThumb)) {
                    std::error_code thumbError;
                    fs::rename(oldThumb, newThumb, thumbError);
                }
                return "{\"success\":true,\"path\":\"" + jsonEscapeSimple(dest.string()) + "\",\"name\":\"" + jsonEscapeSimple(dest.filename().string()) + "\"}";
            } catch (const std::exception& e) {
                return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(e.what()) + "\"}";
            }
        });

        // Delete a clip file. Accepts string path or { path: "..." }. Moves file to a .trash folder for recoverability.
        w.bind("nativeDeleteClip", [&clipsDir](const std::string& req) -> std::string {
            std::string inner = stripArrayWrapper(req);
            std::string path;
            jsonExtractString(inner, "path", path);
            if (path.empty() && inner.size() >= 2 && inner.front() == '"' && inner.back() == '"') path = inner.substr(1, inner.size()-2);
            if (path.empty()) return "{\"success\":false,\"error\":\"missing path\"}";
            try {
                fs::path src(path);
                if (!isClipPathInsideRoot(src, fs::path(clipsDir())) || !fs::is_regular_file(src) || !isClipVideoFile(src))
                    return "{\"success\":false,\"error\":\"source not found\"}";
                std::error_code ec;
                fs::path trash = fs::path(clipsDir()) / ".trash";
                fs::create_directories(trash, ec);
                fs::path dest = trash / src.filename();
                // If dest exists, append a timestamp
                if (fs::exists(dest)) {
                    auto now = std::chrono::system_clock::now();
                    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
                    dest = trash / (src.stem().string() + "_" + std::to_string(ms) + src.extension().string());
                }
                fs::rename(src, dest, ec);
                if (ec) return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(ec.message()) + "\"}";
                return "{\"success\":true}";
            } catch (const std::exception& e) {
                return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(e.what()) + "\"}";
            }
        });

        // Move a clip file into a different clip folder. Accepts { path: "C:/.../clip.mp4", destFolder: "FolderName" }.
        w.bind("nativeMoveClip", [&clipsDir](const std::string& req) -> std::string {
            std::string inner = stripArrayWrapper(req);
            std::string path;
            std::string destFolderName;
            jsonExtractString(inner, "path", path);
            jsonExtractString(inner, "destFolder", destFolderName);
            if (path.empty() || destFolderName.empty()) return "{\"success\":false,\"error\":\"missing path or destFolder\"}";
            try {
                fs::path src(path);
                if (!isClipPathInsideRoot(src, fs::path(clipsDir())) || !fs::is_regular_file(src) || !isClipVideoFile(src))
                    return "{\"success\":false,\"error\":\"source not found\"}";
                std::string safeFolder = sanitizeFilename(destFolderName);
                fs::path destDir = fs::path(clipsDir()) / safeFolder;
                std::error_code ec;
                fs::create_directories(destDir, ec);
                fs::path dest = destDir / src.filename();
                // Attempt rename (fast move); if it fails (different volumes), fallback to copy + remove
                fs::rename(src, dest, ec);
                if (ec) {
                    // fallback
                    fs::copy_file(src, dest, fs::copy_options::skip_existing, ec);
                    if (ec) return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(ec.message()) + "\"}";
                    fs::remove(src, ec);
                    if (ec) return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(ec.message()) + "\"}";
                }
                return "{\"success\":true}";
            } catch (const std::exception& e) {
                return "{\"success\":false,\"error\":\"" + jsonEscapeSimple(e.what()) + "\"}";
            }
        });

        // Lag Switch Hotkey Binder
        w.bind("nativeSetLagHotkey", [](const std::string& req) -> std::string {
            try {
                size_t start = req.find_first_of("0123456789");
                if (start != std::string::npos) {
                    g_lagHotkey = std::stoi(req.substr(start));
                }
            } catch (...) {}
            return "true";
        });

        w.bind(Y4H_OBF("nativeSetMacroSystemEnabled"), [](const std::string& req) -> std::string {
            if (!hasNativeLicense()) return "false";
            try {
                std::string inner = extractSingleStringArg(req);
                g_macroSystemEnabled = (inner == "true" || inner == "1");
            } catch (...) {}
            return "true";
        });

        w.bind("nativeSetMacroOverlayEnabled", [](const std::string& req) -> std::string {
            try {
                std::string inner = extractSingleStringArg(req);
                bool enabled = (inner == "true" || inner == "1");
                g_macroOverlayVisible.store(enabled);
                const Settings settings = updateCurrentSettings([&](Settings& current) {
                    current.macroOverlayEnabled = enabled;
                    current.macroOverlayX = g_macroOverlayX.load();
                    current.macroOverlayY = g_macroOverlayY.load();
                });
                saveSettings(g_settingsPath, settings);
                updateMacroOverlayWindow();
            } catch (...) {}
            return "true";
        });

        w.bind("nativeSetMacroOverlayPosition", [](const std::string& req) -> std::string {
            try {
                std::string inner = extractSingleStringArg(req);
                auto pos = inner.find(',');
                if (pos != std::string::npos) {
                    int x = std::max(0, std::stoi(inner.substr(0, pos)));
                    int y = std::max(0, std::stoi(inner.substr(pos + 1)));
                    g_macroOverlayX.store(x);
                    g_macroOverlayY.store(y);
                    const Settings settings = updateCurrentSettings([&](Settings& current) {
                        current.macroOverlayX = x;
                        current.macroOverlayY = y;
                    });
                    saveSettings(g_settingsPath, settings);
                    updateMacroOverlayWindow();
                }
            } catch (...) {}
            return "true";
        });

        w.bind("nativeGetMacroOverlayPosition", [](const std::string& /*req*/) -> std::string {
            std::ostringstream oss;
            oss << g_macroOverlayX.load() << "," << g_macroOverlayY.load();
            return oss.str();
        });

        w.bind("nativePlayMacroSystemToggleSound", [](const std::string& req) -> std::string {
            try {
                std::string inner = extractSingleStringArg(req);
                bool enabled = (inner == "true" || inner == "1");
                int firstFreq = enabled ? 1400 : 700;
                int secondFreq = enabled ? 900 : 450;
                std::thread([firstFreq, secondFreq]() {
                    Beep(firstFreq, 110);
                    Beep(secondFreq, 120);
                }).detach();
            } catch (...) {}
            return "true";
        });

        w.bind("nativeSetMacroSystemHotkey", [](const std::string& req) -> std::string {
            try {
                std::string inner = extractSingleStringArg(req);
                size_t start = inner.find_first_of("0123456789");
                if (start != std::string::npos) {
                    g_macroSystemHotkey = std::stoi(inner.substr(start));
                }
            } catch (...) {}
            return "true";
        });

        // Initialize hotkeys from settings (use resolved global settings path)
        const Settings& s = g_current;
        g_lagHotkey = s.lagHotkey;
        g_macroSystemEnabled = s.macroSystemEnabled;
        g_macroSystemHotkey = s.macroSystemHotkey;
        g_macroSystemHotkeyEnabled = s.macroSystemHotkeyEnabled;
        if (appProfileHasModule("macro")) {
            g_macroOverlayVisible.store(s.macroOverlayEnabled);
            g_macroOverlayX.store(s.macroOverlayX);
            g_macroOverlayY.store(s.macroOverlayY);
            updateMacroOverlayWindow();
        }

        appendStartupLog("startup: before navigate embedded UI cache");
        w.navigate(toFileUrl(uiCachePath));
        appendStartupLog("startup: after navigate embedded UI cache");
        if (appProfileHasModule("fastflags"))
            deferredOffsetsThread = makeGuardedThread("deferred offset load", []() {
            autoLoadOffsets();
            appendStartupLog("startup: deferred offsets loaded");
        });
        // (no startup handler invocation)

        // The application owns its normal update path. The launcher remains
        // available for installation, module selection and forced repair.
#ifndef Y4H_DISABLE_AUTO_UPDATE
        selfUpdateThread = makeGuardedThread("application self-update", [&w]() {
            auto reportProgress = [&w](int percent, const std::string& detail) {
                w.dispatch([&w, percent, detail]() {
                    w.eval("if(typeof window.showAppUpdateProgress==='function')"
                           "window.showAppUpdateProgress(" + std::to_string(percent) + "," +
                           nlohmann::json(detail).dump() + ");");
                });
            };
            if (!downloadAndStartAppUpdate(reportProgress)) return;
            w.dispatch([&w]() {
                w.eval(
                    "if(typeof showToast==='function')"
                    "showToast('A Y4hrware update was downloaded. Restarting…','ok',5000);"
                );
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(900));
            w.dispatch([&w]() { w.terminate(); });
        });
#else
        appendStartupLog("startup: automatic application update disabled for test build");
#endif

        // Background thread for global hotkey polling
        if (appProfileHasModule("lagswitch"))
        {
        appendStartupLog("startup: before creating hotkeyThread");
        hotkeyThread = makeGuardedThread("lag hotkey worker", [&w]() {
            bool wasDown = false;
            std::string disabledModules;
            while (g_lagThreadRunning) {
            currentDisabledModulesSnapshot(disabledModules);
            if (!hasNativeLicense() || isModuleDisabled(disabledModules, "lagswitch")) {
                    wasDown = false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                int key = g_lagHotkey.load();
                const bool down = key != 0 && (GetAsyncKeyState(key) & 0x8000) != 0;
                if (down && !wasDown) {
                    w.dispatch([&w]() {
                        w.eval("if (typeof window.triggerLagFromNative === 'function') window.triggerLagFromNative();");
                    });
                }
                wasDown = down;
                std::this_thread::sleep_for(std::chrono::milliseconds(key != 0 ? 4 : 100));
            }
        });
        appendStartupLog("startup: hotkeyThread created");
        }
        if ((appProfileHasModule("macro") || appProfileHasModule("tech")) &&
            moduleProcessLockAvailable("macro-hotkeys"))
        macroSystemHotkeyThread = makeGuardedThread("macro system hotkey worker", [&w]() {
            bool wasDown = false;
            std::string disabledModules;
            while (g_lagThreadRunning) {
                currentDisabledModulesSnapshot(disabledModules);
                const bool automationDisabled =
                    (isModuleDisabled(disabledModules, "macros") && isModuleDisabled(disabledModules, "tech")) ||
                    isModuleDisabled(disabledModules, "macro") || isModuleDisabled(disabledModules, "macrotech");
                if (!hasNativeLicense() || automationDisabled) {
                    wasDown = false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                int key = g_macroSystemHotkeyEnabled.load() ? g_macroSystemHotkey.load() : 0;
                const bool down = key != 0 && (GetAsyncKeyState(key) & 0x8000) != 0;
                if (down && !wasDown) {
                    w.dispatch([&w]() {
                        w.eval("if (typeof window.toggleMacrosFromNative === 'function') window.toggleMacrosFromNative();");
                    });
                }
                wasDown = down;
                std::this_thread::sleep_for(std::chrono::milliseconds(key != 0 ? 4 : 100));
            }
        });
        appendStartupLog("startup: macroSystemHotkeyThread created");
        if (appProfileHasModule("clips"))
        replayHotkeyThread = makeGuardedThread("replay hotkey worker", [&w, clipRecorder]() {
            bool wasDown = false;
            while (g_lagThreadRunning) {
                const bool recording = clipRecorder->isRecording();
                const bool down = recording && (GetAsyncKeyState(g_replayHotkey.load()) & 0x8000) != 0;
                if (down && !wasDown) {
                    w.dispatch([&w]() {
                        w.eval("if (typeof window.triggerReplayClipFromNative === 'function') window.triggerReplayClipFromNative();");
                    });
                }
                wasDown = down;
                std::this_thread::sleep_for(std::chrono::milliseconds(recording ? 8 : 100));
            }
        });
#if !defined(Y4H_TEMPORARY_OFFLINE_MODE) && !defined(Y4H_LOCAL_NO_LICENSE_MODE)
        licenseHeartbeatThread = makeGuardedThread("license heartbeat worker", [&w]() {
            while (g_lagThreadRunning) {
                // Admin controls (kick, maintenance, announcements) need to
                // feel immediate. Keep this network wait lightweight while
                // checking frequently enough for a sub-2.5 second response.
                for (int tick = 0; tick < 4 && g_lagThreadRunning; ++tick)
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (!g_lagThreadRunning) break;

                license_state_lock::Guard sharedLicenseStateLock;
                std::string sessionToken;
                {
                    std::lock_guard<std::mutex> lock(g_licenseMutex);
                    if (!g_license.activated || g_license.sessionToken.empty()) continue;
                    sessionToken = g_license.sessionToken;
                }
                std::string refreshedToken;
                std::string heartbeatPayload;
                std::string verifiedRole;
                std::string heartbeatError;
                const DWORD status = sendLicenseHeartbeat(
                    sessionToken, refreshedToken, &heartbeatPayload, &verifiedRole, &heartbeatError);
                bool wasKicked = false;
                if (status == 403 && !heartbeatPayload.empty()) {
                    try {
                        const auto payload = nlohmann::json::parse(heartbeatPayload);
                        const auto kicked = payload.find("kicked");
                        wasKicked = kicked != payload.end() && kicked->is_boolean() && kicked->get<bool>();
                    } catch (const nlohmann::json::exception& error) {
                        logLicenseHeartbeatFailure(
                            std::string("Could not parse the revocation response: ") + error.what());
                    }
                }
                if (status >= 200 && status < 300 && !verifiedRole.empty()) {
                    const bool newlyAuthorized = !g_licenseAuthorized.exchange(true);
                    bool roleChanged = false;
                    {
                        std::lock_guard<std::mutex> lock(g_licenseMutex);
                        const std::string authoritativeRole =
                            verifiedRole == "owner" || verifiedRole == "crew" ? verifiedRole : "member";
                        if (g_license.role != authoritativeRole) {
                            g_license.role = authoritativeRole;
                            saveLicense(g_licensePath, g_license);
                            roleChanged = true;
                        }
                    }
                    if (newlyAuthorized || roleChanged) {
                                w.dispatch([]() {
                            loadMacroHotkeys();
                        });
                    }
                }
                if (status >= 200 && status < 300 && !heartbeatPayload.empty()) {
                    try {
                        const auto payload = nlohmann::json::parse(heartbeatPayload);
                        if (payload.is_object()) {
                            w.dispatch([&w, payload = payload.dump()]() {
                                w.eval("if(typeof window.handleServerHeartbeat==='function')window.handleServerHeartbeat(" + payload + ");");
                            });
                        }
                    } catch (const nlohmann::json::exception& error) {
                        logLicenseHeartbeatFailure(
                            std::string("Could not parse the heartbeat response: ") + error.what());
                    }
                }
                if (!refreshedToken.empty()) {
                    std::lock_guard<std::mutex> lock(g_licenseMutex);
                    g_license.sessionToken = refreshedToken;
                    if (!saveLicense(g_licensePath, g_license))
                        appendStartupLog("license heartbeat: refreshed session could not be saved");
                }
                const auto responseAction = license_heartbeat::classifyStatus(status, wasKicked);
                if (responseAction == license_heartbeat::ResponseAction::reauthenticate ||
                    responseAction == license_heartbeat::ResponseAction::terminate) {
                    {
                        std::lock_guard<std::mutex> lock(g_licenseMutex);
                        g_license = License{};
                        g_licenseAuthorized = false;
                        if (responseAction == license_heartbeat::ResponseAction::terminate &&
                            !saveLicense(g_licensePath, g_license)) {
                            appendStartupLog("license heartbeat: revoked session could not be cleared from disk");
                        }
                    }
                    const std::string loginMessage = status == 401
                        ? "Your Discord session expired or could not be verified. Please sign in again."
                        : "Your Y4hrware account is no longer authorized. Please sign in again.";
                    w.dispatch([&w, responseAction, loginMessage]() {
                        loadMacroHotkeys();
                        if (responseAction == license_heartbeat::ResponseAction::reauthenticate) {
                            w.eval("if(typeof window.handleLicenseSessionInvalidated==='function')"
                                   "window.handleLicenseSessionInvalidated(" +
                                   nlohmann::json(loginMessage).dump() + ");");
                        }
                    });
                    if (responseAction == license_heartbeat::ResponseAction::terminate) {
                        w.dispatch([&w]() {
#ifdef _WIN32
                            showMainWindowFromTray();
                            showLicenseRevokedNotification();
#endif
                            w.eval(
                                "if(typeof openReadOnlyModal==='function'){"
                                "openReadOnlyModal('License revoked',"
                                "'You were kicked by an administrator and your Y4hrware license has been revoked. The application will now close.');"
                                "}else if(typeof showToast==='function'){"
                                "showToast('You were kicked and your license has been revoked.','error',4500);"
                                "}"
                            );
                        });
                        std::this_thread::sleep_for(std::chrono::milliseconds(4500));
                        w.dispatch([&w]() { w.terminate(); });
                        break;
                    }
                    break;
                }
            }
        });
#endif
#ifdef _WIN32
        // Initialize macro hotkeys system
        if (appProfileHasModule("macro") || appProfileHasModule("tech")) {
            std::string macroEngineError;
            if (!ensureMacroHotkeysEngine(macroHotkeysThread, macroEngineError)) {
                appendStartupLog("startup: macro engine initialization failed: " + macroEngineError);
            } else {
                appendStartupLog("startup: macro engine initialization requested");
            }
        }
        if (appProfileHasModule("multi-instance") &&
            moduleProcessLockAvailable("multi-instance"))
            multiInstanceThread = makeGuardedThread("multi-instance worker", multiInstanceThreadFunc);
#endif
#if defined(Y4H_APP_PROFILE_STANDALONE) || defined(Y4H_APP_PROFILE_FULL)
        std::vector<std::string> activeWorkers;
        auto recordWorker = [&activeWorkers](const char* name, const std::thread& worker) {
            if (worker.joinable()) activeWorkers.emplace_back(name);
        };
        recordWorker("deferred-offsets", deferredOffsetsThread);
        recordWorker("self-update", selfUpdateThread);
        recordWorker("lag-hotkey", hotkeyThread);
        recordWorker("macro-system-hotkey", macroSystemHotkeyThread);
        recordWorker("clip-replay-hotkey", replayHotkeyThread);
        recordWorker("license-heartbeat", licenseHeartbeatThread);
        recordWorker("macro-hotkeys", macroHotkeysThread);
        recordWorker("multi-instance", multiInstanceThread);
        recordWorker("discord-rpc", discordRpcWorker);
        std::string activeWorkerList;
        for (const auto& worker : activeWorkers) {
            if (!activeWorkerList.empty()) activeWorkerList += ',';
            activeWorkerList += worker;
        }
        std::string activeModuleLocks;
        for (const auto& lock : g_moduleProcessLocks) {
            if (!activeModuleLocks.empty()) activeModuleLocks += ',';
            activeModuleLocks += lock->module;
        }
        std::string blockedModules;
        for (const auto& [module, reason] : g_moduleLockConflicts) {
            if (!blockedModules.empty()) blockedModules += ';';
            blockedModules += module + ": " + reason;
        }
#ifdef Y4H_APP_PROFILE_STANDALONE
        const std::string profileId = y4h_current_app_profile::id;
        const std::string profileModules = y4h_current_app_profile::enabledModules;
#else
        const std::string profileId = y4h_app_profile_full::id;
        const std::string profileModules = y4h_app_profile_full::enabledModules;
#endif
        appendStartupLog(std::string("profile self-check: id=") + profileId +
            " modules=" + profileModules +
            " activeWorkers=" + (activeWorkerList.empty() ? "none" : activeWorkerList) +
            " activeModuleLocks=" + (activeModuleLocks.empty() ? "none" : activeModuleLocks) +
            " blockedModules=" + (blockedModules.empty() ? "none" : blockedModules));
#endif

#ifdef _WIN32
        if (showMainWindowAfterInitialization) {
            if (auto hwndResult = w.window(); hwndResult.ok()) {
                HWND hwnd = static_cast<HWND>(hwndResult.value());
                ShowWindow(hwnd, SW_SHOWNORMAL);
                UpdateWindow(hwnd);
                std::string backdropError;
                if (!applyLiveDesktopBackdrop(hwnd, backdropError)) {
                    appendStartupLog("startup: live desktop backdrop setup after showing main window unavailable: " +
                        backdropError);
                }
                const HRESULT backdropFlushResult = DwmFlush();
                if (FAILED(backdropFlushResult)) {
                    appendStartupLog("startup: DWM could not flush after showing the main window (HRESULT " +
                        std::to_string(static_cast<unsigned long>(backdropFlushResult)) + ").");
                }
            }
        }
#endif
        w.run();
        workerShutdown.run();
        g_primaryWebviewInstance = nullptr;
#ifdef _WIN32
        uninstallMacroKeyboardHook();
        if (g_musicOverlayWindow) {
            KillTimer(g_musicOverlayWindow, 2);
            KillTimer(g_musicOverlayWindow, 3);
        }
        g_musicOverlayReady.store(false);
        g_musicOverlayWebview.reset();
        if (g_musicOverlayWindow && IsWindow(g_musicOverlayWindow))
            DestroyWindow(g_musicOverlayWindow);
        g_musicOverlayWindow = nullptr;
        if (g_musicLyricsOverlayWindow) {
            KillTimer(g_musicLyricsOverlayWindow, 4);
            KillTimer(g_musicLyricsOverlayWindow, 5);
        }
        g_musicLyricsOverlayReady.store(false);
        g_musicLyricsOverlayWebview.reset();
        if (g_musicLyricsOverlayWindow && IsWindow(g_musicLyricsOverlayWindow))
            DestroyWindow(g_musicLyricsOverlayWindow);
        g_musicLyricsOverlayWindow = nullptr;
        if (g_musicLyricsCloseHitWindow && IsWindow(g_musicLyricsCloseHitWindow))
            DestroyWindow(g_musicLyricsCloseHitWindow);
        g_musicLyricsCloseHitWindow = nullptr;
        if (g_macroOverlayWindow) {
            KillTimer(g_macroOverlayWindow, 2);
            KillTimer(g_macroOverlayWindow, 3);
        }
        g_macroOverlayReady.store(false);
        g_macroOverlayWebview.reset();
        if (g_macroOverlayWindow && IsWindow(g_macroOverlayWindow))
            DestroyWindow(g_macroOverlayWindow);
        g_macroOverlayWindow = nullptr;
        removeTrayIcon();
#endif
        {
            std::error_code removeError;
            fs::remove(uiCachePath, removeError);
        }
        
    } catch (const webview::exception& e) {
        appendStartupLog(std::string("caught webview::exception: ") + e.what());
        std::cerr << "Fatal webview error: " << e.what() << std::endl;
#ifdef _WIN32
        MessageBoxA(nullptr, e.what(), "Y4hrware could not start", MB_OK | MB_ICONERROR);
#endif
        return 1;
    } catch (const std::exception& e) {
        appendStartupLog(std::string("caught std::exception: ") + e.what());
        std::cerr << "Fatal error: " << e.what() << std::endl;
#ifdef _WIN32
        MessageBoxA(nullptr, e.what(), "Y4hrware could not start", MB_OK | MB_ICONERROR);
#endif
        return 2;
    } catch (...) {
        appendStartupLog("caught unknown exception at top-level");
        std::cerr << "Fatal unknown error" << std::endl;
#ifdef _WIN32
        MessageBoxA(nullptr, "An unexpected error prevented Y4hrware from starting.",
                    "Y4hrware could not start", MB_OK | MB_ICONERROR);
#endif
        return 3;
    }

    return 0;
}
