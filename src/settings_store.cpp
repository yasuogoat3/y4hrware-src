#include "settings_store.hpp"
#include <fstream>
#include <sstream>
#include <cctype>
#include <algorithm>
#include <cctype>
#include <atomic>
#include <filesystem>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <nlohmann/json.hpp>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

// ---------- tiny string escape/unescape (just enough for our flat schema) ----------
static std::string jsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            default:   out += c;      break;
        }
    }
    return out;
}

static std::string jsonUnescape(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\\' && i + 1 < in.size()) {
            char next = in[i + 1];
            if (next == 'n') { out += '\n'; i++; continue; }
            if (next == 'r') { out += '\r'; i++; continue; }
            if (next == '"') { out += '"';  i++; continue; }
            if (next == '\\'){ out += '\\'; i++; continue; }
        }
        out += in[i];
    }
    return out;
}

// Finds "key": "value" (string) and extracts the raw (still-escaped) value.
static bool extractStringField(const std::string& json, const std::string& key, std::string& outRaw) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return false;
    pos = json.find('"', pos);
    if (pos == std::string::npos) return false;
    size_t start = pos + 1;
    size_t end = start;
    while (end < json.size()) {
        if (json[end] == '\\') { end += 2; continue; }
        if (json[end] == '"') break;
        end++;
    }
    if (end >= json.size()) return false;
    outRaw = json.substr(start, end - start);
    return true;
}

// Finds "key": true|false
static bool extractBoolField(const std::string& json, const std::string& key, bool& outVal) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return false;
    size_t truePos = json.find("true", pos);
    size_t falsePos = json.find("false", pos);
    size_t commaPos = json.find(',', pos);
    size_t bracePos = json.find('}', pos);
    size_t stop = std::min(commaPos == std::string::npos ? json.size() : commaPos,
                            bracePos == std::string::npos ? json.size() : bracePos);
    if (truePos != std::string::npos && truePos < stop) { outVal = true; return true; }
    if (falsePos != std::string::npos && falsePos < stop) { outVal = false; return true; }
    return false;
}

bool extractIntField(const std::string& json, const std::string& key, int& out) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return false;
    pos++;
    try { out = std::stoi(json.substr(pos)); return true; }
    catch (...) { return false; }
}

bool extractDoubleField(const std::string& json, const std::string& key, double& out) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return false;
    pos++;
    try { out = std::stod(json.substr(pos)); return true; }
    catch (...) { return false; }
}

