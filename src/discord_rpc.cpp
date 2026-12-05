#include "discord_rpc.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace y4hr::discord {
namespace {

constexpr char kApplicationId[] = "1561718457802694808";

#ifdef _WIN32
constexpr std::uint32_t kHandshake = 0;
constexpr std::uint32_t kFrame = 1;
constexpr std::uint32_t kClose = 2;
constexpr std::uint32_t kPing = 3;
constexpr std::uint32_t kPong = 4;
constexpr std::size_t kMaximumPacketSize = 1024U * 1024U;

std::string responseString(const nlohmann::json& response, const char* field) {
    const auto value = response.find(field);
    if (value == response.end() || value->is_null()) return {};
    if (!value->is_string()) {
        throw std::runtime_error(std::string("Discord returned an invalid RPC response field: ") + field);
    }
    return value->get<std::string>();
}

std::uint32_t readLittleEndian32(const std::uint8_t* bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8) |
        (static_cast<std::uint32_t>(bytes[2]) << 16) |
        (static_cast<std::uint32_t>(bytes[3]) << 24);
}

void appendLittleEndian32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value));
    bytes.push_back(static_cast<std::uint8_t>(value >> 8));
    bytes.push_back(static_cast<std::uint8_t>(value >> 16));
    bytes.push_back(static_cast<std::uint8_t>(value >> 24));
}
#endif

} // namespace

struct Client::Impl {
    std::mutex mutex;
    std::atomic<unsigned long long> nextNonce{1};
#ifdef _WIN32
    HANDLE pipe = INVALID_HANDLE_VALUE;
#endif

    ~Impl() {
#ifdef _WIN32
        disconnect();
#endif
    }

#ifdef _WIN32
    void disconnect() {
        if (pipe != INVALID_HANDLE_VALUE) {
            CloseHandle(pipe);
            pipe = INVALID_HANDLE_VALUE;
        }
    }

    void sendPacket(std::uint32_t opcode, const std::string& payload) {
        if (pipe == INVALID_HANDLE_VALUE) throw std::runtime_error("Discord RPC is not connected.");
        if (payload.size() > kMaximumPacketSize) throw std::runtime_error("Discord RPC payload is too large.");
        std::vector<std::uint8_t> packet;
        packet.reserve(8 + payload.size());
        appendLittleEndian32(packet, opcode);
        appendLittleEndian32(packet, static_cast<std::uint32_t>(payload.size()));
        packet.insert(packet.end(), payload.begin(), payload.end());

        std::size_t offset = 0;
        while (offset < packet.size()) {
            DWORD written = 0;
            const DWORD remaining = static_cast<DWORD>(packet.size() - offset);
            if (!WriteFile(pipe, packet.data() + offset, remaining, &written, nullptr) || written == 0) {
                disconnect();
                throw std::runtime_error("Could not send a message to Discord.");
            }
            offset += written;
        }
    }

