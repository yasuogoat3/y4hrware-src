// injector.cpp — Fast Flags injector implementation
// Ported from Python (SingletonInjector class) to native Win32 C++.
//
// Method 1 (FAST)  — module_base + RVA from fflags.json
// Method 2 (DEEP)  — FNV-1a hash-map walk via singleton pointer

#ifdef _WIN32

// Prevent windows.h from defining min/max macros that clash with std::min/max
#define NOMINMAX

#include "injector.hpp"
#include "fast_flag_numeric.hpp"
#include "settings_store.hpp" // for jsonExtractString / jsonExtractRaw

#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cctype>
#include <limits>
#include <unordered_set>

// WinHTTP for the remote offset download
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

// ── Remote offset fetcher ──────────────────────────────────────────────────
// Downloads https://offsets.imtheo.lol/Offsets/FFlags.json via WinHTTP,
// saves it as a local fflags.json, reloads the in-memory table, and
// returns metadata (version, count) to the caller.

// Small helper: extract a JSON string field from a flat JSON blob.
// Same logic as extractStringField in settings_store.cpp.
static bool httpJsonExtractStr(const std::string& json,
                                const std::string& key,
                                std::string& out) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return false;
    pos = json.find('"', pos);
    if (pos == std::string::npos) return false;
    size_t start = pos + 1;
    size_t end   = start;
    while (end < json.size()) {
        if (json[end] == '\\') { end += 2; continue; }
        if (json[end] == '"') break;
        end++;
    }
    out = json.substr(start, end - start);
    return true;
}

static bool httpJsonExtractNum(const std::string& json,
                                const std::string& key,
                                int& out) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return false;
    pos++;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) pos++;
    size_t start = pos;
    while (pos < json.size() && (json[pos] >= '0' && json[pos] <= '9')) pos++;
    if (pos == start) return false;
    try { out = std::stoi(json.substr(start, pos - start)); return true; }
    catch (...) { return false; }
}

static bool downloadOffsetJson(const wchar_t* host, const wchar_t* path, std::string& body) {
    HINTERNET hSession = WinHttpOpen(
        L"Y4hrware Offsets/2.2",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 5000, 5000, 8000, 8000);

    HINTERNET hConnect = WinHttpConnect(
        hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);

    HINTERNET hRequest = hConnect ? WinHttpOpenRequest(
        hConnect, L"GET", path,
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE) : nullptr;

    bool sent = hRequest && WinHttpSendRequest(
        hRequest,
        WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        && WinHttpReceiveResponse(hRequest, nullptr);

    DWORD status = 0;
    if (sent) {
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    }
    if (sent) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            constexpr size_t maxOffsetBytes = 8ULL * 1024ULL * 1024ULL;
            if (body.size() + avail > maxOffsetBytes) { sent = false; break; }
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (WinHttpReadData(hRequest, &chunk[0], avail, &read))
                body.append(chunk.data(), read);
        }
    }

    if (hRequest) WinHttpCloseHandle(hRequest);
    if (hConnect) WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return status >= 200 && status < 300 && !body.empty();
}

OffsetInfo fetchOffsetsFromRemote(const std::string& savePath,
                                  const std::string& expectedRobloxVersion) {
    OffsetInfo info;
    std::string body;
    auto validate = [&](const std::string& candidate, const std::string& source) {
        OffsetInfo parsed;
        parsed.source = source;
        httpJsonExtractStr(candidate, "Roblox Version", parsed.robloxVersion);
        httpJsonExtractStr(candidate, "Dumped At", parsed.dumpedAt);
        httpJsonExtractNum(candidate, "Total Offsets", parsed.totalOffsets);
        if (parsed.robloxVersion.empty() || parsed.totalOffsets <= 0 ||
            candidate.find("\"FFlagOffsets\"") == std::string::npos) return false;
        if (!expectedRobloxVersion.empty() && parsed.robloxVersion != expectedRobloxVersion) return false;
        info = std::move(parsed);
        return true;
    };

    const bool primaryDownloaded =
        downloadOffsetJson(L"offsets.imtheo.lol", L"/Offsets/FFlags.json", body);
    bool valid = primaryDownloaded && validate(body, "imtheo");
    if (!valid) {
        body.clear();
        const bool fallbackDownloaded = downloadOffsetJson(
            L"raw.githubusercontent.com",
            L"/yasuogoat3/y4hrware-offsets/main/FFlags.json",
            body);
        valid = fallbackDownloaded && validate(body, "github");
    }
    if (!valid) {
        info.error = "No valid offsets for Roblox " +
            (expectedRobloxVersion.empty() ? std::string("live") : expectedRobloxVersion) +
            " were available from imtheo or GitHub";
        return info;
    }

    {
        std::string dir = savePath;
        size_t slash = dir.find_last_of("/\\");
        if (slash != std::string::npos) {
            dir = dir.substr(0, slash);
            CreateDirectoryA(dir.c_str(), nullptr);
        }
    }
    {
        std::ofstream out(savePath, std::ios::binary | std::ios::trunc);
        if (!out) {
            info.error = "Cannot write to " + savePath;
            return info;
        }
        out << body;
    }

    info.success = true;
    return info;
}



// ── Byte patterns to locate the FFlag singleton ──────────────────────────
// Same list as the Python implementation (in order of specificity).
struct Pattern {
    std::vector<uint8_t> bytes;    // 0xFF = wildcard
    int relOff;   // offset of the 4-byte relative address within the match
    int nextOff;  // bytes after the start of the match that follow the rel32
};

