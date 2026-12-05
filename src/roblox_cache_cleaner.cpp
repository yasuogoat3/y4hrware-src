#include "roblox_cache_cleaner.hpp"

#include <array>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace y4hr::bootstrapper {
namespace {

bool isReparsePoint(const std::filesystem::path& path, std::error_code& error) {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
        return false;
    }
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    const auto status = std::filesystem::symlink_status(path, error);
    return !error && std::filesystem::is_symlink(status);
#endif
}

bool clearDirectoryChildren(const std::filesystem::path& directory,
                            std::uintmax_t& removed,
                            std::string& error) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(directory, ec);
    if (ec == std::errc::no_such_file_or_directory) return true;
    if (ec) {
        error = "Could not inspect " + directory.string() + ": " + ec.message();
        return false;
    }
    if (!std::filesystem::exists(status)) return true;
    if (isReparsePoint(directory, ec)) {
        error = "Refusing to clear a Roblox cache folder that is a Windows link: " + directory.string();
        return false;
    }
    if (ec) {
        error = "Could not inspect " + directory.string() + ": " + ec.message();
        return false;
    }
    if (!std::filesystem::is_directory(status)) {
        error = "Expected a folder at " + directory.string() + ".";
        return false;
    }

    std::filesystem::directory_iterator iterator(directory, ec);
    if (ec) {
        error = "Could not list " + directory.string() + ": " + ec.message();
        return false;
    }
    const std::filesystem::directory_iterator end;
    while (iterator != end) {
        const auto entryPath = iterator->path();
        const bool reparse = isReparsePoint(entryPath, ec);
        if (ec) {
            error = "Could not inspect " + entryPath.string() + ": " + ec.message();
            return false;
        }
        const auto count = reparse
            ? (std::filesystem::remove(entryPath, ec) ? 1U : 0U)
            : std::filesystem::remove_all(entryPath, ec);
        if (ec) {
            error = "Could not remove " + entryPath.string() + ": " + ec.message();
            return false;
        }
        removed += count;
        iterator.increment(ec);
        if (ec) {
            error = "Could not continue clearing " + directory.string() + ": " + ec.message();
            return false;
        }
    }
    return true;
}

bool validateDirectoryChain(const std::filesystem::path& root,
                            const std::filesystem::path& directory,
                            std::string& error) {
    std::filesystem::path current = root;
    for (const auto& component : directory.lexically_relative(root).parent_path()) {
        current /= component;
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(current, ec);
        if (ec == std::errc::no_such_file_or_directory) return true;
        if (ec) {
            error = "Could not inspect " + current.string() + ": " + ec.message();
            return false;
        }
        if (!std::filesystem::exists(status)) return true;
        if (isReparsePoint(current, ec)) {
            error = "Refusing to clear Roblox files through a Windows link: " + current.string();
            return false;
        }
        if (ec) {
            error = "Could not inspect " + current.string() + ": " + ec.message();
            return false;
        }
        if (!std::filesystem::is_directory(status)) {
            error = "Expected a folder at " + current.string() + ".";
            return false;
        }
    }
    return true;
}

}

CacheCleanupResult cleanRobloxTemporaryFiles(const std::filesystem::path& localAppData) {
    CacheCleanupResult result;
    if (localAppData.empty()) {
        result.error = "Windows did not provide the local application data folder.";
        return result;
    }

    const std::filesystem::path robloxRoot = localAppData / L"Roblox";
    {
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(robloxRoot, ec);
        if (ec != std::errc::no_such_file_or_directory && ec) {
            result.error = "Could not inspect " + robloxRoot.string() + ": " + ec.message();
            return result;
        }
        if (!ec && std::filesystem::exists(status)) {
            if (isReparsePoint(robloxRoot, ec)) {
                result.error = "Refusing to clear a Roblox folder that is a Windows link.";
                return result;
            }
            if (ec) {
                result.error = "Could not inspect " + robloxRoot.string() + ": " + ec.message();
                return result;
            }
            if (!std::filesystem::is_directory(status)) {
                result.error = "Expected a folder at " + robloxRoot.string() + ".";
                return result;
            }
        }
    }
    const std::array<std::filesystem::path, 4> directories = {
        robloxRoot / L"Downloads",
        robloxRoot / L"rbx-storage",
        robloxRoot / L"LocalStorage" / L"http",
        robloxRoot / L"logs"
    };
    for (const auto& directory : directories) {
        if (!validateDirectoryChain(robloxRoot, directory, result.error)) return result;
        if (!clearDirectoryChildren(directory, result.removedEntries, result.error)) return result;
    }

    const std::filesystem::path crashDumps = localAppData / L"CrashDumps";
    std::error_code ec;
    const auto dumpStatus = std::filesystem::symlink_status(crashDumps, ec);
    if (ec != std::errc::no_such_file_or_directory && ec) {
        result.error = "Could not inspect " + crashDumps.string() + ": " + ec.message();
        return result;
    }
    if (!ec && std::filesystem::exists(dumpStatus)) {
        if (isReparsePoint(crashDumps, ec)) {
            result.error = "Refusing to inspect a crash-dump folder that is a Windows link.";
            return result;
        }
        if (ec) {
            result.error = "Could not inspect " + crashDumps.string() + ": " + ec.message();
            return result;
        }
        if (!std::filesystem::is_directory(dumpStatus)) {
            result.error = "Expected a folder at " + crashDumps.string() + ".";
            return result;
        }
        std::filesystem::directory_iterator iterator(crashDumps, ec);
        if (ec) {
            result.error = "Could not list " + crashDumps.string() + ": " + ec.message();
            return result;
        }
        const std::filesystem::directory_iterator end;
        while (iterator != end) {
            const auto entryPath = iterator->path();
            const auto filename = entryPath.filename().wstring();
            if (filename.rfind(L"RobloxPlayerBeta.exe.", 0) == 0 &&
                entryPath.extension() == L".dmp") {
                const bool removed = std::filesystem::remove(entryPath, ec);
                if (ec) {
                    result.error = "Could not remove " + entryPath.string() + ": " + ec.message();
                    return result;
                }
                if (removed) ++result.removedEntries;
            }
            iterator.increment(ec);
            if (ec) {
                result.error = "Could not continue scanning " + crashDumps.string() + ": " + ec.message();
                return result;
            }
        }
    }

    result.success = true;
    return result;
}

}
