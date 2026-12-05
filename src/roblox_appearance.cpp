#include "roblox_appearance.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <unordered_set>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;
using nlohmann::json;

namespace y4hr::appearance {
namespace {

constexpr std::size_t kMaxFontBytes = 20U * 1024U * 1024U;
constexpr std::size_t kMaxCursorBytes = 4U * 1024U * 1024U;
constexpr std::size_t kMaxDeathSoundBytes = 20U * 1024U * 1024U;
std::atomic<unsigned long long> g_temporaryFileSequence{0};

std::string lowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

std::string kindKey(const std::string& kind) {
    if (kind != "font" && kind != "cursor" && kind != "deathSound" &&
        kind != "animationR6" && kind != "animationR15") {
        throw std::runtime_error("Choose a font, cursor, death sound, or animation set.");
    }
    return kind;
}

std::string versionKey(const fs::path& directory) {
    std::wstring normalized = fs::absolute(directory).lexically_normal().wstring();
    std::uint64_t hash = 14695981039346656037ULL;
    for (wchar_t character : normalized) {
        const auto lower = static_cast<std::uint32_t>(std::towlower(character));
        for (unsigned int shift = 0; shift < 32; shift += 8) {
            hash ^= static_cast<unsigned char>((lower >> shift) & 0xff);
            hash *= 1099511628211ULL;
        }
    }
    std::ostringstream suffix;
    suffix << std::hex << std::setw(16) << std::setfill('0') << hash;
    return directory.filename().u8string() + "-" + suffix.str();
}

bool isSafeRelativePath(const std::string& kind, const fs::path& relative) {
    if (relative.empty() || relative.is_absolute()) return false;
    for (const auto& component : relative) {
        if (component == "." || component == "..") return false;
    }
    const std::string value = relative.generic_u8string();
    if (kind == "font") {
        const fs::path parent = relative.parent_path();
        const std::string extension = lowerAscii(relative.extension().string());
        return parent == fs::path("content/fonts") &&
               (extension == ".ttf" || extension == ".otf") &&
               relative.filename() != "." && relative.filename() != "..";
    }
    if (kind == "deathSound") return value == "content/sounds/ouch.ogg";
    if (kind == "animationR6") {
        return value == "content/avatar/animations/humanoidR6AnimateChildren.rbxm";
    }
    if (kind == "animationR15") {
        return value == "content/avatar/animations/humanoidR15AnimateChildren.rbxm";
    }
    return value == "content/textures/Cursors/KeyboardMouse/ArrowCursor.png" ||
           value == "content/textures/Cursors/KeyboardMouse/ArrowFarCursor.png";
}

std::vector<fs::path> findTargets(const std::string& kind, const fs::path& versionDirectory) {
    std::vector<fs::path> targets;
    if (kind == "font") {
        const fs::path fonts = versionDirectory / "content" / "fonts";
        std::error_code ec;
        if (!fs::is_directory(fonts, ec)) return targets;
        for (const auto& entry : fs::directory_iterator(fonts, ec)) {
            if (ec) throw fs::filesystem_error("Unable to scan Roblox fonts", fonts, ec);
            const fs::path path = entry.path();
            const auto status = entry.symlink_status(ec);
            if (ec) throw fs::filesystem_error("Unable to inspect a Roblox font", path, ec);
            if (!fs::is_regular_file(status)) continue;
            const std::string extension = lowerAscii(path.extension().string());
            if (extension != ".ttf" && extension != ".otf") continue;
            const std::string lowerName = lowerAscii(path.filename().string());
            if (lowerName.rfind("noto", 0) == 0 ||
                lowerName == "robloxemoji.ttf" || lowerName == "twemojimozilla.ttf") continue;
            targets.push_back(path);
        }
        std::sort(targets.begin(), targets.end());
        return targets;
    }
    if (kind == "deathSound") {
        const fs::path path = versionDirectory / "content" / "sounds" / "ouch.ogg";
        std::error_code ec;
        const auto status = fs::symlink_status(path, ec);
        if (!ec && fs::is_regular_file(status)) targets.push_back(path);
        else if (ec != std::errc::no_such_file_or_directory) {
            throw fs::filesystem_error("Unable to inspect the Roblox death sound", path, ec);
        }
        return targets;
    }
    if (kind == "animationR6" || kind == "animationR15") {
        const wchar_t* assetName = kind == "animationR6"
            ? L"humanoidR6AnimateChildren.rbxm"
            : L"humanoidR15AnimateChildren.rbxm";
        const fs::path path = versionDirectory / "content" / "avatar" / "animations" / assetName;
        std::error_code ec;
        const auto status = fs::symlink_status(path, ec);
        if (!ec && fs::is_regular_file(status)) targets.push_back(path);
        else if (ec != std::errc::no_such_file_or_directory) {
            throw fs::filesystem_error("Unable to inspect a Roblox animation asset", path, ec);
        }
        return targets;
    }

    const fs::path cursors = versionDirectory / "content" / "textures" / "Cursors" / "KeyboardMouse";
    for (const char* name : {"ArrowCursor.png", "ArrowFarCursor.png"}) {
        const fs::path path = cursors / name;
        std::error_code ec;
        const auto status = fs::symlink_status(path, ec);
        if (!ec && fs::is_regular_file(status)) targets.push_back(path);
        else if (ec != std::errc::no_such_file_or_directory) {
            throw fs::filesystem_error("Unable to inspect a Roblox cursor", path, ec);
        }
    }
    return targets;
}

fs::path backupVersionDirectory(const fs::path& backupRoot, const fs::path& versionDirectory) {
    return backupRoot / versionKey(versionDirectory);
}

fs::path manifestPath(const fs::path& backupVersionDirectory, const std::string& kind) {
    return backupVersionDirectory / (kind + "-backup.json");
}

fs::path statePath(const fs::path& backupVersionDirectory) {
    return backupVersionDirectory / "state.json";
}

void writeAtomically(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) throw fs::filesystem_error("Unable to create a Roblox appearance backup folder", path.parent_path(), ec);