static const std::vector<Pattern> kPatterns = {
    // 48 83 EC 38 48 8B 0D ?? ?? ?? ??
    {{ 0x48,0x83,0xEC,0x38,0x48,0x8B,0x0D },  7, 11},
    // 48 8B 0D ?? ?? ?? ?? 48 85 C9
    {{ 0x48,0x8B,0x0D,0xFF,0xFF,0xFF,0xFF,0x48,0x85,0xC9 }, 3, 7},
    // 48 8B 0D ?? ?? ?? ?? 4C 8B
    {{ 0x48,0x8B,0x0D,0xFF,0xFF,0xFF,0xFF,0x4C,0x8B },      3, 7},
    // 48 8B 05 ?? ?? ?? ?? 48 85 C0
    {{ 0x48,0x8B,0x05,0xFF,0xFF,0xFF,0xFF,0x48,0x85,0xC0 }, 3, 7},
    // 4C 8B 0D ?? ?? ?? ?? 49 8B
    {{ 0x4C,0x8B,0x0D,0xFF,0xFF,0xFF,0xFF,0x49,0x8B },      3, 7},
    // 48 83 EC 28 48 8B 0D
    {{ 0x48,0x83,0xEC,0x28,0x48,0x8B,0x0D },  7, 11},
    // 48 83 EC 20 48 8B 0D
    {{ 0x48,0x83,0xEC,0x20,0x48,0x8B,0x0D },  7, 11},
    // 53 48 83 EC 20 48 8B 0D
    {{ 0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x0D }, 8, 12},
};

// ── FNV-1a 64-bit ─────────────────────────────────────────────────────────
uint64_t FastFlagInjector::fnv1a64(const std::string& s) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    return h;
}

int32_t FastFlagInjector::clampI32(int64_t v) {
    if (v < INT32_MIN) return INT32_MIN;
    if (v > INT32_MAX) return INT32_MAX;
    return static_cast<int32_t>(v);
}

// ── Type inference (mirrors Python _guess_type / _infer_type) ─────────────
FastFlagInjector::FType FastFlagInjector::guessType(const std::string& name) {
    static const struct { const char* pfx; FType t; } kPfx[] = {
        {"FFlag",    FType::Bool  }, {"DFFlag",   FType::Bool  }, {"SFFlag", FType::Bool},
        {"FInt",     FType::Int   }, {"DFInt",    FType::Int   }, {"SFInt", FType::Int},
        {"FLog",     FType::Int   }, {"DFLog",    FType::Int   }, {"SFLog", FType::Int},
        {"FString",  FType::String}, {"DFString", FType::String}, {"SFString", FType::String},
    };
    for (auto& p : kPfx)
        if (name.rfind(p.pfx, 0) == 0) return p.t;
    return FType::Int;
}

FastFlagInjector::FType FastFlagInjector::inferType(
        const std::string& name, const std::string& rawValue,
        int32_t& outInt, float& outFloat) {

    FType t = guessType(name);
    std::string v = rawValue;
    // lower-case copy for comparison
    std::string vl = v;
    std::transform(vl.begin(), vl.end(), vl.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });

    if (t == FType::String) return FType::String;

    // Unprefixed numeric 0/1 values are usually integers; only explicit
    // boolean text or a boolean flag prefix should select the 1-byte write.
    if (vl == "true")  { outInt = 1; return FType::Bool; }
    if (vl == "false") { outInt = 0; return FType::Bool; }

    if (t == FType::Bool) {
        if (vl == "1") { outInt = 1; return FType::Bool; }
        if (vl == "0") { outInt = 0; return FType::Bool; }
        return FType::Unknown;
    }

    y4h::FastFlagNumericValue parsed;
    if (!y4h::parseFastFlagNumericValue(v, parsed)) return FType::Unknown;
    if (parsed.isFloat) {
        outFloat = parsed.floating;
        return FType::Float;
    }
    outInt = clampI32(parsed.integer);
    return FType::Int;
}

// ── Constructor / Destructor ──────────────────────────────────────────────
FastFlagInjector::FastFlagInjector()  = default;
FastFlagInjector::~FastFlagInjector() { detach(); }

// ── Memory helpers ────────────────────────────────────────────────────────
bool FastFlagInjector::readMem(uintptr_t addr, void* buf, SIZE_T n) const {
    if (!hProcess_ || !addr) return false;
    SIZE_T rd = 0;
    return ReadProcessMemory(hProcess_,
        reinterpret_cast<LPCVOID>(addr), buf, n, &rd) && rd == n;
}

uint64_t FastFlagInjector::readU64(uintptr_t addr) const {
    uint64_t v = 0;
    readMem(addr, &v, 8);
    return v;
}

bool FastFlagInjector::writeMem(uintptr_t addr, const void* buf, SIZE_T n) const {
    if (!hProcess_ || !addr) return false;
    SIZE_T wr = 0;
    return WriteProcessMemory(hProcess_,
        reinterpret_cast<LPVOID>(addr), buf, n, &wr) && wr == n;
}

bool FastFlagInjector::isValidPtr(uintptr_t p) const {
    return p && p > 0x10000ULL && p < 0x7FFFFFFFFFFFULL;
}

