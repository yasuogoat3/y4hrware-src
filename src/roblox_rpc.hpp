#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace y4hr::robloxrpc {

enum class Command {
    SetRichPresence,
    SetLaunchData
};

struct Image {
    bool clear = false;
    bool reset = false;
    std::optional<std::uint64_t> assetId;
    std::optional<std::string> hoverText;
};

struct Update {
    Command command = Command::SetRichPresence;
    std::optional<std::string> details;
    std::optional<std::string> state;
    std::optional<Image> smallImage;
    std::optional<Image> largeImage;
    bool hasTimeStart = false;
    std::optional<std::int64_t> timeStart;
    bool hasTimeEnd = false;
    std::optional<std::int64_t> timeEnd;
    std::optional<std::string> launchData;
};

std::optional<Update> parseMessage(std::string_view message, std::string& error);

} // namespace y4hr::robloxrpc
