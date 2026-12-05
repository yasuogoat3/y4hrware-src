#pragma once
#include <cstdint>
#include <string>
#include <nlohmann/json.hpp>

// Plain data holder for the persisted app preferences.
// Nothing here touches the game process, memory, or injection —
// it's just user-facing UI settings saved to a local file.
struct Settings {
    std::string backgroundImage; // data URL or file path chosen by the user, may be empty
    bool autoStart  = false;     // "Auto Start" toggle
    bool autoInject = true;      // Reapply saved Fast Flags automatically when Roblox starts
    bool alternateRenderTextureTotalBudgetCount = false;
    bool multiInstance = false;
    bool robloxProtocolHandlerEnabled = false;
    bool robloxProtocolHandlerConfigured = false;
    bool autoCleanRobloxCache = false;
    std::string robloxWindowTitle;
    std::string robloxWindowIconPath;
    std::string robloxAutoLaunchProgramsJson = "[]";
    bool macroSystemEnabled = true;
    int macroSystemHotkey = 0;
    std::string macroSystemHotkeyName = "M";
    bool macroSystemHotkeyEnabled = true;
    bool macroOverlayEnabled = false;
    bool macroMergeRepeatedSendKeys = false;
    int macroOverlayX = 54;
    int macroOverlayY = 54;
    bool lagEnabled = false;
    int lagFps = 15;
    double lagDuration = 0.7;
    int lagHotkey = 0x42;
    std::string lagHotkeyName = "B";
    int lagCount = 0;
    std::string savedFlagsJson = "{}";
    std::uint64_t savedFlagsRevision = 0;
    std::string keyboardLayout = "qwerty";
    std::string ownerMacroOverridesJson = "{}";
    std::string ownerMacroCommandsJson = "{}";

    // Interface customization
    std::string uiAccentColor = "#4ade80";
    std::string uiBackgroundColor = "#0a1224";
    std::string uiSurfaceColor = "#121212";
    std::string uiTextColor = "#eef1fa";
    int uiSurfaceOpacity = 55;
    int uiBlurStrength = 6;
    int uiCornerRadius = 10;
    bool sidebarExpandable = true;
    bool sidebarExpanded = true;
    std::string sidebarPosition = "left";
    int sidebarExpandedSize = 154;
    std::string tabOrder = "dashboard,flags,robloxversion,robloxappearance,assets,presets,servertools,macro,lagswitch,clips,tech,accounts,marketplace";
    std::string disabledModules;
    bool compactUi = false;
    bool reduceMotion = false;
    bool uiGlassBlurEnabled = true;
    std::string uiDensity = "auto";
    std::string overlayDensity = "auto";
    bool overlayCaptureProtection = true;
    bool overlayLiquidGlass = false;
    int musicOverlayX = -1;
    int musicOverlayY = -1;
    int musicLyricsOverlayX = -1;
    int musicLyricsOverlayY = -1;
    bool highContrast = false;
    bool reduceTransparency = false;

    // Standalone Clip Manager preferences (shared with the native recorder).
    bool clipAutoRecord = false;
    bool clipAutoClipOnKill = false;
    bool clipHoverPreview = true;
    bool clipCompactGrid = false;
    std::string clipSortOrder = "newest";
    bool clipIncludeCursor = true;
    std::string clipAudioCapture = "system";
    bool clipCompatibilityMode = false;
    bool clipDebugFrameDump = false;
    std::string clipEnhancement = "off";
    std::string clipCaptureMode = "screen";
    std::string clipTargetGame = "auto";
    int clipSeconds = 30;
    int clipFps = 60;
    int clipHeight = 1080;
    int clipHotkey = 121;
    std::string clipHotkeyLabel = "F10";
};

// Locally cached Discord account session returned by the account server.
struct License {
    bool activated = false;
    std::string username;
    std::string role;         // e.g. "member"
    std::string type;         // e.g. "lifetime"
    std::string activatedAt;  // ISO timestamp string
    std::string sessionToken; // short-lived server session used by the native heartbeat
};

// Serialize to a small JSON object.
std::string serializeSettings(const Settings& s);

// Parse a JSON object produced by serializeSettings (or an equivalent shape).
// Falls back to defaults for any field that's missing or malformed.
Settings parseSettings(const std::string& json);

// Load settings from disk. Returns defaults if the file doesn't exist or is invalid.
Settings loadSettings(const std::string& path);

// Save settings to disk. Returns true on success.
bool saveSettings(const std::string& path, const Settings& s);
bool mergeSettingsSnapshot(const nlohmann::json& incoming, const nlohmann::json& previous,
                           nlohmann::json& latest, nlohmann::json& nextBaseline);
bool mergeMissingSettings(const std::string& targetPath, const std::string& legacyPath);
nlohmann::json loadSharedLocalData(const std::string& path);
bool mergeMissingSharedLocalData(const std::string& targetPath, const std::string& legacyPath);
bool saveSharedLocalDataEntry(const std::string& path, const std::string& key,
                              const std::string& value, bool remove);

// Same pattern as Settings, for the cached License state.
std::string serializeLicense(const License& l);
License parseLicense(const std::string& json);
License loadLicense(const std::string& path);
bool saveLicense(const std::string& path, const License& l);

// ---- small shared JSON helpers (not a full parser, just enough for our
// flat/simple schemas) reused by both settings and presets ----

// Extracts and unescapes the string value of "key": "..." within json.
// Returns false if the key isn't found or isn't a plain string.
bool jsonExtractString(const std::string& json, const std::string& key, std::string& outValue);

// Extracts the verbatim (still-JSON-encoded) raw text of "key": <value>
// within json, where <value> can be an object, array, string, number,
// bool, or null. Useful for pulling out a nested object/array as-is to
// write straight to a file without needing a full JSON parser.
// Returns false if the key isn't found.
bool jsonExtractRaw(const std::string& json, const std::string& key, std::string& outRawValue);