    const auto sequence = g_temporaryFileSequence.fetch_add(1);
#ifdef _WIN32
    const auto processId = static_cast<unsigned long>(GetCurrentProcessId());
#else
    const auto processId = static_cast<unsigned long>(sequence);
#endif
    const fs::path temporary = path.parent_path() /
        (path.filename().u8string() + ".y4h-tmp-" + std::to_string(processId) + "-" +
         std::to_string(sequence));
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error("Unable to create a temporary Roblox appearance file.");
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        output.flush();
        if (!output) {
            output.close();
            fs::remove(temporary, ec);
            throw std::runtime_error("Unable to write a Roblox appearance file.");
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD error = GetLastError();
        fs::remove(temporary, ec);
        throw std::system_error(static_cast<int>(error), std::system_category(),
                                "Unable to replace a Roblox appearance file");
    }
#else
    fs::rename(temporary, path, ec);
    if (ec) {
        fs::remove(temporary);
        throw fs::filesystem_error("Unable to replace a Roblox appearance file", temporary, path, ec);
    }
#endif
}

std::vector<std::uint8_t> readBytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw fs::filesystem_error("Unable to read a Roblox appearance file", path,
                                           std::make_error_code(std::errc::io_error));
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size < 0) throw std::runtime_error("Unable to determine a Roblox appearance file size.");
    input.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!bytes.empty()) input.read(reinterpret_cast<char*>(bytes.data()), size);
    if (!input && !bytes.empty()) throw std::runtime_error("Unable to read a Roblox appearance file.");
    return bytes;
}

void writeJsonAtomically(const fs::path& path, const json& value) {
    const std::string serialized = value.dump(2);
    writeAtomically(path, std::vector<std::uint8_t>(serialized.begin(), serialized.end()));
}

json readJson(const fs::path& path, const json& fallback) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        if (ec) throw fs::filesystem_error("Unable to inspect Roblox appearance backup metadata", path, ec);
        return fallback;
    }
    try {
        return json::parse(readBytes(path));
    } catch (const std::exception& error) {
        throw std::runtime_error("Roblox appearance backup metadata is invalid: " + std::string(error.what()));
    }
}

fs::path originalPath(const fs::path& backupDirectory, const fs::path& relative) {
    return backupDirectory / "originals" / relative;
}

std::uint32_t readBigEndian32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return (static_cast<std::uint32_t>(bytes[offset]) << 24) |
        (static_cast<std::uint32_t>(bytes[offset + 1]) << 16) |
        (static_cast<std::uint32_t>(bytes[offset + 2]) << 8) | bytes[offset + 3];
}

