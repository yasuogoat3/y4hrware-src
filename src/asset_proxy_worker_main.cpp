#include "asset_proxy.hpp"

#ifdef _WIN32

#include <shellapi.h>

#include <cwchar>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
#ifdef Y4H_TEMPORARY_OFFLINE_MODE
    OutputDebugStringA("Y4H_TEMPORARY_OFFLINE_MODE=1\n");
#endif
#ifdef Y4H_DISABLE_AUTO_UPDATE
    OutputDebugStringA("Y4H_DISABLE_AUTO_UPDATE=1\n");
#endif
    int count = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!arguments) return 2;
    DWORD parentProcessId = 0;
    if (count == 2) {
        try {
            parentProcessId = static_cast<DWORD>(std::stoul(arguments[1]));
        } catch (...) {
            parentProcessId = 0;
        }
    }
    LocalFree(arguments);
    if (parentProcessId == 0) return 2;
    try {
        return y4hr::assets::runWorker(y4hr::assets::stateDirectory(), parentProcessId);
    } catch (...) {
        return 1;
    }
}

#endif
