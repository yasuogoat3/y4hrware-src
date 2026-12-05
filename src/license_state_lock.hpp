#pragma once

#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace license_state_lock {

class Guard {
public:
    Guard() {
        handle_ = CreateMutexW(nullptr, FALSE, L"Local\\Y4hrware.LicenseState");
        if (!handle_) throw std::runtime_error("Could not create the shared license-state lock.");
        const DWORD result = WaitForSingleObject(handle_, INFINITE);
        if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED) {
            CloseHandle(handle_);
            handle_ = nullptr;
            throw std::runtime_error("Could not acquire the shared license-state lock.");
        }
        ownsLock_ = true;
    }

    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

    ~Guard() {
        if (!handle_) return;
        if (ownsLock_) ReleaseMutex(handle_);
        CloseHandle(handle_);
    }

private:
    HANDLE handle_ = nullptr;
    bool ownsLock_ = false;
};

}
#else
namespace license_state_lock {
class Guard {};
}
#endif
