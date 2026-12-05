#include "asset_proxy.hpp"

#ifdef _WIN32

#include "asset_proxy_server.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

#include <bcrypt.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winternl.h>

namespace y4hr::assets {
namespace {

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
constexpr DWORD kProcessCommandLineInformation = 60;
constexpr size_t kMaxCommandLineBytes = 1024 * 1024;

struct ProcessInfo {
    DWORD pid = 0;
    std::filesystem::path executable;
    std::wstring commandLine;
};

struct UnicodeString {
    USHORT length;
    USHORT maximumLength;
    PWSTR buffer;
};

std::filesystem::path statusPath(const std::filesystem::path& directory) {
    return directory / L"status.json";
}

std::string readText(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

bool writeTextAtomic(const std::filesystem::path& path, const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    const auto pending = path.wstring() + L".new";
    {
        std::ofstream output(pending, std::ios::binary | std::ios::trunc);
        if (!output || !output.write(text.data(), static_cast<std::streamsize>(text.size()))) return false;
        output.flush();
        if (!output) return false;
    }
    if (!MoveFileExW(pending.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(pending, ec);
        return false;
    }
    return true;
}

std::string sha256(const std::string& contents) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectLength = 0;
    DWORD resultLength = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&objectLength), sizeof(objectLength), &resultLength, 0) < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return {};
    }
    std::vector<unsigned char> object(objectLength);
    std::array<unsigned char, 32> digest{};
    const bool ok = BCryptCreateHash(algorithm, &hash, object.data(), objectLength,
            nullptr, 0, 0) >= 0 &&
        BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(contents.data())),
                       static_cast<ULONG>(contents.size()), 0) >= 0 &&
        BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return {};
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2);
    for (unsigned char byte : digest) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 15]);
    }
    return result;
}

std::string pathKey(const std::filesystem::path& path) {
    std::wstring value = std::filesystem::absolute(path).lexically_normal().wstring();
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string utf8(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        utf8.data(), bytes, nullptr, nullptr);
    return sha256(utf8);
}

bool restoreCertificateBundles(const std::filesystem::path& directory, std::string& error) {
    const auto manifestPath = directory / L"certificate-backups.json";
    const std::string manifestText = readText(manifestPath);
    if (manifestText.empty()) return true;
    json manifest;
    try {
        manifest = json::parse(manifestText);
    } catch (const std::exception& exception) {
        error = std::string("The saved certificate backup manifest is invalid: ") + exception.what();
        return false;
    }
    if (!manifest.is_array()) {
        error = "The saved certificate backup manifest has an invalid format.";
        return false;
    }
    std::vector<std::filesystem::path> backupsToRemove;
    for (const auto& entry : manifest) {
        if (!entry.is_object() || !entry.contains("bundle") || !entry["bundle"].is_string() ||
            !entry.contains("backup") || !entry["backup"].is_string() ||
            !entry.contains("originalHash") || !entry["originalHash"].is_string() ||
            !entry.contains("patchedHash") || !entry["patchedHash"].is_string()) {
            error = "A certificate backup entry is incomplete; leaving it untouched.";
            return false;
        }
        const auto bundle = std::filesystem::u8path(entry["bundle"].get<std::string>());
        const auto backup = std::filesystem::u8path(entry["backup"].get<std::string>());
        const std::string originalHash = entry["originalHash"].get<std::string>();
        const std::string patchedHash = entry["patchedHash"].get<std::string>();
        if (!std::filesystem::exists(bundle)) {
            backupsToRemove.push_back(backup);
            continue;
        }
        const std::string current = readText(bundle);
        const std::string currentHash = sha256(current);
        if (currentHash == originalHash) {
            backupsToRemove.push_back(backup);
            continue;
        }
        if (patchedHash.empty() || currentHash != patchedHash) {
            error = "A Roblox certificate bundle changed while the proxy was active. "
                    "The original backup was preserved at " + backup.u8string() + ".";
            return false;
        }
        const std::string original = readText(backup);
        if (original.empty() || sha256(original) != originalHash) {
            error = "A Roblox certificate backup is missing or failed its SHA-256 check.";
            return false;
        }
        if (!writeTextAtomic(bundle, original)) {
            error = "Could not restore the Roblox certificate bundle: " + bundle.u8string();
            return false;
        }
        backupsToRemove.push_back(backup);
    }
    if (!writeTextAtomic(manifestPath, "[]")) {
        error = "Certificate bundles were restored, but the backup manifest could not be cleared.";
        return false;
    }
    std::error_code ec;
    for (const auto& backup : backupsToRemove) std::filesystem::remove(backup, ec);
    return true;
}

