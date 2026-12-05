#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#if defined(_MSC_VER)
#define Y4H_NOINLINE __declspec(noinline)
#else
#define Y4H_NOINLINE __attribute__((noinline))
#endif

namespace y4h {

template <std::uint8_t Key, std::size_t Size>
class encrypted_literal {
public:
    constexpr explicit encrypted_literal(const char (&plain)[Size]) : bytes_{} {
        for (std::size_t index = 0; index < Size; ++index) {
            const auto stream = static_cast<std::uint8_t>(
                Key + static_cast<std::uint8_t>(index * 37u));
            bytes_[index] = static_cast<std::uint8_t>(plain[index]) ^ stream;
        }
    }

    Y4H_NOINLINE std::string decrypt() const {
        std::string plain(Size - 1, '\0');
        volatile std::uint8_t runtimeKey = Key;
        for (std::size_t index = 0; index + 1 < Size; ++index) {
            const auto stream = static_cast<std::uint8_t>(
                runtimeKey + static_cast<std::uint8_t>(index * 37u));
            plain[index] = static_cast<char>(bytes_[index] ^ stream);
        }
        return plain;
    }

private:
    std::array<std::uint8_t, Size> bytes_;
};

template <std::uint8_t Key, std::size_t Size>
constexpr encrypted_literal<Key, Size> encrypt(const char (&plain)[Size]) {
    return encrypted_literal<Key, Size>(plain);
}

} // namespace y4h

#define Y4H_OBF_KEY static_cast<std::uint8_t>(((__LINE__ * 17u + __COUNTER__ * 29u) % 251u) + 1u)
#define Y4H_OBF_IMPL(text, key) ([]() -> std::string { \
    static constexpr auto encrypted = ::y4h::encrypt<key>(text); \
    return encrypted.decrypt(); \
}())
#define Y4H_OBF(text) Y4H_OBF_IMPL(text, Y4H_OBF_KEY)
