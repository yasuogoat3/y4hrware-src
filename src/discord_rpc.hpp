#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace y4hr::discord {

class Client {
public:
    Client();
    ~Client();

    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool setActivity(const std::string& details, const std::string& state,
                     const std::string& joinUrl, std::string& error,
                     std::optional<std::int64_t> timeStart = std::nullopt,
                     std::optional<std::int64_t> timeEnd = std::nullopt,
                     const std::string& largeImageUrl = {},
                     const std::string& largeImageText = {},
                     const std::string& smallImageUrl = {},
                     const std::string& smallImageText = {});
    bool clearActivity(std::string& error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace y4hr::discord