bool hasValidPngChunks(const std::vector<std::uint8_t>& bytes) {
    std::size_t offset = 8;
    bool firstChunk = true;
    bool hasImageData = false;
    while (offset < bytes.size()) {
        if (bytes.size() - offset < 12) return false;
        const std::uint32_t chunkLength = readBigEndian32(bytes, offset);
        const std::size_t chunkSize = static_cast<std::size_t>(chunkLength);
        if (chunkSize > bytes.size() - offset - 12) return false;
        const std::size_t typeOffset = offset + 4;
        const std::size_t crcOffset = typeOffset + 4 + chunkSize;
        if (firstChunk && (chunkLength != 13 || bytes[typeOffset] != 'I' ||
                           bytes[typeOffset + 1] != 'H' || bytes[typeOffset + 2] != 'D' ||
                           bytes[typeOffset + 3] != 'R')) return false;
        firstChunk = false;

        std::uint32_t crc = 0xffffffffU;
        for (std::size_t index = typeOffset; index < crcOffset; ++index) {
            crc ^= bytes[index];
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
            }
        }
        crc ^= 0xffffffffU;
        if (crc != readBigEndian32(bytes, crcOffset)) return false;

        const bool isImageData = bytes[typeOffset] == 'I' && bytes[typeOffset + 1] == 'D' &&
            bytes[typeOffset + 2] == 'A' && bytes[typeOffset + 3] == 'T';
        const bool isEnd = bytes[typeOffset] == 'I' && bytes[typeOffset + 1] == 'E' &&
            bytes[typeOffset + 2] == 'N' && bytes[typeOffset + 3] == 'D';
        hasImageData = hasImageData || isImageData;
        offset = crcOffset + 4;
        if (isEnd) return chunkLength == 0 && hasImageData && offset == bytes.size();
    }
    return false;
}

std::vector<fs::path> readManifest(const fs::path& path, const std::string& kind) {
    const json manifest = readJson(path, json::object());
    if (manifest.empty()) return {};
    if (!manifest.is_object() || manifest.value("kind", std::string{}) != kind ||
        !manifest.contains("files") || !manifest["files"].is_array()) {
        throw std::runtime_error("Roblox appearance backup manifest is invalid.");
    }
    std::vector<fs::path> result;
    std::unordered_set<fs::path> seenPaths;
    seenPaths.reserve(manifest["files"].size());
    for (const auto& value : manifest["files"]) {
        if (!value.is_string()) throw std::runtime_error("Roblox appearance backup manifest contains an invalid path.");
        const fs::path relative = fs::u8path(value.get<std::string>());
        if (!isSafeRelativePath(kind, relative)) {
            throw std::runtime_error("Roblox appearance backup manifest contains an unsafe path.");
        }
        if (!seenPaths.insert(relative).second) {
            throw std::runtime_error("Roblox appearance backup manifest contains duplicate paths.");
        }
        result.push_back(relative);
    }
    return result;
}

void ensureBackup(const std::string& kind, const fs::path& versionDirectory,
                  const fs::path& backupDirectory, const std::vector<fs::path>& targets) {
    const fs::path manifest = manifestPath(backupDirectory, kind);
    const bool existed = fs::exists(manifest);
    std::vector<fs::path> backedUp = readManifest(manifest, kind);
    const std::size_t originalManifestSize = backedUp.size();
    std::unordered_set<fs::path> backedUpPaths(backedUp.begin(), backedUp.end());
    backedUpPaths.reserve(backedUp.size() + targets.size());
    for (const auto& target : targets) {
        const fs::path relative = target.lexically_relative(versionDirectory);
        if (!isSafeRelativePath(kind, relative)) {
            throw std::runtime_error("A Roblox appearance file resolved outside its expected folder.");
        }
        if (backedUpPaths.count(relative)) {
            const fs::path saved = originalPath(backupDirectory, relative);
            std::error_code ec;
            if (!fs::is_regular_file(saved, ec) || ec) {
                throw std::runtime_error("A saved original is missing; Y4hrware will not overwrite this backup.");
            }
            continue;
        }

        const fs::path saved = originalPath(backupDirectory, relative);
        std::error_code ec;
        fs::create_directories(saved.parent_path(), ec);
        if (ec) throw fs::filesystem_error("Unable to create the original-file backup folder", saved.parent_path(), ec);
        if (!fs::copy_file(target, saved, fs::copy_options::none, ec)) {
            if (ec) throw fs::filesystem_error("Unable to save a Roblox original", target, saved, ec);
            throw std::runtime_error("Unable to save a Roblox original without replacing an existing backup.");
        }
        backedUp.push_back(relative);
        backedUpPaths.insert(relative);
    }
    if (!existed || backedUp.size() != originalManifestSize) {
        json files = json::array();
        for (const auto& relative : backedUp) files.push_back(relative.generic_u8string());
        writeJsonAtomically(manifest, json{{"kind", kind}, {"files", std::move(files)}});
    }
}

