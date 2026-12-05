#include "webview/webview.h"
#include "build_center_embedded.hpp"
#include "build_center_app_icons.hpp"

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

struct BuildState {
    std::mutex mutex;
    std::thread worker;
    bool running = false;
    DWORD exitCode = 0;
    size_t baseOffset = 0;
    std::string output;
};

BuildState g_build;
fs::path g_repositoryRoot;
json g_appTargets;
WNDPROC g_buildCenterOriginalWndProc = nullptr;

LRESULT CALLBACK buildCenterFramelessWndProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCALCSIZE && wParam == TRUE) return 0;
    return CallWindowProcW(g_buildCenterOriginalWndProc, hwnd, message, wParam, lParam);
}

void hideBuildCenterTitleBar(HWND hwnd) {
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style &= ~WS_CAPTION;
    style |= WS_THICKFRAME;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);

    if (!g_buildCenterOriginalWndProc) {
        g_buildCenterOriginalWndProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC,
                reinterpret_cast<LONG_PTR>(buildCenterFramelessWndProc)));
    }

    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

    const MARGINS margins = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

std::string errorJson(const std::string& message) {
    return json{{"success", false}, {"error", message}}.dump();
}

fs::path findRepositoryRoot() {
    std::vector<wchar_t> path(32768);
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
        static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) {
        throw std::runtime_error("Could not locate the Build Center executable.");
    }

    fs::path current = fs::path(std::wstring(path.data(), length)).parent_path();
    for (int depth = 0; depth < 10 && !current.empty(); ++depth) {
        if (fs::exists(current / L"apps" / L"build.ps1") &&
            fs::exists(current / L"apps" / L"apps.json")) {
            return current;
        }
        const fs::path parent = current.parent_path();
        if (parent == current) break;
        current = parent;
    }
    throw std::runtime_error(
        "Could not find the Y4hrware project root. Keep the Build Center inside the repository.");
}

std::string decodeEmbeddedHtml() {
    std::string html(BUILD_CENTER_HTML_DATA_SIZE, '\0');
    for (unsigned int index = 0; index < BUILD_CENTER_HTML_DATA_SIZE; ++index) {
        html[index] = static_cast<char>(
            BUILD_CENTER_HTML_DATA[index] ^ ((index * 131u + 90u) & 255u));
    }
    return html;
}

std::wstring quoteArgument(const std::wstring& argument) {
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
        } else if (character == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(L'"');
            backslashes = 0;
        } else {
            quoted.append(backslashes, L'\\');
            quoted.push_back(character);
            backslashes = 0;
        }
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

std::string convertConsoleText(const char* bytes, DWORD length) {
    if (length == 0) return {};
    const int wideLength = MultiByteToWideChar(CP_OEMCP, 0, bytes,
        static_cast<int>(length), nullptr, 0);
    if (wideLength <= 0) return std::string(bytes, length);
    std::wstring wide(static_cast<size_t>(wideLength), L'\0');
    MultiByteToWideChar(CP_OEMCP, 0, bytes, static_cast<int>(length),
        wide.data(), wideLength);
    const int utf8Length = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
        wideLength, nullptr, 0, nullptr, nullptr);
    if (utf8Length <= 0) return std::string(bytes, length);
    std::string utf8(static_cast<size_t>(utf8Length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideLength, utf8.data(),
        utf8Length, nullptr, nullptr);
    return utf8;
}

void appendOutput(const std::string& text) {
    constexpr size_t maxOutputSize = 800 * 1024;
    std::lock_guard<std::mutex> lock(g_build.mutex);
    g_build.output += text;
    if (g_build.output.size() > maxOutputSize) {
        const size_t excess = g_build.output.size() - maxOutputSize;
        const size_t lineEnd = g_build.output.find('\n', excess);
        const size_t trim = lineEnd == std::string::npos ? excess : lineEnd + 1;
        g_build.output.erase(0, trim);
        g_build.baseOffset += trim;
    }
}

bool isKnownTarget(const std::string& id) {
    if (id == "all" || id == "launcher") return true;
    return std::any_of(g_appTargets.begin(), g_appTargets.end(),
        [&id](const json& app) {
            return app.is_object() && app.value("id", std::string{}) == id;
        });
}

bool isKnownMode(const std::string& mode) {
    return mode == "release" || mode == "offline" ||
        mode == "no-license" || mode == "no-auto-update";
}