// ── Offset loading ────────────────────────────────────────────────────────
bool FastFlagInjector::loadOffsets(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        lastError_ = "Cannot open " + path;
        return false;
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    std::string json = buf.str();
    FlagOffsets parsedOffsets{};
    const auto parseAddress = [](const std::string& value, uintptr_t& address) {
        try {
            size_t parsed = 0;
            const unsigned long long result = std::stoull(value, &parsed, 0);
            if (parsed != value.size() || result > std::numeric_limits<uintptr_t>::max()) return false;
            address = static_cast<uintptr_t>(result);
            return true;
        } catch (const std::exception&) {
            return false;
        }
    };

    // We need to navigate: { "FFlagOffsets": { "FFlagList": { ... }, "FFlags": { ... } } }
    // Use the shared jsonExtractRaw helper from settings_store.
    std::string fflagOffsetsRaw;
    if (!jsonExtractRaw(json, "FFlagOffsets", fflagOffsetsRaw)) {
        lastError_ = "fflags.json: 'FFlagOffsets' key not found";
        return false;
    }
    if (!jsonExtractString(json, "Roblox Version", parsedOffsets.robloxVersion) ||
        parsedOffsets.robloxVersion.rfind("version-", 0) != 0) {
        lastError_ = "fflags.json: valid 'Roblox Version' metadata is required";
        return false;
    }

    // --- FFlagList sub-object ---
    std::string fflagListRaw;
    if (jsonExtractRaw(fflagOffsetsRaw, "FFlagList", fflagListRaw)) {
        std::string val;
        if (jsonExtractRaw(fflagListRaw, "ToValue", val) && !parseAddress(val, parsedOffsets.toValue)) {
            lastError_ = "fflags.json: invalid FFlagList.ToValue offset";
            return false;
        }
        if (jsonExtractRaw(fflagListRaw, "ToFlag", val) && !parseAddress(val, parsedOffsets.toFlag)) {
            lastError_ = "fflags.json: invalid FFlagList.ToFlag offset";
            return false;
        }
        if (jsonExtractRaw(fflagListRaw, "Pointer", val) && !parseAddress(val, parsedOffsets.listPointer)) {
            lastError_ = "fflags.json: invalid FFlagList.Pointer offset";
            return false;
        }
    }

    // --- FFlags object: iterate key-value pairs ---
    // We parse manually: find "FFlags" object, then iterate "name": number pairs.
    std::string fflagsRaw;
    if (!jsonExtractRaw(fflagOffsetsRaw, "FFlags", fflagsRaw)) {
        lastError_ = "fflags.json: 'FFlags' key not found";
        return false;
    }

    // Simple manual parser for {"name": 0xDEAD, ...}
    parsedOffsets.flags.clear();
    size_t pos = 0;
    // Skip opening '{'
    while (pos < fflagsRaw.size() && fflagsRaw[pos] != '{') pos++;
    pos++; // skip '{'

    while (pos < fflagsRaw.size() && fflagsRaw[pos] != '}') {
        // skip whitespace/commas
        while (pos < fflagsRaw.size() &&
               (fflagsRaw[pos] == ',' || std::isspace((unsigned char)fflagsRaw[pos])))
            pos++;
        if (pos >= fflagsRaw.size() || fflagsRaw[pos] == '}') break;

        // parse key
        if (fflagsRaw[pos] != '"') { pos++; continue; }
        pos++; // skip '"'
        size_t keyStart = pos;
        while (pos < fflagsRaw.size() && fflagsRaw[pos] != '"') {
            if (fflagsRaw[pos] == '\\') pos++;
            pos++;
        }
        std::string key = fflagsRaw.substr(keyStart, pos - keyStart);
        if (pos < fflagsRaw.size()) pos++; // skip closing '"'

        // skip ':'
        while (pos < fflagsRaw.size() && fflagsRaw[pos] != ':') pos++;
        pos++;
        while (pos < fflagsRaw.size() && std::isspace((unsigned char)fflagsRaw[pos])) pos++;

        // parse value (number, hex, or quoted string)
        uintptr_t rva = 0;
        if (pos < fflagsRaw.size() && fflagsRaw[pos] == '"') {
            // quoted value like "0x1234"
            pos++;
            size_t vs = pos;
            while (pos < fflagsRaw.size() && fflagsRaw[pos] != '"') pos++;
            std::string vs2 = fflagsRaw.substr(vs, pos - vs);
            if (pos < fflagsRaw.size()) pos++;
            if (!parseAddress(vs2, rva)) {
                lastError_ = "fflags.json: invalid offset for " + key;
                return false;
            }
        } else {
            size_t vs = pos;
            while (pos < fflagsRaw.size() && fflagsRaw[pos] != ',' && fflagsRaw[pos] != '}') pos++;
            std::string vs2 = fflagsRaw.substr(vs, pos - vs);
            // trim
            while (!vs2.empty() && std::isspace((unsigned char)vs2.back())) vs2.pop_back();
            if (!parseAddress(vs2, rva)) {
                lastError_ = "fflags.json: invalid offset for " + key;
                return false;
            }
        }

        if (!key.empty() && rva)
            parsedOffsets.flags[key] = rva;
    }

    if (parsedOffsets.flags.empty()) {
        lastError_ = "fflags.json: no valid flag offsets were found";
        return false;
    }
    offsets_ = std::move(parsedOffsets);
    lastError_.clear();
    return true;
}