struct Plan {
    fs::path versionDirectory;
    fs::path backupDirectory;
    std::vector<fs::path> targets;
};

std::vector<Plan> makePlans(const std::string& kind,
                            const std::vector<fs::path>& versionDirectories,
                            const fs::path& backupRoot, bool onlyApplied) {
    std::vector<Plan> plans;
    plans.reserve(versionDirectories.size());
    for (const auto& version : versionDirectories) {
        std::error_code ec;
        if (!fs::is_regular_file(version / "RobloxPlayerBeta.exe", ec) || ec) continue;
        const fs::path backupDirectory = backupVersionDirectory(backupRoot, version);
        const json state = readJson(statePath(backupDirectory), json::object());
        const bool applied = state.contains(kind) && state[kind].is_object() &&
            state[kind].value("applied", false);
        if (onlyApplied && !applied) continue;
        std::vector<fs::path> targets;
        if (onlyApplied) {
            const fs::path manifest = manifestPath(backupDirectory, kind);
            if (!fs::exists(manifest, ec) || ec) {
                throw std::runtime_error("A Roblox appearance backup is missing; no files were changed.");
            }
            const auto backedUp = readManifest(manifest, kind);
            if (backedUp.empty()) {
                throw std::runtime_error("A Roblox appearance backup is empty; no files were changed.");
            }
            for (const auto& relative : backedUp) {
                const fs::path target = version / relative;
                if (!fs::is_regular_file(target, ec) || ec) {
                    throw fs::filesystem_error("A Roblox file needed for restoration is missing", target, ec);
                }
                targets.push_back(target);
                ec.clear();
            }
        } else {
            targets = findTargets(kind, version);
        }
        if (!targets.empty()) plans.push_back({version, backupDirectory, std::move(targets)});
    }
    return plans;
}

json loadState(const fs::path& backupDirectory) {
    return readJson(statePath(backupDirectory), json::object());
}

struct PreviousState {
    bool existed = false;
    std::vector<std::uint8_t> bytes;
};

PreviousState snapshotState(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        if (ec) throw fs::filesystem_error("Unable to inspect Roblox appearance state", path, ec);
        return {};
    }
    return {true, readBytes(path)};
}

void restoreSnapshots(const std::vector<std::pair<fs::path, std::vector<std::uint8_t>>>& fileSnapshots,
                      const std::vector<std::pair<fs::path, PreviousState>>& stateSnapshots,
                      std::string& rollbackErrors) {
    for (auto it = fileSnapshots.rbegin(); it != fileSnapshots.rend(); ++it) {
        try {
            writeAtomically(it->first, it->second);
        } catch (const std::exception& error) {
            rollbackErrors += "\nRollback could not restore " + it->first.u8string() + ": " + error.what();
        }
    }
    for (auto it = stateSnapshots.rbegin(); it != stateSnapshots.rend(); ++it) {
        try {
            if (it->second.existed) writeAtomically(it->first, it->second.bytes);
            else {
                std::error_code ec;
                fs::remove(it->first, ec);
                if (ec) throw fs::filesystem_error("Unable to remove partial Roblox appearance state", it->first, ec);
            }
        } catch (const std::exception& error) {
            rollbackErrors += "\nRollback could not restore state " + it->first.u8string() + ": " + error.what();
        }
    }
}

class OperationLock {
public:
    OperationLock() {
#ifdef _WIN32
        handle_ = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrwareRobloxAppearanceLock");
        if (!handle_) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                               "Unable to lock Roblox appearance files");
        const DWORD result = WaitForSingleObject(handle_, 30000);
        if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED) {
            const DWORD error = result == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
            CloseHandle(handle_);
            handle_ = nullptr;
            throw std::system_error(static_cast<int>(error), std::system_category(),
                                    "Timed out waiting to customize Roblox files");
        }
#else
        lock_ = std::unique_lock<std::mutex>(mutex_);