std::string serializeSettings(const Settings& s) {
    nlohmann::json j;
    j["backgroundImage"] = s.backgroundImage;
    j["autoStart"] = s.autoStart;
    j["autoInject"] = s.autoInject;
    j["alternateRenderTextureTotalBudgetCount"] = s.alternateRenderTextureTotalBudgetCount;
    j["multiInstance"] = s.multiInstance;
    j["robloxProtocolHandlerEnabled"] = s.robloxProtocolHandlerEnabled;
    j["robloxProtocolHandlerConfigured"] = s.robloxProtocolHandlerConfigured;
    j["autoCleanRobloxCache"] = s.autoCleanRobloxCache;
    j["robloxWindowTitle"] = s.robloxWindowTitle;
    j["robloxWindowIconPath"] = s.robloxWindowIconPath;
    j["robloxAutoLaunchPrograms"] =
        nlohmann::json::parse(s.robloxAutoLaunchProgramsJson.empty() ? "[]" : s.robloxAutoLaunchProgramsJson);
    j["macroSystemEnabled"] = s.macroSystemEnabled;
    j["macroSystemHotkey"] = s.macroSystemHotkey;
    j["macroSystemHotkeyName"] = s.macroSystemHotkeyName;
    j["macroSystemHotkeyEnabled"] = s.macroSystemHotkeyEnabled;
    j["macroOverlayEnabled"] = s.macroOverlayEnabled;
    j["macroMergeRepeatedSendKeys"] = s.macroMergeRepeatedSendKeys;
    j["macroOverlayX"] = s.macroOverlayX;
    j["macroOverlayY"] = s.macroOverlayY;
    j["lagEnabled"] = s.lagEnabled;
    j["lagFps"] = s.lagFps;
    j["lagDuration"] = s.lagDuration;
    j["lagHotkey"] = s.lagHotkey;
    j["lagHotkeyName"] = s.lagHotkeyName;
    j["lagCount"] = s.lagCount;
    j["savedFlags"] = nlohmann::json::parse(s.savedFlagsJson.empty() ? "{}" : s.savedFlagsJson);
    j["savedFlagsRevision"] = s.savedFlagsRevision;
    j["keyboardLayout"] = s.keyboardLayout;
    j["ownerMacroOverridesJson"] = nlohmann::json::parse(s.ownerMacroOverridesJson.empty() ? "{}" : s.ownerMacroOverridesJson);
    j["ownerMacroCommandsJson"] = nlohmann::json::parse(s.ownerMacroCommandsJson.empty() ? "{}" : s.ownerMacroCommandsJson);
    j["uiAccentColor"] = s.uiAccentColor;
    j["uiBackgroundColor"] = s.uiBackgroundColor;
    j["uiSurfaceColor"] = s.uiSurfaceColor;
    j["uiTextColor"] = s.uiTextColor;
    j["uiSurfaceOpacity"] = s.uiSurfaceOpacity;
    j["uiBlurStrength"] = s.uiBlurStrength;
    j["uiCornerRadius"] = s.uiCornerRadius;
    j["sidebarExpandable"] = s.sidebarExpandable;
    j["sidebarExpanded"] = s.sidebarExpanded;
    j["sidebarPosition"] = s.sidebarPosition;
    j["sidebarExpandedSize"] = s.sidebarExpandedSize;
    j["tabOrder"] = s.tabOrder;
    j["disabledModules"] = s.disabledModules;
    j["compactUi"] = s.compactUi;
    j["reduceMotion"] = s.reduceMotion;
    j["uiGlassBlurEnabled"] = s.uiGlassBlurEnabled;
    j["uiDensity"] = s.uiDensity;
    j["overlayDensity"] = s.overlayDensity;
    j["overlayCaptureProtection"] = s.overlayCaptureProtection;
    j["overlayLiquidGlass"] = s.overlayLiquidGlass;
    j["musicOverlayX"] = s.musicOverlayX;
    j["musicOverlayY"] = s.musicOverlayY;
    j["musicLyricsOverlayX"] = s.musicLyricsOverlayX;
    j["musicLyricsOverlayY"] = s.musicLyricsOverlayY;
    j["highContrast"] = s.highContrast;
    j["reduceTransparency"] = s.reduceTransparency;
    j["clipAutoRecord"] = s.clipAutoRecord;
    j["clipAutoClipOnKill"] = s.clipAutoClipOnKill;
    j["clipHoverPreview"] = s.clipHoverPreview;
    j["clipCompactGrid"] = s.clipCompactGrid;
    j["clipSortOrder"] = s.clipSortOrder;
    j["clipIncludeCursor"] = s.clipIncludeCursor;
    j["clipAudioCapture"] = s.clipAudioCapture;
    j["clipCompatibilityMode"] = s.clipCompatibilityMode;
    j["clipDebugFrameDump"] = s.clipDebugFrameDump;
    j["clipEnhancement"] = s.clipEnhancement;
    j["clipCaptureMode"] = s.clipCaptureMode;
    j["clipTargetGame"] = s.clipTargetGame;
    j["clipSeconds"] = s.clipSeconds;
    j["clipFps"] = s.clipFps;
    j["clipHeight"] = s.clipHeight;
    j["clipHotkey"] = s.clipHotkey;
    j["clipHotkeyLabel"] = s.clipHotkeyLabel;
    return j.dump(2);
}

