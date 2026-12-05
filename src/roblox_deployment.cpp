#include "roblox_deployment.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <sstream>
#include <thread>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <filesystem>
#include <nlohmann/json.hpp>
#endif

namespace y4hr::deployment {
namespace {

constexpr std::uint64_t kMaximumPackageSize = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaximumTotalExpandedSize = 8ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaximumPackageCount = 128;

bool isHex(std::string_view value) {
    return std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return std::isxdigit(ch) != 0;
    });
}

std::string trim(std::string value) {
    while (!value.empty() && (value.back() == '\r' || value.back() == ' ' || value.back() == '\t'))
        value.pop_back();
    std::size_t first = 0;
    while (first < value.size() && (value[first] == ' ' || value[first] == '\t')) ++first;
    return value.substr(first);
}

#ifdef _WIN32
namespace fs = std::filesystem;

struct WinHttpHandle {
    HINTERNET value = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : value(handle) {}
    ~WinHttpHandle() { if (value) WinHttpCloseHandle(value); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
};

std::string getText(const wchar_t* host, const std::wstring& path,
                    std::uint64_t maximumSize) {
    WinHttpHandle session(WinHttpOpen(L"Y4hrware Roblox Installer/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.value) throw std::runtime_error("Could not initialize the Roblox download connection.");
    WinHttpSetTimeouts(session.value, 10000, 10000, 30000, 30000);
    WinHttpHandle connection(WinHttpConnect(session.value, host, INTERNET_DEFAULT_HTTPS_PORT, 0));
    WinHttpHandle request(connection.value ? WinHttpOpenRequest(
        connection.value, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH) : nullptr);
    if (!request.value ||
        !WinHttpSendRequest(request.value, L"Cache-Control: no-cache\r\n", static_cast<DWORD>(-1L),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) {
        throw std::runtime_error("Roblox did not answer the version request.");
    }
    DWORD statusCode = 0;
    DWORD statusBytes = sizeof(statusCode);
    if (!WinHttpQueryHeaders(request.value,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusBytes, WINHTTP_NO_HEADER_INDEX)) {
        throw std::runtime_error("Could not read Roblox's response status.");
    }
    if (statusCode < 200 || statusCode >= 300) {
        throw std::runtime_error("Roblox returned HTTP " + std::to_string(statusCode) + ".");
    }

    std::string body;
    body.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(maximumSize, 64 * 1024)));
    std::vector<char> buffer(64 * 1024);
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available))
            throw std::runtime_error("Could not read the Roblox response.");
        if (available == 0) break;
        if (body.size() + available > maximumSize)
            throw std::runtime_error("Roblox returned an unexpectedly large response.");
        DWORD read = 0;
        const DWORD wanted = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
        if (!WinHttpReadData(request.value, buffer.data(), wanted, &read) || read == 0)
            throw std::runtime_error("The Roblox response ended unexpectedly.");
        body.append(buffer.data(), read);
    }
    if (body.empty()) throw std::runtime_error("Roblox returned an empty response.");
    return body;
}

bool downloadFile(const std::wstring& path, const fs::path& destination,
                  std::uint64_t expectedSize,
                  std::vector<char>& buffer,
                  const std::function<void(std::uint64_t)>& progress,
                  std::string& error) {
    WinHttpHandle session(WinHttpOpen(L"Y4hrware Roblox Installer/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.value) {
        error = "Could not initialize the Roblox package download.";
        return false;
    }
    WinHttpSetTimeouts(session.value, 10000, 10000, 60000, 30000);
    WinHttpHandle connection(WinHttpConnect(session.value, L"setup.rbxcdn.com",
                                             INTERNET_DEFAULT_HTTPS_PORT, 0));
    WinHttpHandle request(connection.value ? WinHttpOpenRequest(
        connection.value, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH) : nullptr);
    if (!request.value ||
        !WinHttpSendRequest(request.value, L"Cache-Control: no-cache\r\n", static_cast<DWORD>(-1L),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) {
        error = "Could not connect to Roblox's official package CDN.";
        return false;
    }
    DWORD statusCode = 0;
    DWORD statusBytes = sizeof(statusCode);
    if (!WinHttpQueryHeaders(request.value,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusBytes, WINHTTP_NO_HEADER_INDEX)) {
        error = "Could not read the Roblox package response status.";
        return false;
    }
    if (statusCode < 200 || statusCode >= 300) {
        error = "Roblox package download returned HTTP " + std::to_string(statusCode) + ".";
        return false;
    }

    std::error_code filesystemError;
    fs::create_directories(destination.parent_path(), filesystemError);
    if (filesystemError) {
        error = "Could not create the Roblox download folder.";
        return false;
    }
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "Could not create a temporary Roblox package file.";
        return false;
    }
    std::uint64_t downloaded = 0;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available)) {
            error = "Roblox package download was interrupted.";
            break;
        }
        if (available == 0) break;
        DWORD read = 0;
        const DWORD wanted = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
        if (!WinHttpReadData(request.value, buffer.data(), wanted, &read) || read == 0 ||
            downloaded + read > expectedSize) {
            error = "Roblox package size did not match its official manifest.";
            break;
        }
        output.write(buffer.data(), read);
        if (!output) {
            error = "Could not write the Roblox package to disk.";
            break;
        }
        downloaded += read;
        progress(downloaded);
    }
    output.close();
    if (error.empty() && downloaded != expectedSize)
        error = "Roblox package size did not match its official manifest.";
    if (!error.empty()) {
        fs::remove(destination, filesystemError);
        return false;
    }
    return true;
}