// ── Process attachment ────────────────────────────────────────────────────
static bool processMatchesOffsetVersion(HANDLE process, const std::string& version) {
    std::vector<wchar_t> imagePath(32768, L'\0');
    DWORD pathLength = static_cast<DWORD>(imagePath.size());
    if (!QueryFullProcessImageNameW(process, 0, imagePath.data(), &pathLength)) return false;

    const std::wstring fullPath(imagePath.data(), pathLength);
    const size_t executableSeparator = fullPath.find_last_of(L"\\/");
    if (executableSeparator == std::wstring::npos || executableSeparator == 0) return false;
    const size_t versionSeparator = fullPath.find_last_of(L"\\/", executableSeparator - 1);
    if (versionSeparator == std::wstring::npos) return false;
    const std::wstring directoryVersion = fullPath.substr(
        versionSeparator + 1, executableSeparator - versionSeparator - 1);
    const std::wstring expectedVersion(version.begin(), version.end());
    return CompareStringOrdinal(directoryVersion.c_str(), -1, expectedVersion.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool FastFlagInjector::attach(bool verbose) {
    detach();
    if (offsets_.robloxVersion.empty()) {
        lastError_ = "Fast Flag offsets have no Roblox build version. Refresh offsets before injecting.";
        if (verbose) appendAppDebugLog("[inject] Attach rejected: " + lastError_);
        return false;
    }
    if (verbose) appendAppDebugLog("[inject] Looking for Roblox build " + offsets_.robloxVersion);

    // Match the executable's version directory to the version used to dump the offsets.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        lastError_ = "CreateToolhelp32Snapshot failed";
        return false;
    }
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool foundClient = false;
    bool foundMatchingVersion = false;
    bool foundVersionMismatch = false;
    DWORD lastOpenError = ERROR_SUCCESS;
    const DWORD access = PROCESS_VM_READ | PROCESS_VM_WRITE |
                         PROCESS_VM_OPERATION | PROCESS_QUERY_LIMITED_INFORMATION;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (wcscmp(pe.szExeFile, L"RobloxPlayerBeta.exe") == 0) {
                foundClient = true;
                HANDLE candidate = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                if (!candidate) {
                    lastOpenError = GetLastError();
                    continue;
                }
                const bool matches = processMatchesOffsetVersion(candidate, offsets_.robloxVersion);
                CloseHandle(candidate);
                if (!matches) {
                    foundVersionMismatch = true;
                    continue;
                }

                foundMatchingVersion = true;
                hProcess_ = OpenProcess(access, FALSE, pe.th32ProcessID);
                if (!hProcess_) {
                    lastOpenError = GetLastError();
                    continue;
                }
                pid_ = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    if (!hProcess_) {
        if (foundMatchingVersion && lastOpenError != ERROR_SUCCESS) {
            lastError_ = "Could not open the matching Roblox client. Error: " +
                std::to_string(lastOpenError);
        } else if (foundVersionMismatch) {
            lastError_ = "The running Roblox build does not match offsets for " +
                offsets_.robloxVersion + ". Refresh offsets for the running client build.";
        } else if (foundClient && lastOpenError != ERROR_SUCCESS) {
            lastError_ = "Could not open the matching Roblox client. Error: " +
                std::to_string(lastOpenError);
        } else {
            lastError_ = "A matching RobloxPlayerBeta.exe build was not found.";
        }
        if (verbose) appendAppDebugLog("[inject] Attach failed: " + lastError_);
        return false;
    }

    // Find module base & size
    HANDLE msnap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid_);
    if (msnap != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        if (Module32FirstW(msnap, &me)) {
            do {
                if (wcscmp(me.szModule, L"RobloxPlayerBeta.exe") == 0) {
                    moduleBase_ = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                    moduleSize_ = me.modBaseSize;
                    break;
                }
            } while (Module32NextW(msnap, &me));
        }
        CloseHandle(msnap);
    }

    if (!moduleBase_) {
        lastError_ = "Could not find module base";
        if (verbose) appendAppDebugLog("[inject] Attach failed: " + lastError_);
        detach();
        return false;
    }

    valPtrCache_.clear();
    cachedSingleton_ = 0;
    lastError_.clear();
    if (verbose) {
        appendAppDebugLog("[inject] Attached to matching Roblox process; module base=" +
                          std::to_string(moduleBase_) + ", size=" + std::to_string(moduleSize_));
    }
    return true;
}

void FastFlagInjector::detach() {
    if (hProcess_) {
        CloseHandle(hProcess_);
        hProcess_ = nullptr;
    }
    pid_             = 0;
    moduleBase_      = 0;
    moduleSize_      = 0;
    cachedSingleton_ = 0;
    valPtrCache_.clear();
}

bool FastFlagInjector::isAlive() const {
    if (!hProcess_) return false;
    DWORD ec = 0;
    return GetExitCodeProcess(hProcess_, &ec) && ec == STILL_ACTIVE;
}

// ── Method 1 : direct offset ──────────────────────────────────────────────
uintptr_t FastFlagInjector::valPtrViaOffset(const std::string& name) const {
    auto it = offsets_.flags.find(name);
    if (it == offsets_.flags.end()) {
        // Try stripping known prefixes
        static const char* kPfx[] = {
            "FFlag","DFFlag","SFFlag",
            "FInt","DFInt","SFInt",
            "FLog","DFLog","SFLog",
            "FString","DFString","SFString", nullptr
        };
        for (int i = 0; kPfx[i]; i++) {
            std::string pfx = kPfx[i];
            if (name.rfind(pfx, 0) == 0) {
                std::string clean = name.substr(pfx.size());
                it = offsets_.flags.find(clean);
                if (it != offsets_.flags.end()) break;
                // Also try other prefixes + clean
                for (int j = 0; kPfx[j]; j++) {
                    it = offsets_.flags.find(std::string(kPfx[j]) + clean);
                    if (it != offsets_.flags.end()) break;
                }
                if (it != offsets_.flags.end()) break;
            }
        }
    }
    if (it == offsets_.flags.end()) return 0;
    if (moduleSize_ < sizeof(uint32_t) || it->second > moduleSize_ - sizeof(uint32_t) ||
        it->second > std::numeric_limits<uintptr_t>::max() - moduleBase_) return 0;
    return moduleBase_ + it->second;
}

// ── Method 2 : singleton lookup ──────────────────────────────────────────
// Priority order (mirrors Python exactly):
//   1. listPointer from fflags.json  — most reliable, comes from the offset DB
//   2. Pattern scan fallback          — for older builds without listPointer
uintptr_t FastFlagInjector::getSingleton() {
    if (cachedSingleton_) {
        // Validate both map fields before reusing a cached singleton.
        uint64_t mList = readU64(cachedSingleton_ + 24);
        uint64_t mMask = readU64(cachedSingleton_ + 48);
        if (isValidPtr(static_cast<uintptr_t>(mList)) &&
            mMask > 0 && mMask < 0x100000) {
            appendAppDebugLog("[inject] Reusing runtime flag-map singleton");
            return cachedSingleton_;
        }
        appendAppDebugLog("[inject] Cached runtime flag-map singleton is stale");
        cachedSingleton_ = 0; // stale — re-scan
    }
    if (!moduleBase_ || !moduleSize_) {
        appendAppDebugLog("[inject] Cannot locate flag map: Roblox module is unavailable");
        return 0;
    }

    // ---- Priority 1: listPointer RVA from fflags.json ----
    // The offset DB provides a direct RVA to the 8-byte singleton pointer.
    // This is the most reliable method and should always succeed when the DB
    // is up to date with the current Roblox version.
    if (offsets_.listPointer && moduleSize_ >= sizeof(uint64_t) &&
        offsets_.listPointer <= moduleSize_ - sizeof(uint64_t) &&
        offsets_.listPointer <= std::numeric_limits<uintptr_t>::max() - moduleBase_) {
        uint64_t ptr = readU64(moduleBase_ + offsets_.listPointer);
        if (isValidPtr(ptr)) {
            uint64_t mList = readU64(static_cast<uintptr_t>(ptr) + 24);
            uint64_t mMask = readU64(static_cast<uintptr_t>(ptr) + 48);
            if (isValidPtr(static_cast<uintptr_t>(mList)) && mMask > 0 && mMask < 0x100000) {
                cachedSingleton_ = static_cast<uintptr_t>(ptr);
                appendAppDebugLog("[inject] Located runtime flag-map singleton through listPointer RVA " +
                                  std::to_string(offsets_.listPointer));
                return cachedSingleton_;
            }
        }
    }

    // ---- Priority 2: byte-pattern scan (fallback) ----
    appendAppDebugLog("[inject] listPointer unavailable or invalid; scanning Roblox module patterns");
    const SIZE_T PAGE = 0x10000;
    SIZE_T total = std::min(moduleSize_, (SIZE_T)0x800000);

    size_t patternIndex = 0;
    for (const auto& pat : kPatterns) {
        ++patternIndex;
        size_t plen = pat.bytes.size();
        SIZE_T offset = 0;

        while (offset < total) {
            SIZE_T chunkSz = std::min(PAGE, total - offset);
            std::vector<uint8_t> chunk(chunkSz);
            if (!readMem(moduleBase_ + offset, chunk.data(), chunkSz)) {
                offset += PAGE;
                continue;
            }

            for (SIZE_T i = 0; i + plen + 8 <= chunkSz; i++) {
                bool match = true;
                for (size_t j = 0; j < plen; j++) {
                    if (pat.bytes[j] != 0xFF && chunk[i+j] != pat.bytes[j]) {
                        match = false; break;
                    }
                }
                if (!match) continue;

                if (i + pat.relOff + 4 > chunkSz) continue;
                int32_t rel = 0;
                memcpy(&rel, chunk.data() + i + pat.relOff, 4);
                uintptr_t absPtr = moduleBase_ + offset + i + pat.nextOff + rel;
                if (!isValidPtr(absPtr)) continue;

                uint64_t val = readU64(absPtr);
                if (!isValidPtr(val)) continue;

                uint64_t mList = readU64(val + 24);
                uint64_t mMask = readU64(val + 48);
                if (isValidPtr(mList) && mMask > 0 && mMask < 0x100000) {
                    cachedSingleton_ = static_cast<uintptr_t>(val);
                    appendAppDebugLog("[inject] Located runtime flag-map singleton with module pattern " +
                                      std::to_string(patternIndex));
                    return cachedSingleton_;
                }
            }
            offset += PAGE;
        }
    }

    appendAppDebugLog("[inject] Runtime flag-map singleton was not found");
    return 0;
}

// ── Method 2 : hashmap walk ───────────────────────────────────────────────
// First probes expected hash buckets, then scans the bucket array if Roblox's
// runtime hash differs from the offset lookup's assumed FNV-1a hash.
//   m_list = u64(singleton + 24)
//   m_mask = u64(singleton + 48)
//   bucket = u64(m_list + (hash(name) & m_mask)*16 + 8)
//   Per node:
//     next    = i64(node +  8)
//     str_ptr = u64(node + 16)  (ptr if capacity>15, else inline)
//     str_sz  = i64(node + 32)
//     str_alc = i64(node + 40)
//     flag    = u64(node + ToFlag)
//   value written at flag + ToValue
uintptr_t FastFlagInjector::findInMap(
        uintptr_t sPtr, const std::vector<std::string>& names,
        std::string* matchedName) {
    uint64_t mList = readU64(sPtr + 24);
    uint64_t mMask = readU64(sPtr + 48);
    if (!isValidPtr(static_cast<uintptr_t>(mList)) || !mMask || mMask >= 0x100000)
        return 0;

    constexpr uint64_t kBucketSize = 16;
    constexpr uint64_t kBucketChunkBytes = 64 * 1024;
    constexpr uint64_t kMaxVisitedNodes = 1'000'000;
    const uint64_t bucketCount = mMask + 1;
    uint64_t mEnd   = readU64(sPtr + 8);
    std::unordered_set<std::string> candidates(names.begin(), names.end());
    std::unordered_set<uint64_t> visitedNodes;
    uint64_t activeBucket = 0;
    uint64_t nodesExamined = 0;
    uint64_t bucketsExamined = 0;
    const ULONGLONG lookupStarted = GetTickCount64();
    std::ostringstream begin;
    begin << "[inject] Runtime map lookup started: mask=0x" << std::hex << mMask
          << std::dec << ", buckets=" << bucketCount << ", candidates=";
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) begin << '|';
        begin << names[i];
    }
    appendAppDebugLog(begin.str());

    auto findInChain = [&](uint64_t node) -> uintptr_t {
        for (uint64_t iter = 0; node && node != mEnd &&
             iter < kMaxVisitedNodes && visitedNodes.insert(node).second; ++iter) {
            if (!isValidPtr(static_cast<uintptr_t>(node))) break;

            uint8_t entry[64] = {};
            if (!readMem(static_cast<uintptr_t>(node), entry, sizeof(entry))) break;
            ++nodesExamined;

            int64_t strSz = 0;
            int64_t strAlc = 0;
            memcpy(&strSz, entry + 32, sizeof(strSz));
            memcpy(&strAlc, entry + 40, sizeof(strAlc));

            if (strSz > 0 && strSz < 256) {
                std::string candidate(static_cast<size_t>(strSz), '\0');
                bool keyRead = false;
                if (strAlc > 15) {
                    uint64_t strPtr = 0;
                    memcpy(&strPtr, entry + 16, sizeof(strPtr));
                    if (isValidPtr(static_cast<uintptr_t>(strPtr))) {
                        keyRead = readMem(static_cast<uintptr_t>(strPtr),
                                          &candidate[0], candidate.size());
                    }
                } else {
                    memcpy(&candidate[0], entry + 16, candidate.size());
                    keyRead = true;
                }

                if (keyRead && candidates.find(candidate) != candidates.end()) {
                    uint64_t flag = 0;
                    if (offsets_.toFlag > sizeof(entry) - sizeof(flag)) {
                        appendAppDebugLog("[inject] Runtime entry matched " + candidate +
                                          " but ToFlag exceeds the entry layout");
                        return 0;
                    }
                    memcpy(&flag, entry + offsets_.toFlag, sizeof(flag));
                    if (!isValidPtr(static_cast<uintptr_t>(flag)) ||
                        offsets_.toValue > std::numeric_limits<uintptr_t>::max() -
                            static_cast<uintptr_t>(flag)) {
                        appendAppDebugLog("[inject] Runtime entry matched " + candidate +
                                          " but its flag pointer is invalid");
                        return 0;
                    }
                    const uintptr_t valuePtr =
                        static_cast<uintptr_t>(flag) + offsets_.toValue;
                    if (!isValidPtr(valuePtr)) {
                        appendAppDebugLog("[inject] Runtime entry matched " + candidate +
                                          " but its value pointer is invalid");
                        return 0;
                    }
                    if (matchedName) *matchedName = candidate;
                    std::ostringstream found;
                    found << "[inject] Runtime entry matched key=" << candidate
                          << ", bucket=" << activeBucket << ", ToFlag=0x" << std::hex
                          << offsets_.toFlag << ", ToValue=0x" << offsets_.toValue
                          << ", value address=0x" << valuePtr;
                    appendAppDebugLog(found.str());
                    return valuePtr;
                }
            }

            int64_t next = 0;
            memcpy(&next, entry + 8, sizeof(next));
            node = next > 0 ? static_cast<uint64_t>(next) : 0;
        }
        return 0;
    };

    for (const auto& name : names) {
        const uint64_t bucketIndex = fnv1a64(name) & mMask;
        activeBucket = bucketIndex;
        ++bucketsExamined;
        if (bucketIndex > (std::numeric_limits<uintptr_t>::max() -
                           static_cast<uintptr_t>(mList) - 8) / kBucketSize) continue;
        const uintptr_t bucketAddress = static_cast<uintptr_t>(mList) +
            static_cast<uintptr_t>(bucketIndex * kBucketSize) + 8;
        const uint64_t node = readU64(bucketAddress);
        const uintptr_t valuePtr = findInChain(node);
        if (valuePtr) return valuePtr;
    }

    appendAppDebugLog("[inject] Expected-hash bucket probes found no matching entry; scanning runtime buckets");
    const uint64_t bucketsPerChunk = kBucketChunkBytes / kBucketSize;
    uint64_t chunkIndex = 0;
    for (uint64_t firstBucket = 0; firstBucket < bucketCount;
         firstBucket += bucketsPerChunk) {
        const uint64_t chunkBuckets =
            std::min(bucketsPerChunk, bucketCount - firstBucket);
        const uint64_t chunkOffset = firstBucket * kBucketSize;
        if (chunkOffset > std::numeric_limits<uintptr_t>::max() -
                          static_cast<uintptr_t>(mList)) return 0;
        std::vector<uint8_t> bucketBytes(
            static_cast<size_t>(chunkBuckets * kBucketSize));
        if (!readMem(static_cast<uintptr_t>(mList) +
                         static_cast<uintptr_t>(chunkOffset),
                     bucketBytes.data(), bucketBytes.size())) {
            ++chunkIndex;
            continue;
        }

        for (uint64_t bucket = 0; bucket < chunkBuckets; ++bucket) {
            activeBucket = firstBucket + bucket;
            ++bucketsExamined;
            uint64_t node = 0;
            memcpy(&node, bucketBytes.data() + bucket * kBucketSize + 8,
                   sizeof(node));
            const uintptr_t valuePtr = findInChain(node);
            if (valuePtr) return valuePtr;
        }
        if (chunkIndex % 16 == 0) {
            appendAppDebugLog("[inject] Runtime bucket scan progress: " +
                std::to_string(std::min<uint64_t>(firstBucket + chunkBuckets, bucketCount)) +
                "/" + std::to_string(bucketCount) + " buckets, " +
                std::to_string(nodesExamined) + " entries inspected");
        }
        ++chunkIndex;
    }
    appendAppDebugLog("[inject] Runtime map lookup found no matching key after " +
        std::to_string(bucketsExamined) + " buckets and " +
        std::to_string(nodesExamined) + " entries (" +
        std::to_string(GetTickCount64() - lookupStarted) + " ms)");
    return 0;
}