std::filesystem::path certificateBundleFor(const std::filesystem::path& executable) {
    const auto versionDirectory = executable.parent_path();
    const auto candidates = {
        versionDirectory / L"ssl" / L"cacert.pem",
        versionDirectory / L"content" / L"platform" / L"pc" / L"ssl" / L"cacert.pem"
    };
    for (const auto& candidate : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) return candidate;
    }
    return {};
}

bool patchCertificateBundle(const std::filesystem::path& directory,
                            const std::filesystem::path& bundle,
                            const std::string& caPem,
                            std::string& error) {
    if (bundle.empty() || caPem.empty()) {
        error = "The active Roblox version's ssl/cacert.pem could not be found.";
        return false;
    }
    std::string original = readText(bundle);
    if (original.empty()) {
        error = "The Roblox certificate bundle could not be read: " + bundle.u8string();
        return false;
    }
    if (original.find(caPem) != std::string::npos) return true;
    const std::string originalHash = sha256(original);
    std::string patched = original;
    if (patched.back() != '\n') patched.push_back('\n');
    patched += caPem;
    if (patched.back() != '\n') patched.push_back('\n');
    const std::string patchedHash = sha256(patched);
    const std::string key = pathKey(bundle);
    if (originalHash.empty() || patchedHash.empty() || key.empty()) {
        error = "Could not calculate certificate bundle integrity hashes.";
        return false;
    }

    const auto backupDirectory = directory / L"certificate-backups";
    std::error_code ec;
    std::filesystem::create_directories(backupDirectory, ec);
    if (ec) {
        error = "Could not create the certificate backup directory: " + ec.message();
        return false;
    }
    const auto backup = backupDirectory / (std::filesystem::u8path(key).wstring() + L".pem");
    if (!writeTextAtomic(backup, original)) {
        error = "Could not save a recoverable copy of the Roblox certificate bundle.";
        return false;
    }

    json manifest = json::array();
    const auto manifestPath = directory / L"certificate-backups.json";
    const std::string manifestText = readText(manifestPath);
    if (!manifestText.empty()) {
        try {
            manifest = json::parse(manifestText);
            if (!manifest.is_array()) throw std::runtime_error("invalid format");
        } catch (...) {
            error = "The previous certificate backup manifest must be recovered before patching.";
            return false;
        }
    }
    const std::string bundleUtf8 = bundle.u8string();
    for (const auto& item : manifest) {
        if (item.is_object() && item.value("bundle", std::string{}) == bundleUtf8) {
            error = "This Roblox certificate bundle already has an active backup entry.";
            return false;
        }
    }
    manifest.push_back({
        {"bundle", bundleUtf8},
        {"backup", backup.u8string()},
        {"originalHash", originalHash},
        {"patchedHash", patchedHash}
    });
    if (!writeTextAtomic(manifestPath, manifest.dump(2))) {
        error = "Could not commit the certificate recovery manifest.";
        return false;
    }
    if (!writeTextAtomic(bundle, patched)) {
        error = "Could not add the local proxy certificate to Roblox's certificate bundle.";
        std::string restoreError;
        restoreCertificateBundles(directory, restoreError);
        if (!restoreError.empty()) error += " " + restoreError;
        return false;
    }
    return true;
}

std::wstring queryProcessCommandLine(HANDLE process) {
    using QueryProcess = NTSTATUS(NTAPI*)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto query = ntdll ? reinterpret_cast<QueryProcess>(
        GetProcAddress(ntdll, "NtQueryInformationProcess")) : nullptr;
    if (!query) return {};
    ULONG needed = 0;
    NTSTATUS status = query(process, static_cast<PROCESSINFOCLASS>(
        kProcessCommandLineInformation), nullptr, 0, &needed);
    if (needed < sizeof(UnicodeString) || needed > kMaxCommandLineBytes ||
        status >= 0) return {};
    std::vector<unsigned char> buffer(needed);
    status = query(process, static_cast<PROCESSINFOCLASS>(
        kProcessCommandLineInformation), buffer.data(), needed, &needed);
    if (status < 0) return {};
    const auto* command = reinterpret_cast<const UnicodeString*>(buffer.data());
    if (!command->buffer || command->length == 0 ||
        command->length > command->maximumLength) return {};
    const auto begin = reinterpret_cast<const wchar_t*>(command->buffer);
    return std::wstring(begin, begin + command->length / sizeof(wchar_t));
}

