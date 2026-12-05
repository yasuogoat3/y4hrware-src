#include "clip_updater.hpp"
#include "../update_security.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace {
constexpr const char* manifestUrl = "https://y4hrware.vercel.app/updates/latest.json";
constexpr const char* trustedPrefix = "https://y4hrware.vercel.app/updates/";

void appendClipUpdaterLog(const std::string& message) {
    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    const fs::path directory = localAppData && *localAppData
        ? fs::path(localAppData) / L"Y4hrware"
        : fs::temp_directory_path() / L"Y4hrware";
    std::error_code ec;
    fs::create_directories(directory, ec);
    if (ec) {
        OutputDebugStringA((std::string("Could not create Clip update log directory: ") +
            ec.message() + "\n").c_str());
        return;
    }
    std::ofstream output(directory / L"clip-self-check.log", std::ios::app);
    if (!output) {
        OutputDebugStringA("Could not open Clip update log.\n");
        return;
    }
    output << "[update] " << message << '\n';
    if (!output.good()) OutputDebugStringA("Could not write Clip update log.\n");
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool newer(const std::string& remote, const std::string& local) {
    return y4h_update_security::isSemanticVersionNewer(remote, local);
}

bool splitHttps(const std::string& url, std::wstring& host, std::wstring& path) {
    if (url.rfind("https://", 0) != 0) return false;
    const auto slash = url.find('/', 8); if (slash == std::string::npos) return false;
    host.assign(url.begin() + 8, url.begin() + slash); path.assign(url.begin() + slash, url.end()); return true;
}

bool download(const std::string& url, const fs::path& destination,
    const std::function<void(unsigned long long, unsigned long long)>& progress = {},
    const std::function<bool()>& cancelled = {}) {
    if (cancelled && cancelled()) return false;
    std::wstring host, path; if (!splitHttps(url, host, path)) return false;
    path += (path.find(L'?') == std::wstring::npos ? L"?" : L"&");
    path += L"cache=" + std::to_wstring(GetTickCount64());
    HINTERNET session = WinHttpOpen(L"Y4hrware Clip Updater/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (session) WinHttpSetTimeouts(session, 5000, 5000, 15000, 15000);
    HINTERNET connection = session ? WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, nullptr, nullptr,
        WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH) : nullptr;
    bool ok = request && WinHttpSendRequest(request, L"Cache-Control: no-cache\r\n", static_cast<DWORD>(-1L), nullptr, 0, 0, 0)
        && WinHttpReceiveResponse(request, nullptr);
    DWORD status{}, statusBytes = sizeof(status);
    if (ok) ok = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
        &status, &statusBytes, nullptr) && status >= 200 && status < 300;
    unsigned long long total = 0;
    wchar_t lengthBuffer[64]{}; DWORD lengthBytes = sizeof(lengthBuffer);
    if (ok && WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, lengthBuffer, &lengthBytes, nullptr)) {
        try { total = std::stoull(lengthBuffer); } catch (...) { total = 0; }
    }
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    std::vector<char> buffer(256 * 1024); DWORD available{}; unsigned long long downloaded = 0;
    constexpr unsigned long long maxDownloadBytes = 64ULL * 1024ULL * 1024ULL;
    if (total > maxDownloadBytes) ok = false;
    while (ok && WinHttpQueryDataAvailable(request, &available) && available) {
        if (downloaded + available > maxDownloadBytes) { ok = false; break; }
        if (cancelled && cancelled()) { ok = false; break; }
        DWORD read{}; const DWORD wanted = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
        if (!WinHttpReadData(request, buffer.data(), wanted, &read) || !read) { ok = false; break; }
        output.write(buffer.data(), read); ok = output.good(); downloaded += read;
        if (ok && progress) progress(downloaded, total);
    }
    output.close();
    if (request) WinHttpCloseHandle(request); if (connection) WinHttpCloseHandle(connection); if (session) WinHttpCloseHandle(session);
    if (!ok) { std::error_code ignored; fs::remove(destination, ignored); }
    return ok;
}

std::string sha256(const fs::path& path) {
    BCRYPT_ALG_HANDLE algorithm{}; BCRYPT_HASH_HANDLE hash{}; DWORD objectSize{}, bytes{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize), &bytes, 0) < 0) return {};
    std::vector<unsigned char> object(objectSize), digest(32);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectSize, nullptr, 0, 0) < 0) { BCryptCloseAlgorithmProvider(algorithm, 0); return {}; }
    std::ifstream input(path, std::ios::binary); std::vector<char> buffer(256 * 1024);
    while (input) { input.read(buffer.data(), buffer.size()); const auto count = input.gcount(); if (count > 0) BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()), static_cast<ULONG>(count), 0); }
    const bool ok = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    BCryptDestroyHash(hash); BCryptCloseAlgorithmProvider(algorithm, 0); if (!ok) return {};
    static constexpr char hex[] = "0123456789abcdef"; std::string result; result.reserve(64);
    for (auto byte : digest) { result.push_back(hex[byte >> 4]); result.push_back(hex[byte & 15]); } return result;
}
}

