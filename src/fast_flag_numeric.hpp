#pragma once

#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace y4h {

struct FastFlagNumericValue {
    int64_t integer = 0;
    float floating = 0.0f;
    bool isFloat = false;
};

inline bool parseFastFlagNumericValue(const std::string& rawValue,
                                     FastFlagNumericValue& result) {
    size_t first = 0;
    size_t last = rawValue.size();
    while (first < last && std::isspace(static_cast<unsigned char>(rawValue[first]))) ++first;
    while (last > first && std::isspace(static_cast<unsigned char>(rawValue[last - 1]))) --last;
    if (first == last) return false;

    const std::string value = rawValue.substr(first, last - first);
    const bool hasFloatSyntax = value.find_first_of(".eE") != std::string::npos;
    char* end = nullptr;
    errno = 0;

    if (hasFloatSyntax) {
        const float parsed = std::strtof(value.c_str(), &end);
        if (end == value.c_str() || *end != '\0' || errno == ERANGE || !std::isfinite(parsed)) {
            return false;
        }
        result.floating = parsed;
        result.isFloat = true;
        return true;
    }

    const long long parsed = std::strtoll(value.c_str(), &end, 10);
    if (end == value.c_str() || *end != '\0' || errno == ERANGE) return false;
    result.integer = static_cast<int64_t>(parsed);
    result.isFloat = false;
    return true;
}

} // namespace y4h