Settings parseSettings(const std::string& json) {
    Settings s; // defaults
    std::string raw;
    if (extractStringField(json, "backgroundImage", raw)) {
        s.backgroundImage = jsonUnescape(raw);
    }
    bool b;
    int i;
    std::string str;
    if (extractBoolField(json, "autoStart", b))  s.autoStart  = b;
    if (extractBoolField(json, "autoInject", b)) s.autoInject = b;
    if (extractBoolField(json, "alternateRenderTextureTotalBudgetCount", b))
        s.alternateRenderTextureTotalBudgetCount = b;
    if (extractBoolField(json, "multiInstance", b)) s.multiInstance = b;
    if (extractBoolField(json, "robloxProtocolHandlerConfigured", b))
        s.robloxProtocolHandlerConfigured = b;
    if (extractBoolField(json, "robloxProtocolHandlerEnabled", b) &&
        s.robloxProtocolHandlerConfigured)
        s.robloxProtocolHandlerEnabled = b;
    if (extractBoolField(json, "autoCleanRobloxCache", b)) s.autoCleanRobloxCache = b;
    if (extractStringField(json, "robloxWindowTitle", raw)) s.robloxWindowTitle = jsonUnescape(raw);
    if (extractStringField(json, "robloxWindowIconPath", raw)) s.robloxWindowIconPath = jsonUnescape(raw);
    if (jsonExtractRaw(json, "robloxAutoLaunchPrograms", raw)) s.robloxAutoLaunchProgramsJson = raw;
    if (extractBoolField(json, "macroSystemEnabled", b)) s.macroSystemEnabled = b;
    if (extractIntField(json, "macroSystemHotkey", i)) s.macroSystemHotkey = i;
    if (extractStringField(json, "macroSystemHotkeyName", raw)) s.macroSystemHotkeyName = jsonUnescape(raw);
    if (extractBoolField(json, "macroSystemHotkeyEnabled", b)) s.macroSystemHotkeyEnabled = b;
    if (extractBoolField(json, "macroOverlayEnabled", b)) s.macroOverlayEnabled = b;
    if (extractBoolField(json, "macroMergeRepeatedSendKeys", b)) s.macroMergeRepeatedSendKeys = b;
    if (extractIntField(json, "macroOverlayX", i)) s.macroOverlayX = i;
    if (extractIntField(json, "macroOverlayY", i)) s.macroOverlayY = i;
    if (extractBoolField(json, "lagEnabled", b)) s.lagEnabled = b;
    if (extractIntField(json, "lagFps", i)) s.lagFps = i;
    double d;
    if (extractDoubleField(json, "lagDuration", d)) s.lagDuration = d;
    if (extractIntField(json, "lagHotkey", i)) s.lagHotkey = i;
    if (extractStringField(json, "lagHotkeyName", raw)) s.lagHotkeyName = jsonUnescape(raw);
    if (extractIntField(json, "lagCount", i)) s.lagCount = i;
    std::string rawFlags;
    if (jsonExtractRaw(json, "savedFlags", rawFlags)) s.savedFlagsJson = rawFlags;
    try {
        const auto document = nlohmann::json::parse(json);
        const auto revision = document.find("savedFlagsRevision");
        if (revision != document.end() && revision->is_number_unsigned()) {
            s.savedFlagsRevision = revision->get<std::uint64_t>();
        } else if (revision != document.end() && revision->is_number_integer()) {
            const auto signedRevision = revision->get<std::int64_t>();
            if (signedRevision >= 0)
                s.savedFlagsRevision = static_cast<std::uint64_t>(signedRevision);
        }
    } catch (const nlohmann::json::parse_error&) {
    }
    std::string rawLayout;
    if (extractStringField(json, "keyboardLayout", rawLayout)) s.keyboardLayout = jsonUnescape(rawLayout);
    std::string rawOverrides;
    if (jsonExtractRaw(json, "ownerMacroOverridesJson", rawOverrides)) s.ownerMacroOverridesJson = rawOverrides;
    std::string rawCommands;
    if (jsonExtractRaw(json, "ownerMacroCommandsJson", rawCommands)) s.ownerMacroCommandsJson = rawCommands;
    
    if (extractStringField(json, "uiAccentColor", raw)) s.uiAccentColor = jsonUnescape(raw);
    if (s.uiAccentColor == "#7c5cf0") s.uiAccentColor = "#4ade80";
    if (extractStringField(json, "uiBackgroundColor", raw)) s.uiBackgroundColor = jsonUnescape(raw);
    if (extractStringField(json, "uiSurfaceColor", raw)) s.uiSurfaceColor = jsonUnescape(raw);
    if (extractStringField(json, "uiTextColor", raw)) s.uiTextColor = jsonUnescape(raw);
    if (extractIntField(json, "uiSurfaceOpacity", i)) s.uiSurfaceOpacity = std::clamp(i, 10, 100);
    if (extractIntField(json, "uiBlurStrength", i)) s.uiBlurStrength = std::clamp(i, 0, 24);
    if (extractIntField(json, "uiCornerRadius", i)) s.uiCornerRadius = std::clamp(i, 0, 24);
    if (extractBoolField(json, "sidebarExpandable", b)) s.sidebarExpandable = b;
    if (extractBoolField(json, "sidebarExpanded", b)) s.sidebarExpanded = b;
    if (extractStringField(json, "sidebarPosition", raw)) s.sidebarPosition = jsonUnescape(raw);
    if (extractIntField(json, "sidebarExpandedSize", i)) s.sidebarExpandedSize = std::clamp(i, 90, 260);
    if (extractStringField(json, "tabOrder", raw)) s.tabOrder = jsonUnescape(raw);
    if (extractStringField(json, "disabledModules", raw)) s.disabledModules = jsonUnescape(raw);
    if (extractBoolField(json, "compactUi", b)) s.compactUi = b;
    if (extractBoolField(json, "reduceMotion", b)) s.reduceMotion = b;
    if (extractBoolField(json, "uiGlassBlurEnabled", b)) s.uiGlassBlurEnabled = b;
    if (extractStringField(json, "uiDensity", raw)) {
        const std::string density = jsonUnescape(raw);
        if (density == "auto" || density == "comfortable" || density == "compact") s.uiDensity = density;
    } else if (s.compactUi) s.uiDensity = "compact";
    if (extractStringField(json, "overlayDensity", raw)) {
        const std::string density = jsonUnescape(raw);
        if (density == "auto" || density == "compact") s.overlayDensity = density;
    }
    if (extractBoolField(json, "overlayCaptureProtection", b))
        s.overlayCaptureProtection = b;
    if (extractBoolField(json, "overlayLiquidGlass", b)) s.overlayLiquidGlass = b;
    if (extractIntField(json, "musicOverlayX", i)) s.musicOverlayX = i;
    if (extractIntField(json, "musicOverlayY", i)) s.musicOverlayY = i;
    if (extractIntField(json, "musicLyricsOverlayX", i)) s.musicLyricsOverlayX = i;
    if (extractIntField(json, "musicLyricsOverlayY", i)) s.musicLyricsOverlayY = i;
    if (extractBoolField(json, "highContrast", b)) s.highContrast = b;
    if (extractBoolField(json, "reduceTransparency", b)) s.reduceTransparency = b;
    if (extractBoolField(json, "clipAutoRecord", b)) s.clipAutoRecord = b;
    if (extractBoolField(json, "clipAutoClipOnKill", b)) s.clipAutoClipOnKill = b;
    if (extractBoolField(json, "clipHoverPreview", b)) s.clipHoverPreview = b;
    if (extractBoolField(json, "clipCompactGrid", b)) s.clipCompactGrid = b;
    if (extractStringField(json, "clipSortOrder", raw)) s.clipSortOrder = jsonUnescape(raw);
    if (extractBoolField(json, "clipIncludeCursor", b)) s.clipIncludeCursor = b;
    if (extractStringField(json, "clipAudioCapture", raw)) s.clipAudioCapture = jsonUnescape(raw);
    if (extractBoolField(json, "clipCompatibilityMode", b)) s.clipCompatibilityMode = b;
    if (extractBoolField(json, "clipDebugFrameDump", b)) s.clipDebugFrameDump = b;
    if (extractStringField(json, "clipEnhancement", raw)) s.clipEnhancement = jsonUnescape(raw);
    if (extractStringField(json, "clipCaptureMode", raw)) s.clipCaptureMode = jsonUnescape(raw);
    if (extractStringField(json, "clipTargetGame", raw)) s.clipTargetGame = jsonUnescape(raw);
    if (extractIntField(json, "clipSeconds", i)) s.clipSeconds = (i == 15 ? 15 : 30);
    if (extractIntField(json, "clipFps", i)) s.clipFps = std::clamp(i, 15, 240);
    if (extractIntField(json, "clipHeight", i)) s.clipHeight = (i == 0 || i == 720 || i == 1080 || i == 1440 || i == 2160) ? i : 1080;
    if (extractIntField(json, "clipHotkey", i)) s.clipHotkey = std::clamp(i, 1, 255);
    if (extractStringField(json, "clipHotkeyLabel", raw)) s.clipHotkeyLabel = jsonUnescape(raw);

    return s;
}