std::string md5File(const fs::path& path, std::vector<char>& buffer) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectSize = 0;
    DWORD propertySize = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_MD5_ALGORITHM, nullptr, 0) < 0)
        throw std::runtime_error("Windows could not initialize Roblox package verification.");
    if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
            reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize), &propertySize, 0) < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        throw std::runtime_error("Windows could not prepare Roblox package verification.");
    }
    std::vector<UCHAR> object(objectSize);
    std::vector<UCHAR> digest(16);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectSize, nullptr, 0, 0) < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        throw std::runtime_error("Windows could not prepare Roblox package verification.");
    }
    std::ifstream input(path, std::ios::binary);
    bool readSucceeded = static_cast<bool>(input);
    while (readSucceeded && input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0 && BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()),
                                      static_cast<ULONG>(count), 0) < 0) {
            readSucceeded = false;
        }
    }
    readSucceeded = readSucceeded && !input.bad();
    const bool hashSucceeded = readSucceeded &&
        BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!hashSucceeded) throw std::runtime_error("Could not verify the downloaded Roblox package.");
    static constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2);
    for (const auto byte : digest) {
        result.push_back(hex[byte >> 4]);
        result.push_back(hex[byte & 0x0f]);
    }
    return result;
}

bool isCompletePlayerInstall(const fs::path& directory) {
    std::error_code error;
    if (!fs::is_regular_file(directory / L"RobloxPlayerBeta.exe", error) || error) return false;
    if (!fs::is_regular_file(directory / L"RobloxPlayerBeta.dll", error) || error) return false;
    if (!fs::is_directory(directory / L"content", error) || error) return false;
    if (!fs::is_directory(directory / L"ssl", error) || error) return false;
    return fs::is_directory(directory / L"shaders", error) && !error;
}

std::wstring singleQuotedPowerShell(std::wstring value) {
    std::wstring escaped;
    escaped.reserve(value.size());
    for (const wchar_t ch : value) {
        escaped.push_back(ch);
        if (ch == L'\'') escaped.push_back(L'\'');
    }
    return L'\'' + escaped + L'\'';
}

std::wstring encodePowerShellCommand(const std::wstring& command) {
    std::vector<unsigned char> utf16;
    utf16.reserve(command.size() * sizeof(wchar_t));
    for (wchar_t ch : command) {
        const auto unit = static_cast<std::uint16_t>(ch);
        utf16.push_back(static_cast<unsigned char>(unit & 0xff));
        utf16.push_back(static_cast<unsigned char>(unit >> 8));
    }
    static constexpr wchar_t alphabet[] =
        L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::wstring encoded;
    encoded.reserve(((utf16.size() + 2) / 3) * 4);
    for (std::size_t index = 0; index < utf16.size(); index += 3) {
        const std::uint32_t first = utf16[index];
        const std::uint32_t second = index + 1 < utf16.size() ? utf16[index + 1] : 0;
        const std::uint32_t third = index + 2 < utf16.size() ? utf16[index + 2] : 0;
        const std::uint32_t block = (first << 16) | (second << 8) | third;
        encoded.push_back(alphabet[(block >> 18) & 63]);
        encoded.push_back(alphabet[(block >> 12) & 63]);
        encoded.push_back(index + 1 < utf16.size() ? alphabet[(block >> 6) & 63] : L'=');
        encoded.push_back(index + 2 < utf16.size() ? alphabet[block & 63] : L'=');
    }
    return encoded;
}