json parseWebviewJsonArgument(const std::string& request) {
    const json arguments = json::parse(request);
    if (!arguments.is_array() || arguments.size() != 1 ||
        !arguments[0].is_string()) {
        throw std::invalid_argument("Expected one JSON string argument.");
    }
    return json::parse(arguments[0].get<std::string>());
}

std::wstring getPowerShellPath() {
    std::vector<wchar_t> systemRoot(32768);
    const DWORD length = GetEnvironmentVariableW(L"SystemRoot",
        systemRoot.data(), static_cast<DWORD>(systemRoot.size()));
    if (length == 0 || length >= systemRoot.size()) {
        throw std::runtime_error("Windows SystemRoot is unavailable.");
    }
    const fs::path path = fs::path(std::wstring(systemRoot.data(), length)) /
        L"System32" / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
    if (!fs::exists(path)) {
        throw std::runtime_error("Windows PowerShell was not found.");
    }
    return path.wstring();
}

std::string startBuild(const std::string& request) {
    json payload;
    try {
        payload = parseWebviewJsonArgument(request);
    } catch (const std::exception&) {
        return errorJson("Invalid build request.");
    }

    if (!payload.is_object() || !payload.contains("id") ||
        !payload["id"].is_string() || !payload.contains("mode") ||
        !payload["mode"].is_string()) {
        return errorJson("Invalid build request.");
    }
    const std::string id = payload["id"].get<std::string>();
    const std::string mode = payload["mode"].get<std::string>();
    if (!isKnownTarget(id)) return errorJson("Choose a valid application target.");
    if (!isKnownMode(mode)) return errorJson("Choose a valid build mode.");

    std::lock_guard<std::mutex> lock(g_build.mutex);
    if (g_build.running) return errorJson("A build is already running.");
    if (g_build.worker.joinable()) g_build.worker.join();

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    if (!CreatePipe(&readPipe, &writePipe, &security, 0)) {
        return errorJson("Could not create the build output pipe.");
    }
    if (!SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0)) {
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        return errorJson("Could not configure the build output pipe.");
    }

    const fs::path script = g_repositoryRoot / L"apps" / L"build.ps1";
    std::wstring command = quoteArgument(getPowerShellPath()) +
        L" -NoLogo -NoProfile -ExecutionPolicy Bypass -File " +
        quoteArgument(script.wstring()) + L" -Id " + quoteArgument(
            std::wstring(id.begin(), id.end()));
    if (mode == "offline") command += L" -OfflineTest";
    else if (mode == "no-license") command += L" -NoLicenseTest";
    else if (mode == "no-auto-update") command += L" -NoAutoUpdateTest";

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION processInfo{};
    const BOOL created = CreateProcessW(nullptr, command.data(), nullptr, nullptr,
        TRUE, CREATE_NO_WINDOW, nullptr, g_repositoryRoot.c_str(),
        &startup, &processInfo);
    CloseHandle(writePipe);
    if (!created) {
        CloseHandle(readPipe);
        return errorJson("Could not start the build process.");
    }
    CloseHandle(processInfo.hThread);

    g_build.running = true;
    g_build.exitCode = STILL_ACTIVE;
    g_build.baseOffset = 0;
    g_build.output.clear();

    try {
        g_build.worker = std::thread([readPipe, processHandle = processInfo.hProcess]() {
            char buffer[4096];
            DWORD bytesRead = 0;
            while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) &&
                bytesRead > 0) {
                appendOutput(convertConsoleText(buffer, bytesRead));
            }
            CloseHandle(readPipe);
            WaitForSingleObject(processHandle, INFINITE);
            DWORD exitCode = 1;
            GetExitCodeProcess(processHandle, &exitCode);
            CloseHandle(processHandle);
            std::lock_guard<std::mutex> stateLock(g_build.mutex);
            g_build.exitCode = exitCode;
            g_build.running = false;
        });
    } catch (const std::exception&) {
        TerminateProcess(processInfo.hProcess, 1);
        CloseHandle(processInfo.hProcess);
        CloseHandle(readPipe);
        g_build.running = false;
        return errorJson("Could not start the build output reader.");
    }

    return json{{"success", true}}.dump();
}

