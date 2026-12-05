#pragma once

#include <nlohmann/json.hpp>

#include <algorithm>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace y4h_launcher_settings {

using json = nlohmann::json;

inline bool parseWebViewArguments(const std::string& request, json& arguments,
    std::string& error) {
    try {
        arguments = json::parse(request);
    } catch (const json::parse_error& exception) {
        error = std::string("WebView arguments are not valid JSON: ") + exception.what();
        return false;
    }
    if (!arguments.is_array()) {
        error = "Expected WebView's JSON array of arguments.";
        return false;
    }
    return true;
}

inline bool parseSettingRequest(const std::string& request, std::string& key,
    json& value, std::string& error) {
    json arguments;
    if (!parseWebViewArguments(request, arguments, error)) return false;
    json payload;
    if (arguments.size() == 2 && arguments.front().is_string()) {
        payload = json{{"key", arguments.front()}, {"value", arguments.back()}};
    } else if (arguments.size() == 1) {
        payload = arguments.front();
    } else {
        error = "Expected one setting object or a key and value pair.";
        return false;
    }

    if (payload.is_string()) {
        try {
            payload = json::parse(payload.get<std::string>());
        } catch (const json::parse_error& exception) {
            error = std::string("Setting payload is not valid JSON: ") + exception.what();
            return false;
        }
    }
    if (!payload.is_object() || !payload.contains("key") ||
        !payload.contains("value") || !payload["key"].is_string()) {
        error = "Setting payload must contain a string key and a value.";
        return false;
    }

    key = payload["key"].get<std::string>();
    value = payload["value"];
    return true;
}

inline bool validateSettingsReadRequest(const std::string& request, std::string& error) {
    json arguments;
    if (!parseWebViewArguments(request, arguments, error)) return false;
    if (arguments.empty()) return true;
    if (arguments.size() == 1 && arguments.front().is_string() &&
        arguments.front().get<std::string>().empty()) return true;
    error = "Settings request accepts only the empty WebView payload.";
    return false;
}

inline bool validateSetting(const std::string& key, const json& value,
    std::string& error) {
    static const std::vector<std::string> booleanSettings{
        "launchAtStartup", "automaticUpdates", "minimizeToTray", "closeAfterLaunch"
    };
    if (std::find(booleanSettings.begin(), booleanSettings.end(), key) != booleanSettings.end()) {
        if (!value.is_boolean()) {
            error = key + " must be a boolean.";
            return false;
        }
        return true;
    }
    if (key == "accentColor") {
        static const std::regex colorPattern("^#[0-9a-fA-F]{6}$");
        if (!value.is_string() || !std::regex_match(value.get<std::string>(), colorPattern)) {
            error = "accentColor must be a six-digit hex color such as #A1B2C3.";
            return false;
        }
        return true;
    }
    error = "Unknown launcher setting: " + key + ".";
    return false;
}

} // namespace y4h_launcher_settings