#endif
    }

    ~OperationLock() {
#ifdef _WIN32
        if (handle_) {
            ReleaseMutex(handle_);
            CloseHandle(handle_);
        }
#endif
    }

    OperationLock(const OperationLock&) = delete;
    OperationLock& operator=(const OperationLock&) = delete;

private:
#ifdef _WIN32
    HANDLE handle_ = nullptr;
#else
    static std::mutex mutex_;
    std::unique_lock<std::mutex> lock_;
#endif
};

#ifndef _WIN32
std::mutex OperationLock::mutex_;
#endif

void ensureClientClosed(bool clientRunning) {
    if (clientRunning) {
        throw std::runtime_error("Close every Roblox Player window before applying or restoring appearance files.");
    }
}

} // namespace

bool validateAsset(const std::string& kind, const std::string& fileName,
                   const std::vector<std::uint8_t>& bytes, std::string& error) {
    error.clear();
    if (fileName.empty() || fs::u8path(fileName).filename().u8string() != fileName) {
        error = "Choose a file with a valid name.";
        return false;
    }
    if (bytes.empty()) {
        error = "The selected file is empty.";
        return false;
    }
    if (kind == "font") {
        const std::string extension = lowerAscii(fs::u8path(fileName).extension().string());
        if (extension != ".ttf" && extension != ".otf") {
            error = "Choose a .ttf or .otf font file.";
            return false;
        }
        if (bytes.size() > kMaxFontBytes) {
            error = "Font files must be 20 MB or smaller.";
            return false;
        }
        const bool truetype = bytes.size() >= 12 && bytes[0] == 0x00 && bytes[1] == 0x01 &&
            bytes[2] == 0x00 && bytes[3] == 0x00;
        const bool opentype = bytes.size() >= 12 && bytes[0] == 'O' && bytes[1] == 'T' &&
            bytes[2] == 'T' && bytes[3] == 'O';
        if (!truetype && !opentype) {
            error = "This file does not contain a supported TrueType or OpenType font.";
            return false;
        }
        return true;
    }
    if (kind == "deathSound") {
        if (lowerAscii(fs::u8path(fileName).extension().string()) != ".ogg") {
            error = "Choose an Ogg Vorbis (.ogg) audio file.";
            return false;
        }
        if (bytes.size() > kMaxDeathSoundBytes) {
            error = "Death sound files must be 20 MB or smaller.";
            return false;
        }
        static constexpr std::array<std::uint8_t, 4> signature{'O', 'g', 'g', 'S'};
        const std::array<std::uint8_t, 7> vorbisSignature{
            1, 'v', 'o', 'r', 'b', 'i', 's'
        };
        const bool containsVorbisHeader = bytes.size() >= 7 &&
            std::search(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(
                (std::min)(bytes.size(), static_cast<std::size_t>(4096))),
                vorbisSignature.begin(), vorbisSignature.end()) !=
                bytes.begin() + static_cast<std::ptrdiff_t>(
                    (std::min)(bytes.size(), static_cast<std::size_t>(4096)));
        if (bytes.size() < signature.size() ||
            !std::equal(signature.begin(), signature.end(), bytes.begin()) || !containsVorbisHeader) {
            error = "This file is not a valid Ogg Vorbis audio file.";
            return false;
        }
        return true;
    }
    if (kind == "animationR6" || kind == "animationR15") {
        if (lowerAscii(fs::u8path(fileName).extension().string()) != ".rbxm") {
            error = "Choose a Roblox model file with the .rbxm extension.";
            return false;
        }
        constexpr std::size_t maxAnimationAssetBytes = 20U * 1024U * 1024U;
        static constexpr std::array<std::uint8_t, 14> binaryModelSignature{
            '<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xff, 0x0d, 0x0a, 0x1a, 0x0a
        };
        if (bytes.size() > maxAnimationAssetBytes) {
            error = "Roblox animation model files must be 20 MB or smaller.";
            return false;
        }
        if (bytes.size() < binaryModelSignature.size() ||
            !std::equal(binaryModelSignature.begin(), binaryModelSignature.end(), bytes.begin())) {
            error = "This file is not a binary Roblox model (.rbxm).";
            return false;
        }
        return true;
    }
    if (kind != "cursor") {
        error = "Choose a font, cursor, death sound, or animation set.";
        return false;
    }
    if (lowerAscii(fs::u8path(fileName).extension().string()) != ".png") {
        error = "Choose a .png cursor image.";
        return false;
    }
    if (bytes.size() > kMaxCursorBytes) {
        error = "Cursor images must be 4 MB or smaller.";
        return false;
    }
    static constexpr std::array<std::uint8_t, 8> signature{
        0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a
    };
    if (bytes.size() < 33 || !std::equal(signature.begin(), signature.end(), bytes.begin()) ||
        bytes[12] != 'I' || bytes[13] != 'H' || bytes[14] != 'D' || bytes[15] != 'R') {
        error = "This file is not a valid PNG cursor image.";
        return false;
    }
    const std::uint32_t width = (static_cast<std::uint32_t>(bytes[16]) << 24) |
        (static_cast<std::uint32_t>(bytes[17]) << 16) |
        (static_cast<std::uint32_t>(bytes[18]) << 8) | bytes[19];
    const std::uint32_t height = (static_cast<std::uint32_t>(bytes[20]) << 24) |
        (static_cast<std::uint32_t>(bytes[21]) << 16) |
        (static_cast<std::uint32_t>(bytes[22]) << 8) | bytes[23];
    const std::uint8_t bitDepth = bytes[24];
    const std::uint8_t colorType = bytes[25];
    const bool validDepth =
        (colorType == 0 && (bitDepth == 1 || bitDepth == 2 || bitDepth == 4 || bitDepth == 8 || bitDepth == 16)) ||
        (colorType == 2 && (bitDepth == 8 || bitDepth == 16)) ||
        (colorType == 3 && (bitDepth == 1 || bitDepth == 2 || bitDepth == 4 || bitDepth == 8)) ||
        (colorType == 4 && (bitDepth == 8 || bitDepth == 16)) ||
        (colorType == 6 && (bitDepth == 8 || bitDepth == 16));
    if (width == 0 || height == 0 || width > 512 || height > 512 || !validDepth ||
        bytes[26] != 0 || bytes[27] != 0 || bytes[28] > 1 || !hasValidPngChunks(bytes)) {
        error = "Choose a valid PNG cursor image no larger than 512 × 512 pixels.";
        return false;
    }
    return true;
}