std::vector<ProcessInfo> findRobloxProcesses(bool includeLaunchDetails = false) {
    std::vector<ProcessInfo> result;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return result;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") != 0) continue;
            DWORD processSession = 0;
            if (!ProcessIdToSessionId(entry.th32ProcessID, &processSession)) continue;
            DWORD ownSession = 0;
            if (!ProcessIdToSessionId(GetCurrentProcessId(), &ownSession) ||
                processSession != ownSession) continue;
            if (!includeLaunchDetails) {
                result.push_back({entry.th32ProcessID, {}, {}});
                continue;
            }
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                         entry.th32ProcessID);
            if (!process) continue;
            std::wstring path(32768, L'\0');
            DWORD pathLength = static_cast<DWORD>(path.size());
            if (QueryFullProcessImageNameW(process, 0, path.data(), &pathLength)) {
                path.resize(pathLength);
                result.push_back({entry.th32ProcessID, std::filesystem::path(path),
                                  queryProcessCommandLine(process)});
            }
            CloseHandle(process);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return result;
}

std::wstring quoteArgument(const std::wstring& argument) {
    if (!argument.empty() && argument.find_first_of(L" \t\"") == std::wstring::npos) {
        return argument;
    }
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
        } else if (character == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(character);
            backslashes = 0;
        } else {
            quoted.append(backslashes, L'\\');
            backslashes = 0;
            quoted.push_back(character);
        }
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

std::wstring launchArguments(const std::wstring& commandLine) {
    int count = 0;
    LPWSTR* arguments = CommandLineToArgvW(commandLine.c_str(), &count);
    if (!arguments) return {};
    std::wstring result;
    for (int index = 1; index < count; ++index) {
        if (!result.empty()) result.push_back(L' ');
        result += quoteArgument(arguments[index]);
    }
    LocalFree(arguments);
    return result;
}

std::vector<wchar_t> proxyEnvironment(unsigned short port) {
    std::map<std::wstring, std::wstring, std::less<>> entries;
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        for (const wchar_t* item = block; *item; item += wcslen(item) + 1) {
            std::wstring value(item);
            const size_t separator = value.find(L'=', value.front() == L'=' ? 1 : 0);
            if (separator == std::wstring::npos) continue;
            std::wstring key = value.substr(0, separator);
            std::wstring normalized = key;
            std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                [](wchar_t ch) { return static_cast<wchar_t>(std::towupper(ch)); });
            if (normalized == L"HTTP_PROXY" || normalized == L"HTTPS_PROXY" ||
                normalized == L"ALL_PROXY" || normalized == L"NO_PROXY") continue;
            entries[key] = value.substr(separator + 1);
        }
        FreeEnvironmentStringsW(block);
    }
    const std::wstring endpoint = L"http://127.0.0.1:" + std::to_wstring(port);
    entries[L"HTTP_PROXY"] = endpoint;
    entries[L"HTTPS_PROXY"] = endpoint;
    std::vector<wchar_t> result;
    for (const auto& [key, value] : entries) {
        result.insert(result.end(), key.begin(), key.end());
        result.push_back(L'=');
        result.insert(result.end(), value.begin(), value.end());
        result.push_back(L'\0');
    }
    result.push_back(L'\0');
    return result;
}

bool terminateProcess(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!process) return false;
    const bool terminated = TerminateProcess(process, 1) != FALSE;
    const DWORD wait = terminated ? WaitForSingleObject(process, 5000) : WAIT_FAILED;
    CloseHandle(process);
    return terminated && wait == WAIT_OBJECT_0;
}