std::string pollBuild(const std::string& request) {
    size_t cursor = 0;
    try {
        const json payload = parseWebviewJsonArgument(request);
        if (!payload.is_object() ||
            (payload.contains("cursor") && !payload["cursor"].is_number_unsigned() &&
                (!payload["cursor"].is_number_integer() ||
                    payload["cursor"].get<std::int64_t>() < 0))) {
            return errorJson("Invalid build status request.");
        }
        if (payload.contains("cursor")) {
            cursor = payload["cursor"].get<size_t>();
        }
    } catch (const std::exception&) {
        return errorJson("Invalid build status request.");
    }

    std::lock_guard<std::mutex> lock(g_build.mutex);
    const size_t firstAvailable = g_build.baseOffset;
    const size_t endOffset = firstAvailable + g_build.output.size();
    const size_t startOffset = std::clamp(cursor, firstAvailable, endOffset);
    const std::string output = g_build.output.substr(startOffset - firstAvailable);
    json response{
        {"running", g_build.running},
        {"output", output},
        {"nextCursor", endOffset}
    };
    if (!g_build.running) response["exitCode"] = g_build.exitCode;
    return response.dump();
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    try {
        g_repositoryRoot = findRepositoryRoot();
        std::ifstream catalogFile(g_repositoryRoot / L"apps" / L"apps.json",
            std::ios::binary);
        if (!catalogFile) throw std::runtime_error("Could not read apps/apps.json.");
        const json catalog = json::parse(catalogFile);
        g_appTargets = catalog.at("apps");
        for (auto& app : g_appTargets) {
            const std::string id = app.value("id", std::string{});
            const std::string_view icon = launcher_app_icons::get(id);
            if (!icon.empty()) app["iconUrl"] = "data:image/x-icon;base64," + std::string(icon);
        }

        std::string html = decodeEmbeddedHtml();
        const std::string launcherIcon = "data:image/x-icon;base64," +
            std::string(launcher_app_icons::get("full"));
        const std::string catalogScript =
            "<script>window.__BUILD_LAUNCHER_ICON__=" + json(launcherIcon).dump() +
            ";window.__BUILD_APP_TARGETS__=" + g_appTargets.dump() +
            ";</script>";
        const size_t headEnd = html.find("</head>");
        if (headEnd == std::string::npos) {
            throw std::runtime_error("The Build Center HTML is missing its head element.");
        }
        html.insert(headEnd, catalogScript);

        webview::webview window(false, nullptr);
        window.set_title("Y4hrware Build Center");
        window.set_size(1180, 800, WEBVIEW_HINT_NONE);
        const auto hwndResult = window.window();
        if (!hwndResult.ok()) throw std::runtime_error("Could not create the Build Center window.");
        const HWND hwnd = static_cast<HWND>(hwndResult.value());
        hideBuildCenterTitleBar(hwnd);
        RECT rect{};
        MONITORINFO monitorInfo{sizeof(monitorInfo)};
        const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
        if (GetWindowRect(hwnd, &rect) && GetMonitorInfoW(monitor, &monitorInfo)) {
            const RECT& workArea = monitorInfo.rcWork;
            const int x = workArea.left +
                ((workArea.right - workArea.left) - (rect.right - rect.left)) / 2;
            const int y = workArea.top +
                ((workArea.bottom - workArea.top) - (rect.bottom - rect.top)) / 2;
            SetWindowPos(hwnd, nullptr, x, y, 0, 0,
                SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }

        window.bind("appClose", [&window](const std::string&) {
            window.terminate();
            return "true";
        });
        window.bind("nativeMinimize", [hwnd](const std::string&) {
            ShowWindow(hwnd, SW_MINIMIZE);
            return "true";
        });
        window.bind("nativeStartDrag", [hwnd](const std::string&) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return "true";
        });
        window.bind("nativeOpenBuildFolder", [](const std::string&) {
            const fs::path output = g_repositoryRoot / L"build-apps";
            std::error_code error;
            fs::create_directories(output, error);
            if (error) return errorJson("Could not open the build output folder.");
            const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(
                nullptr, L"open", output.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
            if (result <= 32) return errorJson("Could not open the build output folder.");
            return json{{"success", true}}.dump();
        });
        window.bind("nativeStartBuild", [](const std::string& request) {
            return startBuild(request);
        });
        window.bind("nativePollBuild", [](const std::string& request) {
            return pollBuild(request);
        });

        window.set_html(html);
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        window.run();
        if (g_build.worker.joinable()) g_build.worker.join();
        return 0;
    } catch (const std::exception& error) {
        MessageBoxA(nullptr, error.what(), "Y4hrware Build Center",
            MB_OK | MB_ICONERROR);
        return 1;
    }
}