namespace {
std::mutex gSettingsProcessMutex;
std::mutex gSettingsBaselineMutex;
std::unordered_map<std::string, nlohmann::json> gSettingsBaselines;
}

Settings loadSettings(const std::string& path) {
    std::lock_guard<std::mutex> processLock(gSettingsProcessMutex);
#ifdef _WIN32
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrware.Settings");
    if (!mutex) throw std::runtime_error("Could not create the shared settings lock.");
    const DWORD waitResult = WaitForSingleObject(mutex, INFINITE);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        CloseHandle(mutex);
        throw std::runtime_error("Could not acquire the shared settings lock.");
    }
    const auto releaseMutex = [&]() { ReleaseMutex(mutex); CloseHandle(mutex); };
#endif
    try {
        auto readObject = [](const std::filesystem::path& candidate, nlohmann::json& result) {
            std::ifstream in(candidate, std::ios::binary);
            if (!in) return false;
            try {
                in >> result;
                return result.is_object();
            } catch (...) {
                return false;
            }
        };
        nlohmann::json document;
        bool loaded = readObject(path, document);
        if (!loaded) loaded = readObject(std::filesystem::path(path).string() + ".bak", document);
        Settings result = loaded ? parseSettings(document.dump()) : Settings{};
        {
            std::lock_guard<std::mutex> baselineLock(gSettingsBaselineMutex);
            gSettingsBaselines[path] = loaded ? document : nlohmann::json::object();
        }
#ifdef _WIN32
        releaseMutex();
#endif
        return result;
    } catch (...) {
#ifdef _WIN32
        releaseMutex();
#endif
        throw;
    }
}