std::string buildStatusJson(const std::vector<fs::path>& versionDirectories,
                            const fs::path& backupRoot, bool clientRunning) {
    json result{{"success", true}, {"clientRunning", clientRunning}, {"versions", json::array()}};
    for (const auto& version : versionDirectories) {
        std::error_code ec;
        if (!fs::is_regular_file(version / "RobloxPlayerBeta.exe", ec) || ec) continue;
        const fs::path backupDirectory = backupVersionDirectory(backupRoot, version);
        const json state = loadState(backupDirectory);
        json versionJson{
            {"id", version.filename().u8string()},
            {"font", {{"applied", false}, {"name", ""}, {"files", 0}}},
            {"cursor", {{"applied", false}, {"name", ""}, {"files", 0}}},
            {"deathSound", {{"applied", false}, {"name", ""}, {"files", 0}}},
            {"animationR6", {{"applied", false}, {"name", ""}, {"files", 0}}},
            {"animationR15", {{"applied", false}, {"name", ""}, {"files", 0}}}
        };
        for (const char* kind : {"font", "cursor", "deathSound", "animationR6", "animationR15"}) {
            const auto it = state.find(kind);
            if (it != state.end()) {
                if (!it->is_object()) throw std::runtime_error("Roblox appearance state is invalid.");
                versionJson[kind] = {
                    {"applied", it->value("applied", false)},
                    {"name", it->value("name", std::string{})},
                    {"files", it->value("files", 0)}
                };
            }
            versionJson[kind]["backedUp"] = fs::exists(manifestPath(backupDirectory, kind), ec);
            if (ec) throw fs::filesystem_error("Unable to inspect Roblox appearance backups", backupDirectory, ec);
        }
        versionJson["path"] = version.u8string();
        result["versions"].push_back(std::move(versionJson));
    }
    return result.dump();
}

