#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace y4h_update_security {

inline bool parseSemanticVersion(const std::string& value,
    std::array<std::uint64_t, 3>& components) {
    size_t start = 0;
    for (size_t index = 0; index < components.size(); ++index) {
        const size_t end = value.find('.', start);
        if ((index < 2 && end == std::string::npos) ||
            (index == 2 && end != std::string::npos)) return false;
        const size_t length = (end == std::string::npos ? value.size() : end) - start;
        if (length == 0 || (length > 1 && value[start] == '0')) return false;
        std::uint64_t component = 0;
        for (size_t offset = start; offset < start + length; ++offset) {
            const unsigned char character = static_cast<unsigned char>(value[offset]);
            if (!std::isdigit(character)) return false;
            const unsigned digit = character - '0';
            if (component > ((std::numeric_limits<std::uint64_t>::max)() - digit) / 10)
                return false;
            component = component * 10 + digit;
        }
        components[index] = component;
        start += length + 1;
    }
    return start == value.size() + 1;
}

inline bool isSemanticVersionNewer(const std::string& remote,
    const std::string& installed) {
    std::array<std::uint64_t, 3> remoteComponents{};
    std::array<std::uint64_t, 3> installedComponents{};
    return parseSemanticVersion(remote, remoteComponents) &&
        parseSemanticVersion(installed, installedComponents) &&
        std::lexicographical_compare(installedComponents.begin(), installedComponents.end(),
            remoteComponents.begin(), remoteComponents.end());
}

inline std::string canonicalPayload(const std::string& version, const std::string& appUrl,
    const std::string& appHash, const std::string& clipUrl, const std::string& clipHash,
    const std::string& launcherVersion, const std::string& launcherUrl,
    const std::string& launcherHash, const std::string& rollbackFromVersion) {
    std::string payload =
        "version=" + version + "\n" +
        "y4hrwareExe=" + appUrl + "\n" +
        "sha256=" + appHash + "\n" +
        "clipExe=" + clipUrl + "\n" +
        "clipSha256=" + clipHash + "\n" +
        "launcherVersion=" + launcherVersion + "\n" +
        "launcherExe=" + launcherUrl + "\n" +
        "launcherSha256=" + launcherHash;
    if (!rollbackFromVersion.empty())
        payload += "\nrollbackFromVersion=" + rollbackFromVersion;
    return payload;
}

inline std::string canonicalAssetProxyPayload(const std::string& version,
    const std::string& workerUrl, const std::string& workerHash) {
    return "assetProxyVersion=" + version + "\n" +
        "assetProxyExe=" + workerUrl + "\n" +
        "assetProxySha256=" + workerHash;
}

inline std::string canonicalClipPayload(const std::string& version,
    const std::string& appUrl, const std::string& appHash) {
    return "clipVersion=" + version + "\n" +
        "clipExe=" + appUrl + "\n" +
        "clipSha256=" + appHash;
}

inline bool shouldInstallVersion(const std::string& remote, const std::string& installed,
    const std::string& installedHash = {}, const std::string& expectedHash = {}) {
    if (installedHash.size() == expectedHash.size() && !expectedHash.empty()) {
        bool matches = true;
        for (size_t index = 0; index < installedHash.size(); ++index) {
            if (std::tolower(static_cast<unsigned char>(installedHash[index])) !=
                std::tolower(static_cast<unsigned char>(expectedHash[index]))) {
                matches = false;
                break;
            }
        }
        if (matches) return false;
    }
    return isSemanticVersionNewer(remote, installed);
}

inline std::string canonicalMacroPayload(const std::string& version,
    const std::string& appUrl, const std::string& appHash) {
    return "macroVersion=" + version + "\n" +
        "macroExe=" + appUrl + "\n" +
        "macroSha256=" + appHash;
}

inline std::string canonicalProfilePayload(const std::string& id,
    const std::string& version, const std::string& appUrl, const std::string& appHash) {
    return "appId=" + id + "\n" +
        "appVersion=" + version + "\n" +
        "appExe=" + appUrl + "\n" +
        "appSha256=" + appHash;
}

inline std::vector<unsigned char> decodeBase64Url(std::string value) {
    for (char& ch : value) { if (ch == '-') ch = '+'; else if (ch == '_') ch = '/'; }
    while (value.size() % 4) value.push_back('=');
    DWORD bytes = 0;
    if (!CryptStringToBinaryA(value.c_str(), static_cast<DWORD>(value.size()),
        CRYPT_STRING_BASE64, nullptr, &bytes, nullptr, nullptr)) return {};
    std::vector<unsigned char> output(bytes);
    if (!CryptStringToBinaryA(value.c_str(), static_cast<DWORD>(value.size()),
        CRYPT_STRING_BASE64, output.data(), &bytes, nullptr, nullptr)) return {};
    output.resize(bytes);
    return output;
}