static bool atomicWriteFile(const std::string& path, const std::string& contents) {
    static std::mutex writeMutex;
    static std::atomic<unsigned long long> sequence{0};
    std::lock_guard<std::mutex> writeLock(writeMutex);
    const std::filesystem::path target(path);
#ifdef _WIN32
    const auto processId = static_cast<unsigned long long>(GetCurrentProcessId());
#else
    const auto processId = 0ULL;
#endif
    const std::filesystem::path pending = target.string() + ".tmp." +
        std::to_string(processId) + "." + std::to_string(++sequence);
    {
        std::ofstream out(pending, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        out.flush();
        if (!out.good()) {
            std::error_code ignored;
            std::filesystem::remove(pending, ignored);
            return false;
        }
    }
#ifdef _WIN32
    const std::filesystem::path backup = target.string() + ".bak";
    std::error_code backupError;
    if (std::filesystem::is_regular_file(target, backupError))
        std::filesystem::copy_file(target, backup, std::filesystem::copy_options::overwrite_existing, backupError);
    if (MoveFileExW(pending.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
#else
    std::error_code renameError;
    std::filesystem::rename(pending, target, renameError);
    if (!renameError) return true;
#endif
    std::error_code ignored;
    std::filesystem::remove(pending, ignored);
    return false;
}

bool mergeSettingsSnapshot(const nlohmann::json& incoming, const nlohmann::json& previous,
                           nlohmann::json& latest, nlohmann::json& nextBaseline) {
    nextBaseline = previous;
    const auto previousRevision = previous.value("savedFlagsRevision", std::uint64_t{0});
    const auto latestRevision = latest.value("savedFlagsRevision", previousRevision);
    const auto previousFlags = previous.find("savedFlags");
    const auto incomingFlags = incoming.find("savedFlags");
    const bool flagsChanged = incomingFlags != incoming.end() &&
        (previousFlags == previous.end() || *previousFlags != *incomingFlags);
    const bool flagsConflict = flagsChanged && latestRevision > previousRevision;

    for (auto item = incoming.begin(); item != incoming.end(); ++item) {
        if (item.key() == "savedFlags" || item.key() == "savedFlagsRevision") continue;
        const auto before = previous.find(item.key());
        if (before == previous.end() || *before != item.value()) {
            latest[item.key()] = item.value();
            nextBaseline[item.key()] = item.value();
        }
    }

    if (flagsChanged && !flagsConflict) {
        if (latestRevision == std::numeric_limits<std::uint64_t>::max()) return false;
        latest["savedFlags"] = *incomingFlags;
        latest["savedFlagsRevision"] = latestRevision + 1;
        nextBaseline["savedFlags"] = *incomingFlags;
        nextBaseline["savedFlagsRevision"] = latestRevision + 1;
    }
    return !flagsConflict;
}

bool saveSettings(const std::string& path, const Settings& s) {
    std::lock_guard<std::mutex> processLock(gSettingsProcessMutex);
#ifdef _WIN32
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrware.Settings");
    if (!mutex) return false;
    const DWORD waitResult = WaitForSingleObject(mutex, INFINITE);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return false;
    }
#endif
    try {
        nlohmann::json incoming = nlohmann::json::parse(serializeSettings(s));
        nlohmann::json previous;
        nlohmann::json latest = nlohmann::json::object();
        {
            std::lock_guard<std::mutex> baselineLock(gSettingsBaselineMutex);
            const auto found = gSettingsBaselines.find(path);
            if (found != gSettingsBaselines.end()) previous = found->second;
        }
        {
            std::ifstream input(path, std::ios::binary);
            if (input) {
                try {
                    input >> latest;
                    if (!latest.is_object()) latest = nlohmann::json::object();
                } catch (...) {
                    latest = nlohmann::json::object();
                }
            }
        }
        if (previous.is_null()) previous = latest;
        nlohmann::json nextBaseline;
        const bool noFlagsConflict =
            mergeSettingsSnapshot(incoming, previous, latest, nextBaseline);
        const bool saved = atomicWriteFile(path, latest.dump(2) + "\n");
        if (saved) {
            std::lock_guard<std::mutex> baselineLock(gSettingsBaselineMutex);
            gSettingsBaselines[path] = std::move(nextBaseline);
        }
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return saved && noFlagsConflict;
    } catch (...) {
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return false;
    }
}

bool mergeMissingSettings(const std::string& targetPath, const std::string& legacyPath) {
    if (targetPath == legacyPath) return true;
    std::lock_guard<std::mutex> processLock(gSettingsProcessMutex);
#ifdef _WIN32
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrware.Settings");
    if (!mutex) return false;
    const DWORD waitResult = WaitForSingleObject(mutex, INFINITE);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return false;
    }
#endif
    try {
        nlohmann::json legacy;
        {
            std::ifstream input(legacyPath, std::ios::binary);
            if (!input) {
#ifdef _WIN32
                ReleaseMutex(mutex);
                CloseHandle(mutex);
#endif
                return true;
            }
            input >> legacy;
            if (!legacy.is_object()) throw std::runtime_error("Legacy settings must contain a JSON object.");
        }
        nlohmann::json merged = nlohmann::json::object();
        {
            std::ifstream input(targetPath, std::ios::binary);
            if (input) {
                input >> merged;
                if (!merged.is_object()) throw std::runtime_error("Shared settings must contain a JSON object.");
            }
        }
        bool changed = false;
        for (auto item = legacy.begin(); item != legacy.end(); ++item) {
            if (!merged.contains(item.key())) {
                merged[item.key()] = item.value();
                changed = true;
            }
        }
        const bool success = !changed || atomicWriteFile(targetPath, merged.dump(2) + "\n");
        if (success && changed) {
            std::lock_guard<std::mutex> baselineLock(gSettingsBaselineMutex);
            gSettingsBaselines.erase(targetPath);
        }
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return success;
    } catch (...) {
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return false;
    }
}

// ---- public shared JSON helpers ----

bool jsonExtractString(const std::string& json, const std::string& key, std::string& outValue) {
    std::string raw;
    if (!extractStringField(json, key, raw)) return false;
    outValue = jsonUnescape(raw);
    return true;
}

bool jsonExtractRaw(const std::string& json, const std::string& key, std::string& outRawValue) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return false;
    pos++;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) pos++;
    if (pos >= json.size()) return false;

    size_t start = pos;
    char first = json[pos];

    if (first == '{' || first == '[') {
        char open = first;
        char close = (first == '{') ? '}' : ']';
        int depth = 0;
        bool inString = false;
        size_t i = pos;
        for (; i < json.size(); ++i) {
            char c = json[i];
            if (inString) {
                if (c == '\\') { i++; continue; }
                if (c == '"') inString = false;
                continue;
            }
            if (c == '"') { inString = true; continue; }
            if (c == open) depth++;
            else if (c == close) {
                depth--;
                if (depth == 0) { i++; break; }
            }
        }
        outRawValue = json.substr(start, i - start);
        return true;
    }

    if (first == '"') {
        size_t i = pos + 1;
        while (i < json.size()) {
            if (json[i] == '\\') { i += 2; continue; }
            if (json[i] == '"') { i++; break; }
            i++;
        }
        outRawValue = json.substr(start, i - start);
        return true;
    }

    // number / true / false / null — read until the next top-level delimiter
    size_t i = pos;
    while (i < json.size() && json[i] != ',' && json[i] != '}' && json[i] != ']') i++;
    // trim trailing whitespace
    size_t end = i;
    while (end > start && std::isspace(static_cast<unsigned char>(json[end - 1]))) end--;
    outRawValue = json.substr(start, end - start);
    return true;
}