bool applyPendingClipUpdate() {
    int argc{}; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    const bool requested = argc == 6 && std::wstring(argv[1]) == L"--apply-clip-update";
    if (!requested) { LocalFree(argv); return false; }
#ifdef Y4H_DISABLE_AUTO_UPDATE
    LocalFree(argv);
    return true;
#endif
    const fs::path source(argv[0]), target(argv[2]);
    const DWORD parentPid = wcstoul(argv[3], nullptr, 10);
    const std::wstring expectedHashWide(argv[4]);
    const std::wstring installedVersionWide(argv[5]);
    const bool expectedHashIsAscii = std::all_of(expectedHashWide.begin(), expectedHashWide.end(),
        [](wchar_t character) { return character >= 0 && character <= 0x7f; });
    const bool installedVersionIsAscii = std::all_of(installedVersionWide.begin(),
        installedVersionWide.end(), [](wchar_t character) {
            return (character >= L'0' && character <= L'9') || character == L'.';
        });
    std::string expectedHash;
    std::string installedVersion;
    if (expectedHashIsAscii) {
        expectedHash.reserve(expectedHashWide.size());
        for (wchar_t character : expectedHashWide)
            expectedHash.push_back(static_cast<char>(character));
    }
    if (installedVersionIsAscii) {
        installedVersion.reserve(installedVersionWide.size());
        for (wchar_t character : installedVersionWide)
            installedVersion.push_back(static_cast<char>(character));
    }
    LocalFree(argv);
    std::array<std::uint64_t, 3> parsedVersion{};
    if (!expectedHashIsAscii || !installedVersionIsAscii ||
        !y4h_update_security::parseSemanticVersion(installedVersion, parsedVersion)) {
        MessageBoxW(nullptr, L"The signed Clip update hash or version is invalid.",
                    L"Y4hrware Clip", MB_OK | MB_ICONERROR);
        return true;
    }
    if (_wcsicmp(target.filename().c_str(), L"Y4hrware Clip.exe") != 0) return true;
    const std::string sourceHash = sha256(source);
    if (expectedHash.size() != 64 || sourceHash.empty() ||
        _stricmp(sourceHash.c_str(), expectedHash.c_str()) != 0) {
        MessageBoxW(nullptr, L"The signed Clip update package failed integrity verification.",
                    L"Y4hrware Clip", MB_OK | MB_ICONERROR);
        return true;
    }
    if (HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid)) { WaitForSingleObject(parent, 60000); CloseHandle(parent); }
    std::error_code ec; bool replaced = false;
    const fs::path stagedTarget = target.wstring() + L".new";
    fs::remove(stagedTarget, ec);
    for (int attempt = 0; attempt < 30 && !replaced; ++attempt) {
        ec.clear(); fs::copy_file(source, stagedTarget, fs::copy_options::overwrite_existing, ec);
        const bool verified = !ec && sha256(source) == sha256(stagedTarget);
        replaced = verified && MoveFileExW(stagedTarget.c_str(), target.c_str(),
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!replaced) Sleep(500);
    }
    if (replaced) {
        std::ofstream versionFile(target.parent_path() / "clip-version.txt", std::ios::trunc);
        versionFile << installedVersion;
        if (!versionFile.good())
            appendClipUpdaterLog("update helper could not update clip-version.txt; executable resource remains authoritative");
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, target.parent_path().c_str(), SW_SHOWNORMAL);
    } else {
        fs::remove(stagedTarget, ec);
        MessageBoxW(nullptr, L"Y4hrware Clip could not finish its update. Use Force Update in the launcher.", L"Y4hrware Clip", MB_ICONERROR);
    }
    MoveFileExW(source.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT); return true;
}