inline bool verifyManifestSignature(const std::string& payload, const std::string& algorithm,
    const std::string& encodedSignature) {
    if (algorithm != "ECDSA_P256_SHA256") return false;
    const auto signature = decodeBase64Url(encodedSignature);
    if (signature.size() != 64) return false;
    static constexpr std::array<unsigned char, 32> publicX = {
        0x91,0x1f,0xfa,0x87,0x61,0x9c,0xad,0x15,0x95,0x6e,0xef,0x1c,0xaa,0x19,0x3c,0xbc,
        0xca,0xaa,0x5c,0x47,0xeb,0x38,0x25,0x7a,0xc5,0x36,0xe0,0x2d,0x65,0x0f,0x43,0x7a };
    static constexpr std::array<unsigned char, 32> publicY = {
        0x13,0x44,0x3d,0xb8,0x12,0xff,0xb7,0x04,0xe0,0xb8,0x27,0x56,0xb9,0x46,0xfd,0xdb,
        0xc6,0xb1,0xad,0x14,0x04,0x90,0x9f,0x08,0xa0,0x25,0x06,0x49,0xa7,0xd2,0x3b,0x64 };
    BCRYPT_ALG_HANDLE sha = nullptr, ecdsa = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    DWORD objectBytes = 0, resultBytes = 0;
    std::vector<unsigned char> hashObject;
    std::array<unsigned char, 32> digest{};
    struct PublicBlob { BCRYPT_ECCKEY_BLOB header; unsigned char x[32]; unsigned char y[32]; } blob{};
    bool valid = false;
    if (BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptGetProperty(sha, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectBytes),
            sizeof(objectBytes), &resultBytes, 0) < 0) goto cleanup;
    hashObject.resize(objectBytes);
    if (BCryptCreateHash(sha, &hash, hashObject.data(), objectBytes, nullptr, 0, 0) < 0 ||
        BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(payload.data())),
            static_cast<ULONG>(payload.size()), 0) < 0 ||
        BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) goto cleanup;
    if (BCryptOpenAlgorithmProvider(&ecdsa, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) < 0) goto cleanup;
    blob.header.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    blob.header.cbKey = 32;
    std::copy(publicX.begin(), publicX.end(), blob.x);
    std::copy(publicY.begin(), publicY.end(), blob.y);
    if (BCryptImportKeyPair(ecdsa, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key,
        reinterpret_cast<PUCHAR>(&blob), sizeof(blob), 0) < 0) goto cleanup;
    valid = BCryptVerifySignature(key, nullptr, digest.data(), static_cast<ULONG>(digest.size()),
        const_cast<PUCHAR>(signature.data()), static_cast<ULONG>(signature.size()), 0) >= 0;
cleanup:
    if (key) BCryptDestroyKey(key);
    if (hash) BCryptDestroyHash(hash);
    if (ecdsa) BCryptCloseAlgorithmProvider(ecdsa, 0);
    if (sha) BCryptCloseAlgorithmProvider(sha, 0);
    return valid;
}

inline bool validAssetProxyManifest(const std::string& version,
    const std::string& workerUrl, const std::string& workerHash,
    const std::string& algorithm, const std::string& signature) {
    return workerUrl == "https://y4hrware.vercel.app/updates/y4hrware-asset-proxy.exe" &&
        workerHash.size() == 64 &&
        std::all_of(workerHash.begin(), workerHash.end(), [](unsigned char value) {
            return std::isxdigit(value) != 0;
        }) &&
        verifyManifestSignature(canonicalAssetProxyPayload(version, workerUrl, workerHash),
                                algorithm, signature);
}

inline bool validClipManifest(const std::string& version, const std::string& appUrl,
    const std::string& appHash, const std::string& algorithm,
    const std::string& signature) {
    std::array<std::uint64_t, 3> parsedVersion{};
    return parseSemanticVersion(version, parsedVersion) &&
        appUrl == "https://y4hrware.vercel.app/updates/y4hrware-clip.exe" &&
        appHash.size() == 64 &&
        std::all_of(appHash.begin(), appHash.end(), [](unsigned char value) {
            return std::isxdigit(value) != 0;
        }) &&
        verifyManifestSignature(canonicalClipPayload(version, appUrl, appHash),
                                algorithm, signature);
}

inline bool validMacroManifest(const std::string& version, const std::string& appUrl,
    const std::string& appHash, const std::string& algorithm,
    const std::string& signature) {
    std::array<std::uint64_t, 3> parsedVersion{};
    return parseSemanticVersion(version, parsedVersion) &&
        appUrl == "https://y4hrware.vercel.app/updates/y4hrware-macro.exe" &&
        appHash.size() == 64 &&
        std::all_of(appHash.begin(), appHash.end(), [](unsigned char value) {
            return std::isxdigit(value) != 0;
        }) &&
        verifyManifestSignature(canonicalMacroPayload(version, appUrl, appHash),
                                algorithm, signature);
}

inline bool isValidProfileAssetName(const std::string& assetName) {
    const size_t extension = assetName.size() >= 4 ? assetName.size() - 4 : std::string::npos;
    return extension != std::string::npos && extension > 0 &&
        assetName.compare(extension, 4, ".exe") == 0 && std::all_of(
        assetName.begin(), assetName.begin() + extension, [](unsigned char value) {
            return std::islower(value) || std::isdigit(value) || value == '-';
        });
}

inline bool validProfileManifest(const std::string& id, const std::string& assetName,
    const std::string& version, const std::string& appUrl, const std::string& appHash,
    const std::string& algorithm, const std::string& signature) {
    std::array<std::uint64_t, 3> parsedVersion{};
    const bool validId = !id.empty() && std::all_of(id.begin(), id.end(), [](unsigned char value) {
        return std::islower(value) || std::isdigit(value) || value == '-';
    });
    return validId && isValidProfileAssetName(assetName) &&
        parseSemanticVersion(version, parsedVersion) &&
        appUrl == std::string("https://y4hrware.vercel.app/updates/") + assetName &&
        appHash.size() == 64 &&
        std::all_of(appHash.begin(), appHash.end(), [](unsigned char value) {
            return std::isxdigit(value) != 0;
        }) &&
        verifyManifestSignature(canonicalProfilePayload(id, version, appUrl, appHash),
                                algorithm, signature);
}

} // namespace y4h_update_security
#endif