// ---- License persistence (same flat-JSON approach as Settings) ----

nlohmann::json loadSharedLocalData(const std::string& path) {
    std::lock_guard<std::mutex> processLock(gSettingsProcessMutex);
#ifdef _WIN32
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrware.SharedLocalData");
    if (!mutex) throw std::runtime_error("Could not create the shared local-data lock.");
    const DWORD waitResult = WaitForSingleObject(mutex, INFINITE);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        CloseHandle(mutex);
        throw std::runtime_error("Could not acquire the shared local-data lock.");
    }
#endif
    try {
        nlohmann::json data = nlohmann::json::object();
        std::ifstream input(path, std::ios::binary);
        if (input) {
            input >> data;
            if (!data.is_object())
                throw std::runtime_error("Shared local data must contain a JSON object.");
            for (auto item = data.begin(); item != data.end(); ++item) {
                if (!item.value().is_string())
                    throw std::runtime_error("Shared local data values must be strings.");
            }
        }
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return data;
    } catch (...) {
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        throw;
    }
}

bool mergeMissingSharedLocalData(const std::string& targetPath, const std::string& legacyPath) {
    if (targetPath == legacyPath) return true;
    std::lock_guard<std::mutex> processLock(gSettingsProcessMutex);
#ifdef _WIN32
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrware.SharedLocalData");
    if (!mutex) return false;
    const DWORD waitResult = WaitForSingleObject(mutex, INFINITE);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return false;
    }