uintptr_t FastFlagInjector::valPtrViaSingleton(const std::string& name,
                                               std::string* matchedName) {
    uintptr_t s = getSingleton();
    if (!s) {
        appendAppDebugLog("[inject] Runtime lookup could not get a flag-map singleton for " + name);
        return 0;
    }

    // Build variant list: exact name + all prefix/stripped combos
    static const char* kPfx[] = {
        "FFlag","DFFlag","SFFlag",
        "FInt","DFInt","SFInt",
        "FLog","DFLog","SFLog",
        "FString","DFString","SFString", nullptr
    };

    std::string clean = name;
    for (int i = 0; kPfx[i]; i++) {
        std::string pfx = kPfx[i];
        if (name.rfind(pfx, 0) == 0) {
            clean = name.substr(pfx.size());
            break;
        }
    }

    std::vector<std::string> variants;
    auto tryAdd = [&](const std::string& v) {
        for (auto& x : variants) if (x == v) return;
        variants.push_back(v);
    };
    tryAdd(name);
    tryAdd(clean);
    for (int i = 0; kPfx[i]; i++) {
        tryAdd(std::string(kPfx[i]) + clean);
    }

    return findInMap(s, variants, matchedName);
}

// ── Combined flag lookup ──────────────────────────────────────────────────
uintptr_t FastFlagInjector::findFlag(const std::string& name) {
    auto it = valPtrCache_.find(name);
    if (it != valPtrCache_.end()) return it->second;

    // Method 1
    uintptr_t vp = valPtrViaOffset(name);
    // Method 2 fallback
    if (!vp) vp = valPtrViaSingleton(name, nullptr);

    if (vp) valPtrCache_[name] = vp;
    return vp;
}