bool launchRoblox(const ProcessInfo& process, unsigned short proxyPort, bool withProxy,
                  DWORD& newPid, std::string& error) {
    std::wstring arguments = launchArguments(process.commandLine);
    if (!process.commandLine.empty() && arguments.empty()) {
        error = "Could not safely preserve the Roblox launch arguments.";
        return false;
    }
    std::vector<wchar_t> environment;
    LPVOID environmentBlock = nullptr;
    DWORD flags = CREATE_UNICODE_ENVIRONMENT;
    if (withProxy) {
        environment = proxyEnvironment(proxyPort);
        environmentBlock = environment.data();
    }
    std::wstring command = quoteArgument(process.executable.wstring());
    if (!arguments.empty()) command += L" " + arguments;
    std::vector<wchar_t> writable(command.begin(), command.end());
    writable.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION created{};
    const BOOL started = CreateProcessW(process.executable.c_str(), writable.data(),
        nullptr, nullptr, FALSE, flags, environmentBlock,
        process.executable.parent_path().c_str(), &startup, &created);
    if (!started) {
        error = "Windows could not relaunch Roblox (error " +
                std::to_string(GetLastError()) + ").";
        return false;
    }
    newPid = created.dwProcessId;
    CloseHandle(created.hThread);
    CloseHandle(created.hProcess);
    return true;
}

bool readConfigurationFile(const std::filesystem::path& directory,
                           Configuration& configuration, std::string& error) {
    const auto path = directory / L"config.json";
    if (!std::filesystem::exists(path)) {
        configuration = {};
        return true;
    }
    const std::string text = readText(path);
    if (text.empty()) {
        error = "Asset configuration exists but could not be read.";
        return false;
    }
    return parseConfiguration(text, configuration, error);
}

void writeStatus(const std::filesystem::path& directory, bool enabled, bool ready,
                 unsigned short port, bool playerActive, const std::string& message) {
    const json status{
        {"enabled", enabled},
        {"ready", ready},
        {"port", port},
        {"playerActive", playerActive},
        {"message", message}
    };
    writeTextAtomic(statusPath(directory), status.dump());
}

void appendWorkerLog(const std::filesystem::path& directory, const std::string& message) {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) return;
    std::ofstream output(directory / L"worker.log", std::ios::binary | std::ios::app);
    if (output) {
        const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        output << now << " " << message << "\n";
    }
}

}

