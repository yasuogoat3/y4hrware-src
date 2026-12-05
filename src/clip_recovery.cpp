#include "clip_recovery.hpp"

#include <chrono>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace y4h::clips {
namespace {
bool checkCompleteMp4(const std::filesystem::path& path) {
    std::error_code ec;
    const std::uint64_t fileSize = std::filesystem::file_size(path, ec);
    if (ec || fileSize < 8) return false;
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;

    bool hasFileType = false;
    bool hasMovieIndex = false;
    bool hasMediaData = false;
    std::uint64_t offset = 0;
    while (offset + 8 <= fileSize) {
        unsigned char header[16]{};
        input.read(reinterpret_cast<char*>(header), 8);
        if (input.gcount() != 8) return false;
        std::uint64_t boxSize =
            (static_cast<std::uint64_t>(header[0]) << 24) |
            (static_cast<std::uint64_t>(header[1]) << 16) |
            (static_cast<std::uint64_t>(header[2]) << 8) |
            static_cast<std::uint64_t>(header[3]);
        std::uint64_t headerSize = 8;
        if (boxSize == 1) {
            input.read(reinterpret_cast<char*>(header + 8), 8);
            if (input.gcount() != 8) return false;
            boxSize = 0;
            for (int index = 8; index < 16; ++index)
                boxSize = (boxSize << 8) | header[index];
            headerSize = 16;
        } else if (boxSize == 0) {
            boxSize = fileSize - offset;
        }
        if (boxSize < headerSize || boxSize > fileSize - offset) return false;

        const std::string type(reinterpret_cast<const char*>(header + 4), 4);
        hasFileType = hasFileType || type == "ftyp";
        hasMovieIndex = hasMovieIndex || type == "moov";
        hasMediaData = hasMediaData || (type == "mdat" && boxSize > headerSize);
        offset += boxSize;
        if (offset < fileSize) input.seekg(static_cast<std::streamoff>(offset));
        if (!input && offset < fileSize) return false;
    }
    return offset == fileSize && hasFileType && hasMovieIndex && hasMediaData;
}
}

bool isCompleteMp4(const std::filesystem::path& path) {
    return checkCompleteMp4(path);
}

AbandonedBuffer preserveAbandonedBuffer(const std::filesystem::path& bufferPath,
                                        const std::filesystem::path& clipsRoot) {
    AbandonedBuffer result;
    std::error_code ec;
    result.found = std::filesystem::exists(bufferPath, ec);
    if (ec) throw std::runtime_error("Could not inspect the previous replay buffer: " + ec.message());
    if (!result.found) return result;

    result.indexedMp4 = checkCompleteMp4(bufferPath);
    const std::filesystem::path recoveryFolder = clipsRoot / "Recovery";
    std::filesystem::create_directories(recoveryFolder, ec);
    if (ec) throw std::runtime_error("Could not create the replay Recovery folder: " + ec.message());

    const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::filesystem::path destination =
        recoveryFolder / ("Interrupted replay " + std::to_string(timestamp) + ".mp4");
    for (int suffix = 1; std::filesystem::exists(destination, ec); ++suffix) {
        if (ec) throw std::runtime_error("Could not inspect the replay Recovery folder: " + ec.message());
        destination = recoveryFolder / ("Interrupted replay " + std::to_string(timestamp) +
            " (" + std::to_string(suffix) + ").mp4");
    }
    if (ec) throw std::runtime_error("Could not inspect the replay Recovery folder: " + ec.message());
    std::filesystem::rename(bufferPath, destination, ec);
    if (ec) throw std::runtime_error("Could not preserve the previous replay buffer: " + ec.message());
    return result;
}
}