#endif
    try {
        nlohmann::json legacy = nlohmann::json::object();
        {
            std::ifstream input(legacyPath, std::ios::binary);
            if (input) {
                input >> legacy;
                if (!legacy.is_object())
                    throw std::runtime_error("Legacy shared local data must contain a JSON object.");
                for (auto item = legacy.begin(); item != legacy.end(); ++item) {
                    if (!item.value().is_string())
                        throw std::runtime_error("Legacy shared local data values must be strings.");
                }
            }
        }
        nlohmann::json merged = nlohmann::json::object();
        {
            std::ifstream input(targetPath, std::ios::binary);
            if (input) {
                input >> merged;
                if (!merged.is_object())
                    throw std::runtime_error("Shared local data must contain a JSON object.");
                for (auto item = merged.begin(); item != merged.end(); ++item) {
                    if (!item.value().is_string())
                        throw std::runtime_error("Shared local data values must be strings.");
                }
            }
        }
        bool changed = false;
        for (auto item = legacy.begin(); item != legacy.end(); ++item) {
            if (!merged.contains(item.key())) {
                merged[item.key()] = item.value();
                changed = true;
            }
        }
        std::error_code directoryError;
        const std::filesystem::path target(targetPath);
        std::filesystem::create_directories(target.parent_path(), directoryError);
        const bool success = !directoryError &&
            (!changed || atomicWriteFile(targetPath, merged.dump(2) + "\n"));
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return success;
    } catch (...) {
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return false;
    }
}

bool saveSharedLocalDataEntry(const std::string& path, const std::string& key,
                              const std::string& value, bool remove) {
    if (key.empty() || key.size() > 512 || value.size() > 8 * 1024 * 1024) return false;
    std::lock_guard<std::mutex> processLock(gSettingsProcessMutex);
#ifdef _WIN32
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrware.SharedLocalData");
    if (!mutex) return false;
    const DWORD waitResult = WaitForSingleObject(mutex, INFINITE);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return false;
    }