bool extractZip(const fs::path& archive, const fs::path& destination) {
    std::wstring script =
        L"$ErrorActionPreference='Stop'; Expand-Archive -LiteralPath " +
        singleQuotedPowerShell(archive.wstring()) + L" -DestinationPath " +
        singleQuotedPowerShell(destination.wstring()) + L" -Force";
    const std::wstring encoded = encodePowerShellCommand(script);
    wchar_t systemDirectory[MAX_PATH]{};
    const UINT systemDirectoryLength = GetSystemDirectoryW(systemDirectory, MAX_PATH);
    if (systemDirectoryLength == 0 || systemDirectoryLength >= MAX_PATH) return false;
    const std::wstring powershell = std::wstring(systemDirectory) +
        L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    std::wstring commandLine = L"\"" + powershell +
        L"\" -NoProfile -NonInteractive -EncodedCommand " + encoded;
    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(powershell.c_str(), mutableCommand.data(), nullptr, nullptr,
                        FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        return false;
    }
    CloseHandle(process.hThread);
    const DWORD waitResult = WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    const bool gotExitCode = waitResult == WAIT_OBJECT_0 &&
        GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    return gotExitCode && exitCode == 0;
}

std::string getCurrentLiveVersionId() {
    std::string response;
    try {
        response = getText(L"clientsettings.roblox.com",
            L"/v2/client-version/WindowsPlayer/channel/live", 64 * 1024);
    } catch (const std::exception&) {
        response = getText(L"clientsettingscdn.roblox.com",
            L"/v2/client-version/WindowsPlayer/channel/live", 64 * 1024);
    }
    const auto payload = nlohmann::json::parse(response);
    const std::string versionId = payload.value("clientVersionUpload", std::string{});
    if (!isValidVersionId(versionId))
        throw std::runtime_error("Roblox did not return a valid Live version identifier.");
    return versionId;
}

#endif

} // namespace

bool isValidVersionId(std::string_view versionId) {
    return versionId.size() == 24 && versionId.substr(0, 8) == "version-" &&
        isHex(versionId.substr(8));
}

std::vector<Package> parsePackageManifest(std::string_view manifest, std::string& error) {
    error.clear();
    if (manifest.empty() || manifest.size() > 1024 * 1024) {
        error = "The Roblox package manifest is empty or too large.";
        return {};
    }
    std::istringstream input{std::string(manifest)};
    std::string line;
    if (!std::getline(input, line) || trim(line) != "v0") {
        error = "The Roblox package manifest has an unsupported format.";
        return {};
    }
    std::vector<std::string> fields;
    fields.reserve(kMaximumPackageCount * 4);
    while (std::getline(input, line)) {
        line = trim(std::move(line));
        if (!line.empty()) fields.push_back(std::move(line));
    }
    if (fields.empty() || fields.size() % 4 != 0 ||
        fields.size() / 4 > kMaximumPackageCount) {
        error = "The Roblox package manifest has an invalid package list.";
        return {};
    }

    std::vector<Package> packages;
    packages.reserve(fields.size() / 4);
    std::unordered_set<std::string> packageNames;
    packageNames.reserve(fields.size() / 4);
    std::uint64_t totalUncompressed = 0;
    for (std::size_t index = 0; index < fields.size(); index += 4) {
        const std::string& name = fields[index];
        const std::string& checksum = fields[index + 1];
        const bool validName = name.size() <= 80 &&
            std::all_of(name.begin(), name.end(), [](unsigned char ch) {
                return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                    (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.';
            }) &&
            (name.size() >= 4 &&
             (name.compare(name.size() - 4, 4, ".zip") == 0 ||
              name.compare(name.size() - 4, 4, ".exe") == 0));
        if (!validName || !packageNames.insert(name).second ||
            checksum.size() != 32 || !isHex(checksum)) {
            error = "The Roblox package manifest contains an invalid package name or checksum.";
            return {};
        }
        Package package;
        package.name = name;
        package.md5 = checksum;
        auto parseSize = [](const std::string& value, std::uint64_t& result) {
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
            return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() &&
                result > 0 && result <= kMaximumPackageSize;
        };
        if (!parseSize(fields[index + 2], package.compressedSize) ||
            !parseSize(fields[index + 3], package.uncompressedSize) ||
            totalUncompressed > kMaximumTotalExpandedSize - package.uncompressedSize) {
            error = "The Roblox package manifest contains invalid or excessive sizes.";
            return {};
        }
        totalUncompressed += package.uncompressedSize;
        packages.push_back(std::move(package));
    }
    if (std::none_of(packages.begin(), packages.end(), [](const Package& package) {
            return package.name == "RobloxApp.zip";
        })) {
        error = "The Roblox package manifest does not contain the Player application.";
        return {};
    }
    return packages;
}

struct LiveInstaller::Impl {
    mutable std::mutex mutex;
    InstallStatus current;
};

LiveInstaller::LiveInstaller() : impl_(std::make_shared<Impl>()) {}
LiveInstaller::~LiveInstaller() = default;

InstallStatus LiveInstaller::status() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->current;
}