OperationResult apply(const std::string& requestedKind, const std::string& fileName,
                      const std::vector<std::uint8_t>& bytes,
                      const std::vector<fs::path>& versionDirectories,
                      const fs::path& backupRoot, bool clientRunning) {
    const std::string kind = kindKey(requestedKind);
    std::string validationError;
    if (!validateAsset(kind, fileName, bytes, validationError)) throw std::runtime_error(validationError);
    ensureClientClosed(clientRunning);
    OperationLock operationLock;
    auto plans = makePlans(kind, versionDirectories, backupRoot, false);
    std::size_t totalTargets = 0;
    for (const auto& plan : plans) totalTargets += plan.targets.size();
    if (totalTargets == 0) {
        const char* error = kind == "font"
            ? "No Roblox text fonts were found in the installed versions."
            : kind == "deathSound"
                ? "No Roblox death sound files were found in the installed versions."
                : (kind == "animationR6" || kind == "animationR15")
                    ? "The requested Roblox animation model asset was not found in the installed versions."
                : "No Roblox arrow cursor images were found in the installed versions.";
        throw std::runtime_error(error);
    }

    for (const auto& plan : plans) {
        ensureBackup(kind, plan.versionDirectory, plan.backupDirectory, plan.targets);
    }

    std::vector<std::pair<fs::path, std::vector<std::uint8_t>>> fileSnapshots;
    std::vector<std::pair<fs::path, PreviousState>> stateSnapshots;
    fileSnapshots.reserve(totalTargets);
    stateSnapshots.reserve(plans.size());
    for (const auto& plan : plans) {
        for (const auto& target : plan.targets) fileSnapshots.emplace_back(target, readBytes(target));
        const fs::path path = statePath(plan.backupDirectory);
        stateSnapshots.emplace_back(path, snapshotState(path));
    }
    try {
        for (const auto& plan : plans) {
            for (const auto& target : plan.targets) writeAtomically(target, bytes);
        }
        for (const auto& plan : plans) {
            json state = loadState(plan.backupDirectory);
            state[kind] = {{"applied", true}, {"name", fileName}, {"files", plan.targets.size()}};
            writeJsonAtomically(statePath(plan.backupDirectory), state);
        }
    } catch (const std::exception& error) {
        std::string rollbackErrors;
        restoreSnapshots(fileSnapshots, stateSnapshots, rollbackErrors);
        throw std::runtime_error(std::string("Could not apply the Roblox appearance change: ") + error.what() +
                                 rollbackErrors);
    }

    return {plans.size(), totalTargets};
}

OperationResult restore(const std::string& requestedKind,
                        const std::vector<fs::path>& versionDirectories,
                        const fs::path& backupRoot, bool clientRunning) {
    const std::string kind = kindKey(requestedKind);
    ensureClientClosed(clientRunning);
    OperationLock operationLock;
    auto plans = makePlans(kind, versionDirectories, backupRoot, true);
    if (plans.empty()) return {};

    std::size_t totalTargets = 0;
    for (const auto& plan : plans) totalTargets += plan.targets.size();
    std::vector<std::pair<fs::path, std::vector<std::uint8_t>>> fileSnapshots;
    std::vector<std::pair<fs::path, PreviousState>> stateSnapshots;
    std::vector<std::vector<std::uint8_t>> originalBytes;
    fileSnapshots.reserve(totalTargets);
    stateSnapshots.reserve(plans.size());
    originalBytes.reserve(totalTargets);
    for (const auto& plan : plans) {
        const auto paths = readManifest(manifestPath(plan.backupDirectory, kind), kind);
        if (paths.size() != plan.targets.size()) {
            throw std::runtime_error("Roblox appearance backup is incomplete; no files were changed.");
        }
        for (std::size_t index = 0; index < plan.targets.size(); ++index) {
            fileSnapshots.emplace_back(plan.targets[index], readBytes(plan.targets[index]));
            originalBytes.push_back(readBytes(originalPath(plan.backupDirectory, paths[index])));
        }
        const fs::path path = statePath(plan.backupDirectory);
        stateSnapshots.emplace_back(path, snapshotState(path));
    }

    try {
        std::size_t index = 0;
        for (const auto& plan : plans) {
            for (const auto& target : plan.targets) writeAtomically(target, originalBytes[index++]);
        }
        for (const auto& plan : plans) {
            json state = loadState(plan.backupDirectory);
            state[kind]["applied"] = false;
            state[kind]["name"] = "";
            writeJsonAtomically(statePath(plan.backupDirectory), state);
        }
    } catch (const std::exception& error) {
        std::string rollbackErrors;
        restoreSnapshots(fileSnapshots, stateSnapshots, rollbackErrors);
        throw std::runtime_error(std::string("Could not restore the Roblox appearance backup: ") + error.what() +
                                 rollbackErrors);
    }

    std::size_t fileCount = 0;
    for (const auto& plan : plans) fileCount += plan.targets.size();
    return {plans.size(), fileCount};
}

} // namespace y4hr::appearance
