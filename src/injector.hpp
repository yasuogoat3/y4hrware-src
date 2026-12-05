#pragma once
// injector.hpp — Fast Flags injector for Y4hrware
// Ported from Python (pymem + ctypes) to native Win32 C++.
//
// Injection uses direct offsets from fflags.json only:
//     value_ptr = module_base + FFlags[name]
// Flags missing from the offset table fail without runtime scanning.
//
// Bool values are written as 1 byte; int and float values as 4 bytes through
// WriteProcessMemory. String and non-numeric values are skipped.

#ifdef _WIN32

// Prevent windows.h from defining min/max macros that clash with std::min/max
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <tlhelp32.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <cstdint>

// ---------------------------------------------------------------------------
// Offset-table entry (loaded from fflags.json next to the exe)
// ---------------------------------------------------------------------------
struct FlagOffsets {
    std::string robloxVersion;
    uintptr_t toValue        = 0xC0;
    uintptr_t toFlag         = 0x30;
    uintptr_t listPointer    = 0;
    std::unordered_map<std::string, uintptr_t> flags; // name -> RVA
};

// ---------------------------------------------------------------------------
// Remote fetch result (from https://offsets.imtheo.lol/Offsets/FFlags.json)
// ---------------------------------------------------------------------------
struct OffsetInfo {
    bool        success      = false;
    int         totalOffsets = 0;
    std::string robloxVersion;
    std::string dumpedAt;
    std::string source;
    std::string error;
};

// Fetch & parse offsets from imtheo.lol and save to local fflags.json.
// Blocks the calling thread (call from a worker thread for the UI binding).
OffsetInfo fetchOffsetsFromRemote(const std::string& savePath,
                                  const std::string& expectedRobloxVersion = {});

// ---------------------------------------------------------------------------
// Injection result returned to JS
// ---------------------------------------------------------------------------
struct InjectResult {
    int  ok      = 0;   // number of flags written successfully
    int  fail    = 0;   // number of flags that failed
    int  skipped = 0;   // unsupported string or non-numeric values not attempted
    std::string lastError;
};

void appendAppDebugLog(const std::string& message);

// ---------------------------------------------------------------------------
// FastFlagInjector
// ---------------------------------------------------------------------------
class FastFlagInjector {
public:
    FastFlagInjector();
    ~FastFlagInjector();

    // ----- Offset table -----
    // Load fflags.json from the given path (or auto-discover).
    bool loadOffsets(const std::string& fflagsPath);

    // ----- Process -----
    bool attach(bool verbose = true); // find & open RobloxPlayerBeta.exe
    void detach();
    bool isAlive() const;   // returns false if Roblox has exited

    // ----- Injection -----
    // Apply a map of { name -> value_string }.
    InjectResult applyAll(const std::unordered_map<std::string,std::string>& flags,
                          bool verbose = true);

    // ----- Kill switch -----
    // Terminate the Roblox process.
    bool killRoblox();

    // ----- Status -----
    bool hasOffsets()  const { return !offsets_.flags.empty(); }
    int  offsetCount() const { return static_cast<int>(offsets_.flags.size()); }
    std::string lastError() const { return lastError_; }

private:
    // Win32 handles
    HANDLE  hProcess_   = nullptr;
    DWORD   pid_        = 0;
    uintptr_t moduleBase_  = 0;
    SIZE_T    moduleSize_  = 0;

    // Offsets
    FlagOffsets offsets_;

    // Caches
    std::unordered_map<std::string, uintptr_t> valPtrCache_; // name -> val_ptr
    uintptr_t cachedSingleton_ = 0;

    std::string lastError_;

    // Memory helpers
    bool     readMem(uintptr_t addr, void* buf, SIZE_T n) const;
    uint64_t readU64(uintptr_t addr) const;
    bool     writeMem(uintptr_t addr, const void* buf, SIZE_T n) const;
    bool     isValidPtr(uintptr_t p) const;

    // Flag-type inference
    enum class FType { Bool, Int, Float, String, Unknown };
    static FType guessType(const std::string& name);
    static FType inferType(const std::string& name, const std::string& value, int32_t& outInt, float& outFloat);

    // Method 1: direct offset from table
    uintptr_t valPtrViaOffset(const std::string& name) const;

    // Legacy runtime lookup helpers; applyAll intentionally does not use them.
    uintptr_t getSingleton();
    uintptr_t findInMap(uintptr_t singleton, const std::vector<std::string>& names,
                        std::string* matchedName);
    uintptr_t valPtrViaSingleton(const std::string& name, std::string* matchedName);

    // Combined lookup
    uintptr_t findFlag(const std::string& name);

    // Write helpers
    bool writeValue(uintptr_t valPtr, uint8_t v);
    bool writeValue(uintptr_t valPtr, int32_t v);
    bool writeValue(uintptr_t valPtr, float v);

    // Utilities
    static uint64_t fnv1a64(const std::string& s);
    static int32_t  clampI32(int64_t v);
};

// ---------------------------------------------------------------------------
// Global singleton (used by the webview bindings in main.cpp)
// ---------------------------------------------------------------------------
FastFlagInjector& getInjector();

#endif // _WIN32