bool LiveInstaller::start(std::string& error) {
    error.clear();
#ifndef _WIN32
    error = "Roblox installation is only available on Windows.";
    return false;
#else
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->current.running) return true;
        impl_->current = {};
        impl_->current.running = true;
        impl_->current.message = "Checking the official Roblox Live version...";
    }
    const auto state = impl_;
    try {
        std::thread([state] {
            auto update = [&state](const std::function<void(InstallStatus&)>& change) {
                std::lock_guard<std::mutex> lock(state->mutex);
                change(state->current);
            };
            fs::path stageDirectory;
            fs::path downloadDirectory;
            try {
                const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
                if (!localAppData || !*localAppData)
                    throw std::runtime_error("Windows did not provide the local application data folder.");
                const std::string versionId = getCurrentLiveVersionId();
                const std::wstring wideVersionId(versionId.begin(), versionId.end());
                update([&](InstallStatus& status) {
                    status.versionId = versionId;
                    status.message = "Reading the official Roblox Live package manifest...";
                });

                const std::wstring manifestPath =
                    L"/" + wideVersionId + L"-rbxPkgManifest.txt";
                const std::string manifestText = getText(
                    L"setup.rbxcdn.com", manifestPath, 1024 * 1024);
                std::string manifestError;
                auto packages = parsePackageManifest(manifestText, manifestError);
                if (packages.empty()) throw std::runtime_error(manifestError);
                std::vector<Package> archives;
                archives.reserve(packages.size());
                std::uint64_t totalCompressed = 0;
                std::uint64_t totalUncompressed = 0;
                std::uint64_t largestArchive = 0;
                for (auto& package : packages) {
                    if (package.name.size() >= 4 &&
                        package.name.compare(package.name.size() - 4, 4, ".zip") == 0) {
                        if (totalCompressed > std::numeric_limits<std::uint64_t>::max() -
                                              package.compressedSize ||
                            totalUncompressed > std::numeric_limits<std::uint64_t>::max() -
                                                package.uncompressedSize) {
                            throw std::runtime_error("The Roblox package manifest size totals overflow.");
                        }
                        totalCompressed += package.compressedSize;
                        totalUncompressed += package.uncompressedSize;
                        largestArchive = std::max(largestArchive, package.compressedSize);
                        archives.push_back(std::move(package));
                    }
                }
                if (archives.empty() || totalCompressed == 0 ||
                    totalUncompressed > kMaximumTotalExpandedSize) {
                    throw std::runtime_error("The Roblox manifest contains no usable Player archives.");
                }

                const fs::path robloxDirectory = fs::path(localAppData) / L"Roblox";
                const fs::path versionsDirectory = robloxDirectory / L"Versions";
                const fs::path targetDirectory = versionsDirectory / wideVersionId;
                std::error_code filesystemError;
                fs::create_directories(versionsDirectory, filesystemError);
                if (filesystemError)
                    throw std::runtime_error("Could not create Roblox's standard versions folder.");
                if (fs::exists(targetDirectory, filesystemError)) {
                    if (isCompletePlayerInstall(targetDirectory)) {
                        update([](InstallStatus& status) {
                            status.running = false;
                            status.complete = true;
                            status.success = true;
                            status.progress = 100;
                            status.message = "Roblox Live is already installed.";
                        });
                        return;
                    }
                    throw std::runtime_error("The Roblox Live folder already exists but is incomplete. It was left unchanged.");
                }

                ULARGE_INTEGER availableBytes{};
                if (!GetDiskFreeSpaceExW(versionsDirectory.c_str(), &availableBytes, nullptr, nullptr))
                    throw std::runtime_error("Could not check free disk space for Roblox installation.");
                const std::uint64_t neededBytes = totalUncompressed + largestArchive +
                    100ULL * 1024ULL * 1024ULL;
                if (availableBytes.QuadPart < neededBytes)
                    throw std::runtime_error("There is not enough free disk space for the Roblox Live installation.");

                const std::wstring uniqueSuffix = L"-" + std::to_wstring(GetCurrentProcessId()) +
                    L"-" + std::to_wstring(GetTickCount64());
                stageDirectory = robloxDirectory / (L".y4hrware-stage" + uniqueSuffix);
                downloadDirectory = fs::path(localAppData) / L"Y4hrware" /
                    L"RobloxInstaller" / (wideVersionId + uniqueSuffix);
                fs::create_directory(stageDirectory, filesystemError);
                if (filesystemError)
                    throw std::runtime_error("Could not create a temporary Roblox installation folder.");
                fs::create_directories(downloadDirectory, filesystemError);
                if (filesystemError)
                    throw std::runtime_error("Could not create a temporary Roblox download folder.");

                std::uint64_t downloadedTotal = 0;
                std::vector<char> packageIoBuffer(256 * 1024);
                for (std::size_t index = 0; index < archives.size(); ++index) {
                    const Package& package = archives[index];
                    const fs::path archivePath = downloadDirectory /
                        std::wstring(package.name.begin(), package.name.end());
                    update([&](InstallStatus& status) {
                        status.message = "Downloading Roblox package " +
                            std::to_string(index + 1) + " of " +
                            std::to_string(archives.size()) + ": " + package.name;
                    });
                    std::string downloadError;
                    std::uint64_t lastReported = 0;
                    const std::wstring remotePath = L"/" +
                        wideVersionId + L"-" +
                        std::wstring(package.name.begin(), package.name.end());
                    if (!downloadFile(remotePath, archivePath, package.compressedSize,
                            packageIoBuffer,
                            [&](std::uint64_t current) {
                                if (current < lastReported) return;
                                lastReported = current;
                                const std::uint64_t overall = downloadedTotal + current;
                                const unsigned int progress = static_cast<unsigned int>(
                                    std::min<std::uint64_t>(90, overall * 90 / totalCompressed));
                                update([&](InstallStatus& status) {
                                    status.progress = progress;
                                });
                            }, downloadError)) {
                        throw std::runtime_error(downloadError);
                    }
                    std::string expectedMd5 = package.md5;
                    std::transform(expectedMd5.begin(), expectedMd5.end(), expectedMd5.begin(),
                        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                    if (md5File(archivePath, packageIoBuffer) != expectedMd5)
                        throw std::runtime_error("The checksum for Roblox package " +
                            package.name + " did not match Roblox's manifest.");
                    update([&](InstallStatus& status) {
                        status.progress = static_cast<unsigned int>(
                            std::min<std::uint64_t>(90,
                                (downloadedTotal + package.compressedSize) * 90 / totalCompressed));
                        status.message = "Installing Roblox package " +
                            std::to_string(index + 1) + " of " +
                            std::to_string(archives.size()) + ": " + package.name;
                    });
                    if (!extractZip(archivePath, stageDirectory))
                        throw std::runtime_error("Could not extract Roblox package " + package.name +
                            ". Windows PowerShell may be unavailable.");
                    fs::remove(archivePath, filesystemError);
                    if (filesystemError)
                        throw std::runtime_error("Could not remove a temporary Roblox package file.");
                    downloadedTotal += package.compressedSize;
                }

                fs::remove_all(downloadDirectory, filesystemError);
                if (filesystemError)
                    throw std::runtime_error("Could not clean up temporary Roblox packages.");
                if (!isCompletePlayerInstall(stageDirectory)) {
                    throw std::runtime_error("The Roblox packages did not produce a complete Player installation.");
                }
                update([](InstallStatus& status) {
                    status.progress = 95;
                    status.message = "Finalizing Roblox Live installation...";
                });
                fs::rename(stageDirectory, targetDirectory, filesystemError);
                if (filesystemError)
                    throw std::runtime_error("Could not move the verified Roblox installation into its version folder.");
                stageDirectory.clear();
                update([](InstallStatus& status) {
                    status.running = false;
                    status.complete = true;
                    status.success = true;
                    status.progress = 100;
                    status.message = "Roblox Live is installed and ready.";
                });
            } catch (const std::exception& exception) {
                std::error_code ignored;
                if (!stageDirectory.empty()) fs::remove_all(stageDirectory, ignored);
                if (!downloadDirectory.empty()) fs::remove_all(downloadDirectory, ignored);
                update([&](InstallStatus& status) {
                    status.running = false;
                    status.complete = true;
                    status.success = false;
                    status.error = exception.what();
                    status.message = "Roblox Live installation failed.";
                });
            }
        }).detach();
        return true;
    } catch (const std::exception& exception) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->current.running = false;
        impl_->current.complete = true;
        impl_->current.success = false;
        impl_->current.error = exception.what();
        error = exception.what();
        return false;
    }
#endif
}

} // namespace y4hr::deployment