bool downloadAndLaunchClipUpdate(const std::string& currentVersion,
    const std::function<void(int, const std::string&)>& progress,
    const std::function<bool()>& cancelled) {
#ifdef Y4H_DISABLE_AUTO_UPDATE
    (void)currentVersion;
    (void)progress;
    (void)cancelled;
    return false;
#else
    wchar_t executable[MAX_PATH]{}; if (!GetModuleFileNameW(nullptr, executable, MAX_PATH)) return false;
    const fs::path current(executable); if (_wcsicmp(current.filename().c_str(), L"Y4hrware Clip.exe") != 0) return false;
    const fs::path manifest = fs::temp_directory_path() / ("y4h-clip-manifest-" + std::to_string(GetCurrentProcessId()) + ".json");
    const fs::path pending = fs::temp_directory_path() / ("y4h-clip-update-" + std::to_string(GetCurrentProcessId()) + ".exe");
    std::error_code ec; fs::remove(manifest, ec); fs::remove(pending, ec);
    if (!download(manifestUrl, manifest, {}, cancelled)) {
        appendClipUpdaterLog("update decision: app=clip installedVersion=" + currentVersion +
            " installedVersionSource=Y4H_APP_VERSION compile definition remoteVersion=unknown "
            "installedHash=unavailable expectedHash=unknown decision=skip reason=manifest download failed");
        return false;
    }
    try {
        std::ifstream input(manifest); const auto data = nlohmann::json::parse(input);
        fs::remove(manifest, ec);
        const std::string version = data.value("clipVersion",
            data.value("version", std::string()));
        const std::string url = data.value("clipExe", std::string());
        const std::string expected = lower(data.value("clipSha256", std::string()));
        const std::string payload = y4h_update_security::canonicalPayload(
            data.value("version", std::string{}), data.value("y4hrwareExe", std::string{}),
            data.value("sha256", std::string{}), data.value("clipExe", std::string{}),
            data.value("clipSha256", std::string{}), data.value("launcherVersion", std::string{}),
            data.value("launcherExe", std::string{}), data.value("launcherSha256", std::string{}),
            data.value("rollbackFromVersion", std::string{}));
        if (!y4h_update_security::verifyManifestSignature(payload,
                data.value("signatureAlgorithm", std::string{}),
                data.value("signature", std::string{}))) {
            appendClipUpdaterLog("update decision: app=clip installedVersion=" + currentVersion +
                " installedVersionSource=Y4H_APP_VERSION compile definition remoteVersion=" + version +
                " installedHash=unavailable expectedHash=" + expected +
                " decision=skip reason=core manifest signature invalid");
            return false;
        }

        const bool hasClipVersion = data.contains("clipVersion");
        if (hasClipVersion && !y4h_update_security::validClipManifest(
                version, url, expected,
                data.value("clipVersionSignatureAlgorithm", std::string{}),
                data.value("clipVersionSignature", std::string{}))) {
            appendClipUpdaterLog("update decision: app=clip installedVersion=" + currentVersion +
                " installedVersionSource=Y4H_APP_VERSION compile definition remoteVersion=" + version +
                " installedHash=unavailable expectedHash=" + expected +
                " decision=skip reason=Clip version signature invalid");
            return false;
        }
        if (url != std::string(trustedPrefix) + "y4hrware-clip.exe" || expected.size() != 64) {
            appendClipUpdaterLog("update decision: app=clip installedVersion=" + currentVersion +
                " installedVersionSource=Y4H_APP_VERSION compile definition remoteVersion=" + version +
                " installedHash=unavailable expectedHash=" + expected +
                " decision=skip reason=Clip URL or hash invalid");
            return false;
        }

        const std::string localHash = lower(sha256(current));
        const bool shouldUpdate = y4h_update_security::shouldInstallVersion(
            version, currentVersion, localHash, expected);
        const std::string reason = !localHash.empty() && localHash == expected
            ? "installed executable already matches manifest hash"
            : newer(version, currentVersion)
                ? "remote version is strictly newer"
                : "remote version is not strictly newer";
        appendClipUpdaterLog("update decision: app=clip installedVersion=" + currentVersion +
            " installedVersionSource=Y4H_APP_VERSION compile definition (apps/apps.json) "
            "remoteVersion=" + version + " installedHash=" +
            (localHash.empty() ? "unavailable" : localHash) + " expectedHash=" + expected +
            " decision=" + (shouldUpdate ? "update" : "skip") + " reason=" + reason);
        if (!shouldUpdate) {
            return false;
        }

        if (progress) progress(12, "Update found - " + version);
        if (progress) progress(28, "Downloading Y4hrware Clip");
        if (!download(url, pending, [&](unsigned long long received, unsigned long long total) {
                if (!progress) return;
                const int percent = total ? 28 + static_cast<int>((std::min(received, total) * 57) / total) : 55;
                progress(percent, "Downloading Y4hrware Clip");
            }, cancelled) || sha256(pending) != expected) { fs::remove(pending, ec); return false; }
        if (cancelled && cancelled()) { fs::remove(pending, ec); return false; }
        if (progress) progress(90, "Verifying update");
        const std::wstring arguments = L"--apply-clip-update \"" + current.wstring() + L"\" " +
            std::to_wstring(GetCurrentProcessId()) + L" \"" +
            std::wstring(expected.begin(), expected.end()) + L"\" \"" +
            std::wstring(version.begin(), version.end()) + L"\"";
        const bool launched = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", pending.c_str(), arguments.c_str(), current.parent_path().c_str(), SW_HIDE)) > 32;
        if (!launched) fs::remove(pending, ec); return launched;
    } catch (const std::exception& exception) {
        appendClipUpdaterLog("update decision: app=clip installedVersion=" + currentVersion +
            " installedVersionSource=Y4H_APP_VERSION compile definition remoteVersion=unknown "
            "installedHash=unavailable expectedHash=unknown decision=skip reason=" + exception.what());
        fs::remove(manifest, ec);
        fs::remove(pending, ec);
        return false;
    }
#endif
}