#endif
    try {
        nlohmann::json data = nlohmann::json::object();
        {
            std::ifstream input(path, std::ios::binary);
            if (input) {
                input >> data;
                if (!data.is_object()) throw std::runtime_error("Shared local data must contain a JSON object.");
                for (auto item = data.begin(); item != data.end(); ++item) {
                    if (!item.value().is_string())
                        throw std::runtime_error("Shared local data values must be strings.");
                }
            }
        }
        if (remove) data.erase(key);
        else data[key] = value;

        const std::filesystem::path target(path);
        std::error_code directoryError;
        std::filesystem::create_directories(target.parent_path(), directoryError);
        const bool saved = !directoryError && atomicWriteFile(path, data.dump(2) + "\n");
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return saved;
    } catch (...) {
#ifdef _WIN32
        ReleaseMutex(mutex);
        CloseHandle(mutex);
#endif
        return false;
    }
}

std::string serializeLicense(const License& l) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"activated\": " << (l.activated ? "true" : "false") << ",\n"
        << "  \"username\": \"" << jsonEscape(l.username) << "\",\n"
        << "  \"role\": \"" << jsonEscape(l.role) << "\",\n"
        << "  \"type\": \"" << jsonEscape(l.type) << "\",\n"
        << "  \"activatedAt\": \"" << jsonEscape(l.activatedAt) << "\",\n"
        << "  \"sessionToken\": \"" << jsonEscape(l.sessionToken) << "\"\n"
        << "}\n";
    return oss.str();
}

License parseLicense(const std::string& json) {
    License l;
    bool b;
    if (extractBoolField(json, "activated", b)) l.activated = b;
    std::string raw;
    if (extractStringField(json, "username", raw)) l.username = jsonUnescape(raw);
    if (extractStringField(json, "role", raw)) l.role = jsonUnescape(raw);
    if (extractStringField(json, "type", raw)) l.type = jsonUnescape(raw);
    if (extractStringField(json, "activatedAt", raw)) l.activatedAt = jsonUnescape(raw);
    if (extractStringField(json, "sessionToken", raw)) l.sessionToken = jsonUnescape(raw);
    return l;
}

License loadLicense(const std::string& path) {
    auto readFile = [](const std::filesystem::path& candidate) {
        std::ifstream in(candidate, std::ios::binary);
        if (!in) return std::string{};
        std::ostringstream buf;
        buf << in.rdbuf();
        return buf.str();
    };
#ifdef _WIN32
    static const std::string marker = "Y4DP1";
    auto decrypt = [&](std::string stored, License& decoded) {
        if (stored.rfind(marker, 0) != 0 || stored.size() <= marker.size()) return false;
        DATA_BLOB input{static_cast<DWORD>(stored.size() - marker.size()),
                        reinterpret_cast<BYTE*>(stored.data() + marker.size())};
        DATA_BLOB output{};
        if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                                CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
        std::string plain(reinterpret_cast<char*>(output.pbData), output.cbData);
        SecureZeroMemory(output.pbData, output.cbData);
        LocalFree(output.pbData);
        try {
            const auto parsed = nlohmann::json::parse(plain);
            if (!parsed.is_object()) {
                SecureZeroMemory(plain.data(), plain.size());
                return false;
            }
        } catch (...) {
            SecureZeroMemory(plain.data(), plain.size());
            return false;
        }
        decoded = parseLicense(plain);
        SecureZeroMemory(plain.data(), plain.size());
        return true;
    };
    License license;
    if (decrypt(readFile(path), license)) return license;
    decrypt(readFile(std::filesystem::path(path).string() + ".bak"), license);
    return license;
#else
    return parseLicense(readFile(path));
#endif
}

bool saveLicense(const std::string& path, const License& l) {
#ifdef _WIN32
    std::string plain = serializeLicense(l);
    DATA_BLOB input{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(plain.data())};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"Y4hrware License", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        SecureZeroMemory(plain.data(), plain.size());
        return false;
    }
    std::string encrypted("Y4DP1", 5);
    encrypted.append(reinterpret_cast<const char*>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    SecureZeroMemory(plain.data(), plain.size());
    const bool saved = atomicWriteFile(path, encrypted);
    SecureZeroMemory(encrypted.data(), encrypted.size());
    return saved;
#else
    return atomicWriteFile(path, serializeLicense(l));
#endif
}
