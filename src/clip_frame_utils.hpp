#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace y4h::clips {

inline bool copyPitchedBgraToContiguous(const std::uint8_t* source, std::size_t sourcePitch,
                                       std::size_t width, std::size_t height,
                                       std::vector<std::uint8_t>& destination) {
    if (!source || width == 0 || height == 0 ||
        width > std::numeric_limits<std::size_t>::max() / 4) return false;
    const std::size_t rowBytes = width * 4;
    if (sourcePitch < rowBytes ||
        height > std::numeric_limits<std::size_t>::max() / rowBytes) return false;
    destination.resize(rowBytes * height);
    for (std::size_t row = 0; row < height; ++row) {
        std::copy_n(source + row * sourcePitch, rowBytes,
                    destination.data() + row * rowBytes);
    }
    return true;
}

inline bool convertPitchedNv12ToBgra(const std::uint8_t* source, std::size_t sourceLength,
                                    std::size_t sourcePitch, std::size_t width,
                                    std::size_t height, std::size_t alignedHeight,
                                    std::vector<std::uint8_t>& destination) {
    if (!source || width == 0 || height == 0 || (width & 1) != 0 ||
        (height & 1) != 0 || sourcePitch < width || alignedHeight < height ||
        alignedHeight > std::numeric_limits<std::size_t>::max() / 3) return false;
    const std::size_t totalRows = alignedHeight + alignedHeight / 2;
    if (totalRows > std::numeric_limits<std::size_t>::max() / sourcePitch ||
        totalRows * sourcePitch > sourceLength ||
        height > std::numeric_limits<std::size_t>::max() / (width * 4)) return false;
    const std::size_t uvOffset = sourcePitch * alignedHeight;
    destination.resize(width * height * 4);
    for (std::size_t y = 0; y < height; ++y) {
        const auto* yRow = source + y * sourcePitch;
        const auto* uvRow = source + uvOffset + (y / 2) * sourcePitch;
        for (std::size_t x = 0; x < width; ++x) {
            const double luminance = (std::max)(0.0, static_cast<double>(yRow[x]) - 16.0) * 1.164383;
            const double u = static_cast<double>(uvRow[x & ~std::size_t(1)]) - 128.0;
            const double v = static_cast<double>(uvRow[(x & ~std::size_t(1)) + 1]) - 128.0;
            const auto clamp = [](double value) {
                return static_cast<std::uint8_t>(std::clamp(value, 0.0, 255.0));
            };
            const std::size_t outputOffset = (y * width + x) * 4;
            destination[outputOffset] = clamp(luminance + 2.112402 * u);
            destination[outputOffset + 1] = clamp(luminance - 0.213249 * u - 0.532909 * v);
            destination[outputOffset + 2] = clamp(luminance + 1.792741 * v);
            destination[outputOffset + 3] = 255;
        }
    }
    return true;
}

} // namespace y4h::clips
