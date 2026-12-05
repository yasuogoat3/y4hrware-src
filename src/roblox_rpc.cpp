#include "roblox_rpc.hpp"

#include <nlohmann/json.hpp>

namespace y4hr::robloxrpc {
namespace {

constexpr std::size_t kMaximumMessageBytes = 4096;
constexpr std::int64_t kMaximumTimestamp = 253402300799LL;

std::optional<std::size_t> utf8Length(std::string_view value) {
    std::size_t count = 0;
    for (std::size_t index = 0; index < value.size();) {
        const auto first = static_cast<unsigned char>(value[index]);
        std::size_t width = 0;
        std::uint32_t codepoint = 0;
        if (first <= 0x7f) {
            width = 1;
            codepoint = first;
        } else if (first >= 0xc2 && first <= 0xdf) {
            width = 2;
            codepoint = first & 0x1f;
        } else if (first >= 0xe0 && first <= 0xef) {
            width = 3;
            codepoint = first & 0x0f;
        } else if (first >= 0xf0 && first <= 0xf4) {
            width = 4;
            codepoint = first & 0x07;
        } else {
            return std::nullopt;
        }
        if (index + width > value.size()) return std::nullopt;
        for (std::size_t offset = 1; offset < width; ++offset) {
            const auto next = static_cast<unsigned char>(value[index + offset]);
            if ((next & 0xc0) != 0x80) return std::nullopt;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if ((width == 3 && codepoint < 0x800) ||
            (width == 4 && codepoint < 0x10000) ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff) ||
            codepoint > 0x10ffff) {
            return std::nullopt;
        }
        ++count;
        index += width;
    }
    return count;
}

bool readText(const nlohmann::json& data, const char* key,
              std::optional<std::string>& output, std::string& error) {
    const auto found = data.find(key);
    if (found == data.end() || found->is_null()) return true;
    if (!found->is_string()) {
        error = std::string("BloxstrapRPC field '") + key + "' must be a string.";
        return false;
    }
    output = found->get<std::string>();
    const auto length = utf8Length(*output);
    if (!length || *length > 128) {
        error = std::string("BloxstrapRPC field '") + key +
            "' must contain at most 128 valid UTF-8 characters.";
        return false;
    }
    return true;
}

bool readTimestamp(const nlohmann::json& data, const char* key, bool& present,
                   std::optional<std::int64_t>& output, std::string& error) {
    const auto found = data.find(key);
    if (found == data.end()) return true;
    present = true;
    if (found->is_null()) {
        output.reset();
        return true;
    }
    if (!found->is_number_integer()) {
        error = std::string("BloxstrapRPC field '") + key + "' must be an integer.";
        return false;
    }
    const auto value = found->get<std::int64_t>();
    if (value < 0 || value > kMaximumTimestamp) {
        error = std::string("BloxstrapRPC field '") + key + "' is outside the supported range.";
        return false;
    }
    if (value == 0) output.reset();
    else output = value;
    return true;
}

bool readImage(const nlohmann::json& data, const char* key,
               std::optional<Image>& output, std::string& error) {
    const auto found = data.find(key);
    if (found == data.end() || found->is_null()) return true;
    if (!found->is_object()) {
        error = std::string("BloxstrapRPC field '") + key + "' must be an object.";
        return false;
    }

    Image image;
    const auto readFlag = [&](const char* flag, bool& value) {
        const auto field = found->find(flag);
        if (field == found->end()) return true;
        if (!field->is_boolean()) {
            error = std::string("BloxstrapRPC image field '") + flag + "' must be a boolean.";
            return false;
        }
        value = field->get<bool>();
        return true;
    };
    if (!readFlag("clear", image.clear) || !readFlag("reset", image.reset)) return false;
    if (image.clear && image.reset) {
        error = std::string("BloxstrapRPC image field '") + key +
            "' cannot be cleared and reset at the same time.";
        return false;
    }

    const auto assetId = found->find("assetId");
    if (assetId != found->end() && !assetId->is_null()) {
        if (!assetId->is_number_unsigned() && !assetId->is_number_integer()) {
            error = std::string("BloxstrapRPC image field '") + key +
                ".assetId' must be a positive integer.";
            return false;
        }
        if (assetId->is_number_unsigned()) {
            image.assetId = assetId->get<std::uint64_t>();
        } else {
            const auto signedAssetId = assetId->get<std::int64_t>();
            if (signedAssetId <= 0) {
                error = std::string("BloxstrapRPC image field '") + key +
                    ".assetId' must be a positive integer.";
                return false;
            }
            image.assetId = static_cast<std::uint64_t>(signedAssetId);
        }
        if (*image.assetId == 0) {
            error = std::string("BloxstrapRPC image field '") + key +
                ".assetId' must be a positive integer.";
            return false;
        }
    }

    const auto hoverText = found->find("hoverText");
    if (hoverText != found->end() && !hoverText->is_null()) {
        if (!hoverText->is_string()) {
            error = std::string("BloxstrapRPC image field '") + key +
                ".hoverText' must be a string.";
            return false;
        }
        image.hoverText = hoverText->get<std::string>();
        const auto length = utf8Length(*image.hoverText);
        if (!length || *length > 128) {
            error = std::string("BloxstrapRPC image field '") + key +
                ".hoverText' must contain at most 128 valid UTF-8 characters.";
            return false;
        }
    }
    if ((image.clear || image.reset) && (image.assetId || image.hoverText)) {
        error = std::string("BloxstrapRPC image field '") + key +
            "' cannot combine clear/reset with image data.";
        return false;
    }
    output = std::move(image);
    return true;
}

} // namespace

std::optional<Update> parseMessage(std::string_view message, std::string& error) {
    error.clear();
    if (message.empty() || message.size() > kMaximumMessageBytes) {
        error = "BloxstrapRPC message must be between 1 and 4096 bytes.";
        return std::nullopt;
    }

    try {
        const auto root = nlohmann::json::parse(message);
        if (!root.is_object() || !root.contains("command") ||
            !root["command"].is_string()) {
            error = "BloxstrapRPC message must contain a string command.";
            return std::nullopt;
        }
        const std::string command = root["command"].get<std::string>();
        if (command != "SetRichPresence" && command != "SetLaunchData") return std::nullopt;
        if (!root.contains("data")) {
            error = "BloxstrapRPC message is missing its data field.";
            return std::nullopt;
        }

        Update update;
        if (command == "SetLaunchData") {
            update.command = Command::SetLaunchData;
            if (!root["data"].is_string()) {
                error = "BloxstrapRPC SetLaunchData data must be a string.";
                return std::nullopt;
            }
            update.launchData = root["data"].get<std::string>();
            const auto length = utf8Length(*update.launchData);
            if (!length || *length > 200) {
                error = "BloxstrapRPC launch data must contain at most 200 valid UTF-8 characters.";
                return std::nullopt;
            }
            return update;
        }

        if (!root["data"].is_object()) {
            error = "BloxstrapRPC SetRichPresence data must be an object.";
            return std::nullopt;
        }
        const auto& data = root["data"];
        if (!readText(data, "details", update.details, error) ||
            !readText(data, "state", update.state, error) ||
            !readImage(data, "smallImage", update.smallImage, error) ||
            !readImage(data, "largeImage", update.largeImage, error) ||
            !readTimestamp(data, "timeStart", update.hasTimeStart, update.timeStart, error) ||
            !readTimestamp(data, "timeEnd", update.hasTimeEnd, update.timeEnd, error)) {
            return std::nullopt;
        }
        return update;
    } catch (const nlohmann::json::exception&) {
        error = "BloxstrapRPC message contains invalid JSON.";
        return std::nullopt;
    }
}

} // namespace y4hr::robloxrpc