    bool waitForBytes(DWORD needed, std::chrono::steady_clock::time_point deadline) {
        while (std::chrono::steady_clock::now() < deadline) {
            DWORD available = 0;
            if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) {
                disconnect();
                throw std::runtime_error("The Discord RPC connection was closed.");
            }
            if (available >= needed) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    bool readPacket(std::uint32_t& opcode, std::string& payload,
                    std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        if (!waitForBytes(8, deadline)) return false;
        std::uint8_t header[8]{};
        std::size_t headerOffset = 0;
        while (headerOffset < sizeof(header)) {
            if (!waitForBytes(static_cast<DWORD>(sizeof(header) - headerOffset), deadline)) {
                disconnect();
                throw std::runtime_error("Discord sent an incomplete RPC message header.");
            }
            DWORD read = 0;
            if (!ReadFile(pipe, header + headerOffset,
                          static_cast<DWORD>(sizeof(header) - headerOffset), &read, nullptr) || read == 0) {
                disconnect();
                throw std::runtime_error("Could not read a Discord RPC message header.");
            }
            headerOffset += read;
        }
        opcode = readLittleEndian32(header);
        const std::uint32_t size = readLittleEndian32(header + 4);
        if (size > kMaximumPacketSize) {
            disconnect();
            throw std::runtime_error("Discord sent an oversized RPC message.");
        }
        if (size && !waitForBytes(size, deadline)) {
            disconnect();
            throw std::runtime_error("Discord sent an incomplete RPC message.");
        }
        payload.assign(size, '\0');
        std::size_t offset = 0;
        while (offset < size) {
            DWORD chunk = 0;
            const DWORD remaining = static_cast<DWORD>(size - offset);
            if (!ReadFile(pipe, payload.data() + offset, remaining, &chunk, nullptr) || chunk == 0) {
                disconnect();
                throw std::runtime_error("Could not read a Discord RPC message.");
            }
            offset += chunk;
        }
        return true;
    }

    nlohmann::json readResponse(std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            std::uint32_t opcode = 0;
            std::string payload;
            if (!readPacket(opcode, payload, std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now()))) {
                break;
            }
            if (opcode == kPing) {
                sendPacket(kPong, payload);
                continue;
            }
            if (opcode == kClose) {
                disconnect();
                throw std::runtime_error("Discord closed the RPC connection.");
            }
            if (opcode != kFrame) continue;
            return nlohmann::json::parse(payload);
        }
        throw std::runtime_error("Discord did not respond to the RPC request.");
    }

    void connect() {
        if (pipe != INVALID_HANDLE_VALUE) return;
        for (unsigned int index = 0; index < 10; ++index) {
            const std::wstring name = L"\\\\?\\pipe\\discord-ipc-" + std::to_wstring(index);
            HANDLE candidate = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                           OPEN_EXISTING, 0, nullptr);
            if (candidate == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY &&
                WaitNamedPipeW(name.c_str(), 500)) {
                candidate = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                        OPEN_EXISTING, 0, nullptr);
            }
            if (candidate == INVALID_HANDLE_VALUE) continue;
            pipe = candidate;
            try {
                sendPacket(kHandshake, nlohmann::json({
                    {"v", 1}, {"client_id", kApplicationId}
                }).dump());
                const auto response = readResponse(std::chrono::seconds(3));
                if (responseString(response, "evt") != "READY") {
                    disconnect();
                    throw std::runtime_error("Discord did not accept the Rich Presence handshake.");
                }
                return;
            } catch (...) {
                disconnect();
                throw;
            }
        }
        throw std::runtime_error("Open the Discord desktop app to use Rich Presence.");
    }

    void update(const nlohmann::json& activity) {
        connect();
        const std::string nonce = std::to_string(nextNonce.fetch_add(1));
        sendPacket(kFrame, nlohmann::json({
            {"cmd", "SET_ACTIVITY"},
            {"args", {
                {"pid", GetCurrentProcessId()},
                {"activity", activity}
            }},
            {"nonce", nonce}
        }).dump());
        const auto response = readResponse(std::chrono::seconds(3));
        if (responseString(response, "nonce") != nonce) {
            throw std::runtime_error("Discord returned an unexpected Rich Presence response.");
        }
        if (responseString(response, "evt") == "ERROR") {
            const auto data = response.value("data", nlohmann::json::object());
            if (!data.is_object()) {
                throw std::runtime_error("Discord rejected the activity with an invalid error response.");
            }
            const auto message = data.find("message");
            if (message != data.end() && message->is_string()) {
                throw std::runtime_error(message->get<std::string>());
            }
            throw std::runtime_error("Discord rejected the activity.");
        }
    }
#endif
};

Client::Client() : impl_(std::make_unique<Impl>()) {}

Client::~Client() = default;

