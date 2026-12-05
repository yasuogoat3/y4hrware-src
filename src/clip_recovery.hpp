#pragma once

#include <filesystem>

namespace y4h::clips {
struct AbandonedBuffer {
    bool found = false;
    bool indexedMp4 = false;
};

bool isCompleteMp4(const std::filesystem::path& path);
AbandonedBuffer preserveAbandonedBuffer(const std::filesystem::path& bufferPath,
                                        const std::filesystem::path& clipsRoot);
}