// ── Write helpers ─────────────────────────────────────────────────────────
bool FastFlagInjector::writeValue(uintptr_t valPtr, uint8_t v) {
    return writeMem(valPtr, &v, sizeof(v));
}
bool FastFlagInjector::writeValue(uintptr_t valPtr, int32_t v) {
    return writeMem(valPtr, &v, sizeof(v));
}
bool FastFlagInjector::writeValue(uintptr_t valPtr, float v) {
    return writeMem(valPtr, &v, sizeof(v));
}

// ── Public: applyAll ──────────────────────────────────────────────────────
// Resolve flags only through direct offsets; never scan Roblox's runtime map.
// Cache is cleared only on successful writes, exactly like Python.
InjectResult FastFlagInjector::applyAll(
        const std::unordered_map<std::string,std::string>& flags, bool verbose) {
    InjectResult result;
    std::unordered_map<std::string, std::string> supportedFlags;
    if (verbose) {
        appendAppDebugLog("[inject] Begin applyAll with " + std::to_string(flags.size()) +
                          " flag(s); offset version=" + offsets_.robloxVersion);
    }

    for (const auto& [name, rawValue] : flags) {
        int32_t iVal = 0;
        float fVal = 0.f;
        const FType ftype = inferType(name, rawValue, iVal, fVal);
        if (ftype == FType::String || ftype == FType::Unknown) {
            ++result.skipped;
            if (verbose) {
                appendAppDebugLog("[inject] Skipping unsupported string or value " +
                                  name + "=" + rawValue);
            }
            continue;
        }
        supportedFlags.emplace(name, rawValue);
    }

    if (supportedFlags.empty()) {
        lastError_.clear();
        if (verbose) {
            appendAppDebugLog("[inject] No numeric or boolean flags to apply; skipped=" +
                              std::to_string(result.skipped));
        }
        return result;
    }

    if (!hProcess_ || !isAlive()) {
        detach();
        if (!attach(verbose)) {
            result.lastError = lastError_;
            result.fail = static_cast<int>(supportedFlags.size());
            if (verbose) appendAppDebugLog("[inject] Aborted before lookup: " + lastError_);
            return result;
        }
    }

    // Clear cache before batch (Python: flag_cache.clear() at top of apply_flags)
    valPtrCache_.clear();

    // ---- Phase 1: resolve all flags via direct offset (no Roblox memory reads) ----
    struct Resolved { uintptr_t vp; int32_t iVal; float fVal; FType ftype; };
    std::vector<std::pair<std::string, Resolved>> phase1;
    std::vector<std::string> unresolvedNames;

    auto logWriteReadback = [&](const std::string& name, const std::string& method,
                                uintptr_t valuePtr, const std::string& rawValue,
                                const void* expectedBytes, SIZE_T byteCount,
                                bool writeSucceeded) {
        uint8_t actualBytes[sizeof(uint32_t)] = {};
        const bool readSucceeded = writeSucceeded &&
            readMem(valuePtr, actualBytes, byteCount);
        const bool matches = readSucceeded &&
            memcmp(actualBytes, expectedBytes, byteCount) == 0;
        std::ostringstream message;
        message << "[inject] " << name << "=" << rawValue << " via " << method
                << ", value address=0x" << std::hex << valuePtr << std::dec
                << ", bytes=" << byteCount
                << ", WriteProcessMemory=" << (writeSucceeded ? "success" : "FAILED")
                << ", read-back=" << (matches ? "matches" :
                    (readSucceeded ? "MISMATCH" : "unavailable"));
        if (matches)
            message << " (write verified at that address; Roblox effect is not verified)";
        if (verbose) appendAppDebugLog(message.str());
    };

    for (const auto& [name, rawValue] : supportedFlags) {
        int32_t iVal = 0; float fVal = 0.f;
        FType ftype = inferType(name, rawValue, iVal, fVal);

        uintptr_t vp = valPtrViaOffset(name); // pure arithmetic, no Roblox reads
        if (vp) {
            phase1.push_back({name, {vp, iVal, fVal, ftype}});
            valPtrCache_[name] = vp;
            if (verbose) {
                appendAppDebugLog("[inject] " + name + " resolved through direct offset RVA " +
                                  std::to_string(vp - moduleBase_));
            }
        } else {
            if (verbose) {
                appendAppDebugLog("[inject] No direct offset for " + name +
                                  "; skipping runtime lookup");
            }
            unresolvedNames.push_back(name);
            result.fail++;
        }
    }

    // ---- Phase 1 writes ----
    for (auto& [name, r] : phase1) {
        uint8_t boolValue = static_cast<uint8_t>(r.iVal != 0);
        const bool isBool = r.ftype == FType::Bool;
        const bool isFloat = r.ftype == FType::Float;
        const SIZE_T byteCount = isBool ? sizeof(boolValue) : sizeof(uint32_t);
        const void* expected = isBool
            ? static_cast<const void*>(&boolValue)
            : (isFloat ? static_cast<const void*>(&r.fVal)
                       : static_cast<const void*>(&r.iVal));
        const bool ok = isBool ? writeValue(r.vp, boolValue)
            : (isFloat ? writeValue(r.vp, r.fVal)
                       : writeValue(r.vp, r.iVal));
        if (verbose) {
            logWriteReadback(name, "direct offset", r.vp, flags.at(name),
                             expected, byteCount, ok);
        }
        if (ok) {
            result.ok++;
            // Python: cache.clear() on success to prevent stale pointers
            valPtrCache_.clear();
        } else {
            result.fail++;
        }
    }

    if (result.fail == 0) {
        lastError_.clear();
    } else if (!unresolvedNames.empty()) {
        lastError_ = "Fast Flag has no direct offset in the loaded offsets table: ";
        for (size_t i = 0; i < unresolvedNames.size(); ++i) {
            if (i) lastError_ += ", ";
            lastError_ += unresolvedNames[i];
        }
        if (result.fail > static_cast<int>(unresolvedNames.size())) {
            lastError_ += " (other flags also failed)";
        }
    } else {
        lastError_ = "Some flags could not be injected";
    }
    result.lastError = lastError_;
    if (verbose) {
        appendAppDebugLog("[inject] applyAll finished: writes accepted=" +
                          std::to_string(result.ok) + ", failed=" +
                          std::to_string(result.fail) + ", skipped=" +
                          std::to_string(result.skipped));
    }
    return result;
}

// ── Public: killRoblox ────────────────────────────────────────────────────
bool FastFlagInjector::killRoblox() {
    if (!pid_) return false;
    HANDLE hKill = OpenProcess(PROCESS_TERMINATE, FALSE, pid_);
    if (!hKill) return false;
    bool ok = !!TerminateProcess(hKill, 0);
    CloseHandle(hKill);
    detach();
    return ok;
}

// ── Global singleton ──────────────────────────────────────────────────────
FastFlagInjector& getInjector() {
    static FastFlagInjector inst;
    return inst;
}

#endif // _WIN32