bool Client::setActivity(const std::string& details, const std::string& state,
                         const std::string& joinUrl, std::string& error,
                         std::optional<std::int64_t> timeStart,
                         std::optional<std::int64_t> timeEnd,
                         const std::string& largeImageUrl,
                         const std::string& largeImageText,
                         const std::string& smallImageUrl,
                         const std::string& smallImageText) {
    error.clear();
#ifndef _WIN32
    (void)details;
    (void)state;
    (void)joinUrl;
    (void)timeStart;
    (void)timeEnd;
    (void)largeImageUrl;
    (void)largeImageText;
    (void)smallImageUrl;
    (void)smallImageText;
    error = "Discord Rich Presence is only available on Windows.";
    return false;
#else
    const auto validActivityText = [](const std::string& value) {
        if (value.size() > 512) return false;
        std::size_t characters = 0;
        for (const unsigned char byte : value) {
            if ((byte & 0xc0) != 0x80 && ++characters > 128) return false;
        }
        return true;
    };
    if (!validActivityText(details) || !validActivityText(state)) {
        error = "Discord activity text must contain at most 128 characters.";
        return false;
    }
    if (!validActivityText(largeImageText) || !validActivityText(smallImageText)) {
        error = "Discord activity image text must contain at most 128 characters.";
        return false;
    }
    constexpr std::int64_t kMaximumTimestamp = 253402300799LL;
    if ((timeStart && (*timeStart < 0 || *timeStart > kMaximumTimestamp)) ||
        (timeEnd && (*timeEnd < 0 || *timeEnd > kMaximumTimestamp))) {
        error = "Discord activity timestamps are outside the supported range.";
        return false;
    }
    if (!joinUrl.empty() &&
        (joinUrl.size() > 2048 ||
         joinUrl.rfind("https://y4hrware.vercel.app/join?", 0) != 0)) {
        error = "The direct invite URL is invalid.";
        return false;
    }
    const auto validImageUrl = [](const std::string& value) {
        if (value.empty()) return true;
        if (value.size() > 2048 || value.rfind("https://", 0) != 0) return false;
        const auto pathStart = value.find('/', 8);
        if (pathStart == std::string::npos || pathStart == 8) return false;
        const std::string host = value.substr(8, pathStart - 8);
        return host.size() > 11 && host.find_first_of("@:\\/?#") == std::string::npos &&
            host.compare(host.size() - 11, 11, ".rbxcdn.com") == 0;
    };
    if (!validImageUrl(largeImageUrl) || !validImageUrl(smallImageUrl)) {
        error = "Discord activity images must use HTTPS Roblox CDN URLs.";
        return false;
    }

    nlohmann::json activity{
        {"details", details},
        {"state", state}
    };
    if (!largeImageUrl.empty() || !largeImageText.empty() ||
        !smallImageUrl.empty() || !smallImageText.empty()) {
        activity["assets"] = nlohmann::json::object();
        if (!largeImageUrl.empty()) activity["assets"]["large_image"] = largeImageUrl;
        if (!largeImageText.empty()) activity["assets"]["large_text"] = largeImageText;
        if (!smallImageUrl.empty()) activity["assets"]["small_image"] = smallImageUrl;
        if (!smallImageText.empty()) activity["assets"]["small_text"] = smallImageText;
    }
    if (timeStart || timeEnd) {
        activity["timestamps"] = nlohmann::json::object();
        if (timeStart) activity["timestamps"]["start"] = *timeStart * 1000;
        if (timeEnd) activity["timestamps"]["end"] = *timeEnd * 1000;
    }
    if (!joinUrl.empty()) {
        activity["buttons"] = nlohmann::json::array({
            {{"label", "Join my Roblox server"}, {"url", joinUrl}}
        });
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);
    try {
        impl_->update(activity);
        return true;
    } catch (const std::exception& exception) {
        impl_->disconnect();
        error = exception.what();
        return false;
    }
#endif
}

bool Client::clearActivity(std::string& error) {
    error.clear();
#ifndef _WIN32
    error = "Discord Rich Presence is only available on Windows.";
    return false;
#else
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->pipe == INVALID_HANDLE_VALUE) return true;
    try {
        impl_->update(nullptr);
        return true;
    } catch (const std::exception& exception) {
        impl_->disconnect();
        error = exception.what();
        return false;
    }
#endif
}

} // namespace y4hr::discord