int runWorker(const std::filesystem::path& directory, DWORD parentProcessId) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\Y4hrwareAssetProxyWorker");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }
    HANDLE parent = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                                FALSE, parentProcessId);
    if (!parent) {
        appendWorkerLog(directory, "Worker could not open the owning Y4hrware process.");
        CloseHandle(mutex);
        return 1;
    }
    WSADATA winsock{};
    if (WSAStartup(MAKEWORD(2, 2), &winsock) != 0) {
        appendWorkerLog(directory, "Winsock startup failed.");
        CloseHandle(parent);
        CloseHandle(mutex);
        return 1;
    }

    std::string recoveryError;
    if (!restoreCertificateBundles(directory, recoveryError)) {
        appendWorkerLog(directory, recoveryError);
        writeStatus(directory, false, false, 0, false, recoveryError);
        WSACleanup();
        CloseHandle(parent);
        CloseHandle(mutex);
        return 1;
    }

    Configuration configuration;
    std::string configurationError;
    if (!readConfigurationFile(directory, configuration, configurationError)) {
        appendWorkerLog(directory, configurationError);
        writeStatus(directory, false, false, 0, false, configurationError);
        configuration = {};
    }
    std::string lastLoggedConfigurationError = configurationError;

    std::unique_ptr<ProxyServer> server;
    std::string statusMessage = configurationError;
    std::set<DWORD> knownProcesses;
    for (const auto& process : findRobloxProcesses()) knownProcesses.insert(process.pid);
    bool playerSessionActive = !knownProcesses.empty();
    std::filesystem::path activeBundle;
    bool configEnabled = configuration.enabled;
    bool parentExited = false;
    auto lastConfigCheck = Clock::now();
    auto lastStatusWrite = Clock::now() - std::chrono::seconds(2);

    for (;;) {
        if (WaitForSingleObject(parent, 0) == WAIT_OBJECT_0) parentExited = true;
        const auto now = Clock::now();
        if (now - lastConfigCheck >= std::chrono::milliseconds(500)) {
            lastConfigCheck = now;
            Configuration updated;
            std::string error;
            if (readConfigurationFile(directory, updated, error)) {
                configuration = std::move(updated);
                configurationError.clear();
                lastLoggedConfigurationError.clear();
                statusMessage.clear();
            } else {
                configuration = {};
                configurationError = error;
                statusMessage = error;
                if (error != lastLoggedConfigurationError) {
                    appendWorkerLog(directory, error);
                    lastLoggedConfigurationError = error;
                }
            }
            configEnabled = configuration.enabled;
            if (server) server->updateConfiguration(configuration);
        }

        const bool serverRequired = configEnabled || playerSessionActive;
        if (serverRequired && !server) {
            auto candidate = std::make_unique<ProxyServer>(directory);
            std::string error;
            if (candidate->start(configuration, error)) {
                server = std::move(candidate);
                statusMessage = configEnabled
                    ? "Asset proxy is listening on loopback."
                    : "Roblox is using the proxy for pass-through traffic; replacements are off.";
                appendWorkerLog(directory, statusMessage);
            } else {
                statusMessage = error;
                appendWorkerLog(directory, error);
            }
        } else if (!serverRequired && server) {
            server->stop();
            server.reset();
        }

        const bool inspectNewLaunch = !playerSessionActive && configEnabled && server;
        auto processes = findRobloxProcesses(inspectNewLaunch);
        if (!playerSessionActive && configEnabled && server && !processes.empty()) {
            auto candidate = std::find_if(processes.begin(), processes.end(),
                [&](const ProcessInfo& item) { return knownProcesses.count(item.pid) == 0; });
            if (candidate != processes.end()) {
                playerSessionActive = true;
                ProcessInfo launch = *candidate;
                std::string error;
                if (launch.commandLine.empty()) {
                    statusMessage = "A Roblox launch was detected, but its command line could not "
                                    "be read. It was left untouched to avoid losing the join target.";
                    appendWorkerLog(directory, statusMessage);
                } else {
                    activeBundle = certificateBundleFor(launch.executable);
                    if (patchCertificateBundle(directory, activeBundle,
                                               server->caCertificatePem(), error)) {
                        if (!terminateProcess(launch.pid)) {
                            statusMessage = "Roblox could not be restarted safely; the launch was "
                                            "left untouched.";
                            appendWorkerLog(directory, statusMessage);
                        } else {
                            DWORD relaunchedPid = 0;
                            if (launchRoblox(launch, server->port(), true, relaunchedPid, error)) {
                                knownProcesses.insert(relaunchedPid);
                                statusMessage = "Roblox restarted through the local asset proxy.";
                                appendWorkerLog(directory, statusMessage);
                            } else {
                                std::string proxyError = error;
                                std::string fallbackError;
                                if (launchRoblox(launch, 0, false, relaunchedPid, fallbackError)) {
                                    knownProcesses.insert(relaunchedPid);
                                    statusMessage = proxyError + " Roblox was relaunched without "
                                        "asset interception so the join could continue.";
                                } else {
                                    statusMessage = proxyError + " The fallback launch also failed: " +
                                        fallbackError;
                                }
                                appendWorkerLog(directory, statusMessage);
                            }
                        }
                    } else {
                        statusMessage = error;
                        appendWorkerLog(directory, error);
                    }
                }
            }
        }

        if (!processes.empty()) {
            for (const auto& process : processes) knownProcesses.insert(process.pid);
            if (playerSessionActive && !server && configEnabled) {
                statusMessage = "Roblox is running but the local proxy is unavailable.";
            }
        } else {
            knownProcesses.clear();
            if (playerSessionActive) {
                playerSessionActive = false;
                std::string error;
                if (!restoreCertificateBundles(directory, error)) {
                    statusMessage = error;
                    appendWorkerLog(directory, error);
                } else {
                    activeBundle.clear();
                    statusMessage = "Roblox closed; certificate backups restored.";
                    appendWorkerLog(directory, statusMessage);
                }
            }
        }

        if (now - lastStatusWrite >= std::chrono::seconds(1)) {
            lastStatusWrite = now;
            writeStatus(directory, configEnabled, server != nullptr,
                        server ? server->port() : 0, playerSessionActive, statusMessage);
        }
        if (parentExited && !playerSessionActive && processes.empty()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (server) server->stop();
    std::string finalRestoreError;
    if (!restoreCertificateBundles(directory, finalRestoreError)) {
        appendWorkerLog(directory, finalRestoreError);
        statusMessage = finalRestoreError;
    }
    writeStatus(directory, false, false, 0, false,
                finalRestoreError.empty() ? "Asset proxy worker stopped." : statusMessage);
    WSACleanup();
    CloseHandle(parent);
    CloseHandle(mutex);
    return finalRestoreError.empty() ? 0 : 1;
}

}

#endif
