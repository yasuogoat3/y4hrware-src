#include "clip_recorder.hpp"
#include "clip_recovery.hpp"
#include "clip_updater.hpp"
#include "settings_store.hpp"
#include "clip_manager_embedded.hpp"
#include "app_profile_clip.hpp"

#include <webview/webview.h>
#include <nlohmann/json.hpp>

#include <windows.h>
#include "license_state_lock.hpp"
#include <dwmapi.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <stdexcept>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;
using y4h::clips::AbandonedBuffer;
using y4h::clips::preserveAbandonedBuffer;

namespace {
#ifndef Y4H_APP_VERSION
#error Y4H_APP_VERSION must be generated from apps/apps.json.
#endif
constexpr const char* clipVersion = Y4H_APP_VERSION;
constexpr const char clipVersionMarker[] = "Y4H_EMBEDDED_APP_VERSION=" Y4H_APP_VERSION;
std::atomic<bool> running{true};
std::atomic<int> replaySeconds{30};
std::atomic<int> replayHotkey{VK_F6};
std::atomic<unsigned> usageClipsSaved{0};
std::atomic<unsigned> usageClipsImported{0};
std::atomic<unsigned> usageClipsShared{0};
fs::path executableDirectory();
WNDPROC originalWindowProc = nullptr;

constexpr wchar_t replayToastClassName[] = L"Y4hrwareReplaySavedToast";
constexpr UINT_PTR replayToastTimer = 1;
constexpr int replayToastWidth = 420;
constexpr int replayToastHeight = 116;
constexpr ULONGLONG replayToastFadeInMs = 180;
constexpr ULONGLONG replayToastHoldMs = 2600;
constexpr ULONGLONG replayToastDurationMs = 3100;
HWND replayToastWindow = nullptr;
ULONGLONG replayToastStartedAt = 0;

void addToastRoundedRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& rect, Gdiplus::REAL radius) {
    const Gdiplus::REAL diameter = radius * 2.0f;
    path.StartFigure();
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter, 270.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter, diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter, 90.0f, 90.0f);
    path.CloseFigure();
}

bool renderReplaySavedOverlay(HWND window, BYTE windowAlpha, float progress) {
    static ULONG_PTR gdiplusToken = 0;
    if (!gdiplusToken) {
        Gdiplus::GdiplusStartupInput startup;
        if (Gdiplus::GdiplusStartup(&gdiplusToken, &startup, nullptr) != Gdiplus::Ok) return false;
    }

    Gdiplus::Bitmap bitmap(replayToastWidth, replayToastHeight, PixelFormat32bppPARGB);
    if (bitmap.GetLastStatus() != Gdiplus::Ok) return false;
    Gdiplus::Graphics graphics(&bitmap);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    graphics.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

    for (int spread = 6; spread >= 1; --spread) {
        Gdiplus::GraphicsPath shadowPath;
        const Gdiplus::RectF shadowRect(
            7.0f - spread * 0.45f, 7.0f - spread * 0.3f,
            406.0f + spread * 0.9f, 98.0f + spread * 0.9f);
        addToastRoundedRect(shadowPath, shadowRect, 14.0f + spread * 0.35f);
        Gdiplus::SolidBrush shadow(Gdiplus::Color(static_cast<BYTE>(4 + spread * 2), 0, 0, 0));
        graphics.FillPath(&shadow, &shadowPath);
    }

    const Gdiplus::RectF cardRect(7.0f, 6.0f, 406.0f, 98.0f);
    Gdiplus::GraphicsPath cardPath;
    addToastRoundedRect(cardPath, cardRect, 14.0f);
    Gdiplus::LinearGradientBrush card(cardRect,
        Gdiplus::Color(250, 29, 31, 40), Gdiplus::Color(250, 20, 22, 30), 0.0f);
    graphics.FillPath(&card, &cardPath);
    Gdiplus::Pen border(Gdiplus::Color(72, 190, 196, 211), 1.0f);
    graphics.DrawPath(&border, &cardPath);

    const Gdiplus::RectF previewRect(17.0f, 16.0f, 92.0f, 78.0f);
    Gdiplus::GraphicsPath previewPath;
    addToastRoundedRect(previewPath, previewRect, 8.0f);
    Gdiplus::LinearGradientBrush preview(previewRect,
        Gdiplus::Color(255, 53, 63, 96), Gdiplus::Color(255, 24, 31, 49), 90.0f);
    graphics.FillPath(&preview, &previewPath);
    Gdiplus::SolidBrush distantGlow(Gdiplus::Color(145, 132, 92, 217));
    graphics.FillEllipse(&distantGlow, 73.0f, 21.0f, 31.0f, 31.0f);
    Gdiplus::PointF landscape[]{{17.0f, 68.0f}, {41.0f, 45.0f}, {55.0f, 57.0f},
        {75.0f, 38.0f}, {109.0f, 70.0f}, {109.0f, 94.0f}, {17.0f, 94.0f}};
    Gdiplus::GraphicsPath landscapePath;
    landscapePath.AddPolygon(landscape, 7);
    Gdiplus::LinearGradientBrush landscapeBrush(Gdiplus::RectF(17.0f, 38.0f, 92.0f, 56.0f),
        Gdiplus::Color(255, 93, 97, 146), Gdiplus::Color(255, 31, 92, 95), 90.0f);
    graphics.FillPath(&landscapeBrush, &landscapePath);
    Gdiplus::SolidBrush previewShade(Gdiplus::Color(155, 9, 12, 20));
    graphics.FillRectangle(&previewShade, 17.0f, 76.0f, 92.0f, 18.0f);
    Gdiplus::Pen previewBorder(Gdiplus::Color(90, 255, 255, 255), 1.0f);
    graphics.DrawPath(&previewBorder, &previewPath);
    Gdiplus::SolidBrush playCircle(Gdiplus::Color(182, 13, 16, 24));
    graphics.FillEllipse(&playCircle, 48.0f, 39.0f, 30.0f, 30.0f);
    Gdiplus::SolidBrush playIcon(Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::PointF playTriangle[]{{59.0f, 47.0f}, {59.0f, 61.0f}, {70.0f, 54.0f}};
    Gdiplus::GraphicsPath playPath;
    playPath.AddPolygon(playTriangle, 3);
    graphics.FillPath(&playIcon, &playPath);

    Gdiplus::FontFamily family(L"Segoe UI");
    Gdiplus::Font titleFont(&family, 15.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font detailFont(&family, 11.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font metaFont(&family, 8.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush titleBrush(Gdiplus::Color(255, 246, 247, 250));
    Gdiplus::SolidBrush detailBrush(Gdiplus::Color(255, 166, 171, 186));
    Gdiplus::SolidBrush metaBrush(Gdiplus::Color(255, 153, 160, 179));
    Gdiplus::SolidBrush savedBrush(Gdiplus::Color(255, 118, 223, 177));
    Gdiplus::StringFormat textFormat;
    textFormat.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    textFormat.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    textFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    graphics.DrawString(L"Y4HRWARE  /  CLIPS", -1, &metaFont, Gdiplus::RectF(123.0f, 20.0f, 180.0f, 15.0f),
        &textFormat, &metaBrush);
    graphics.DrawString(L"Replay saved", -1, &titleFont, Gdiplus::RectF(123.0f, 37.0f, 245.0f, 24.0f),
        &textFormat, &titleBrush);
    graphics.DrawString(L"Your moment is ready to watch", -1, &detailFont,
        Gdiplus::RectF(123.0f, 62.0f, 245.0f, 20.0f), &textFormat, &detailBrush);

    Gdiplus::GraphicsPath badgePath;
    addToastRoundedRect(badgePath, Gdiplus::RectF(333.0f, 21.0f, 65.0f, 21.0f), 8.0f);
    Gdiplus::SolidBrush badgeBackground(Gdiplus::Color(28, 118, 223, 177));
    Gdiplus::Pen badgeBorder(Gdiplus::Color(48, 118, 223, 177), 1.0f);
    graphics.FillPath(&badgeBackground, &badgePath);
    graphics.DrawPath(&badgeBorder, &badgePath);
    Gdiplus::SolidBrush savedDot(Gdiplus::Color(255, 118, 223, 177));
    graphics.FillEllipse(&savedDot, 342.0f, 29.0f, 5.0f, 5.0f);
    Gdiplus::StringFormat badgeFormat;
    badgeFormat.SetAlignment(Gdiplus::StringAlignmentCenter);
    badgeFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    graphics.DrawString(L"SAVED", -1, &metaFont, Gdiplus::RectF(350.0f, 21.0f, 43.0f, 21.0f),
        &badgeFormat, &savedBrush);

    Gdiplus::GraphicsPath trackPath;
    addToastRoundedRect(trackPath, Gdiplus::RectF(18.0f, 101.0f, 384.0f, 2.0f), 1.0f);
    Gdiplus::SolidBrush track(Gdiplus::Color(32, 195, 202, 222));
    graphics.FillPath(&track, &trackPath);
    const float fillWidth = 384.0f * std::clamp(progress, 0.0f, 1.0f);
    if (fillWidth > 0.5f) {
        Gdiplus::GraphicsPath progressPath;
        addToastRoundedRect(progressPath, Gdiplus::RectF(18.0f, 101.0f, fillWidth, 2.0f), 1.0f);
        Gdiplus::LinearGradientBrush progressBrush(
            Gdiplus::RectF(18.0f, 101.0f, fillWidth > 1.0f ? fillWidth : 1.0f, 2.0f),
            Gdiplus::Color(255, 118, 223, 177), Gdiplus::Color(255, 104, 178, 245), 0.0f);
        graphics.FillPath(&progressBrush, &progressPath);
    }

    HBITMAP rendered = nullptr;
    if (bitmap.GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &rendered) != Gdiplus::Ok || !rendered) return false;
    HDC screen = GetDC(nullptr);
    if (!screen) {
        DeleteObject(rendered);
        return false;
    }
    HDC memory = CreateCompatibleDC(screen);
    if (!memory) {
        ReleaseDC(nullptr, screen);
        DeleteObject(rendered);
        return false;
    }
    HGDIOBJ oldBitmap = SelectObject(memory, rendered);
    RECT windowRect{};
    GetWindowRect(window, &windowRect);
    POINT destination{windowRect.left, windowRect.top};
    POINT source{0, 0};
    SIZE size{replayToastWidth, replayToastHeight};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, windowAlpha, AC_SRC_ALPHA};
    const bool updated = UpdateLayeredWindow(window, screen, &destination, &size, memory, &source, 0, &blend, ULW_ALPHA) != FALSE;
    SelectObject(memory, oldBitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    DeleteObject(rendered);
    return updated;
}

LRESULT CALLBACK replayToastProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_TIMER && wParam == replayToastTimer) {
        const ULONGLONG elapsed = GetTickCount64() - replayToastStartedAt;
        if (elapsed >= replayToastDurationMs) {
            KillTimer(window, replayToastTimer);
            ShowWindow(window, SW_HIDE);
            return 0;
        }
        BYTE alpha = 246;
        if (elapsed < replayToastFadeInMs) {
            alpha = static_cast<BYTE>(std::max<ULONGLONG>(1, 246 * elapsed / replayToastFadeInMs));
        } else if (elapsed > replayToastHoldMs) {
            alpha = static_cast<BYTE>(std::max<ULONGLONG>(1,
                246 * (replayToastDurationMs - elapsed) / (replayToastDurationMs - replayToastHoldMs)));
        }
        const float progress = 1.0f - static_cast<float>(elapsed) / static_cast<float>(replayToastDurationMs);
        renderReplaySavedOverlay(window, alpha, progress);
        return 0;
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool showReplaySavedOverlay() {
    static bool classRegistered = false;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!classRegistered) {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.hInstance = instance;
        windowClass.lpfnWndProc = replayToastProc;
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.lpszClassName = replayToastClassName;
        classRegistered = RegisterClassExW(&windowClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        if (!classRegistered) return false;
    }

    if (!replayToastWindow || !IsWindow(replayToastWindow)) {
        replayToastWindow = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
            WS_EX_TRANSPARENT | WS_EX_LAYERED, replayToastClassName, L"", WS_POPUP,
            0, 0, replayToastWidth, replayToastHeight, nullptr, nullptr, instance, nullptr);
        if (!replayToastWindow) return false;
    }

    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    const HWND foreground = GetForegroundWindow();
    const HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTOPRIMARY);
    if (!GetMonitorInfoW(monitor, &monitorInfo)) return false;
    const int x = monitorInfo.rcWork.right - replayToastWidth - 24;
    const int y = monitorInfo.rcWork.bottom - replayToastHeight - 24;
    SetWindowPos(replayToastWindow, HWND_TOPMOST, x, y, replayToastWidth, replayToastHeight,
        SWP_NOACTIVATE);
    replayToastStartedAt = GetTickCount64();
    KillTimer(replayToastWindow, replayToastTimer);
    if (!renderReplaySavedOverlay(replayToastWindow, 1, 1.0f)) {
        ShowWindow(replayToastWindow, SW_HIDE);
        return false;
    }
    ShowWindow(replayToastWindow, SW_SHOWNOACTIVATE);
    if (!SetTimer(replayToastWindow, replayToastTimer, 32, nullptr)) {
        ShowWindow(replayToastWindow, SW_HIDE);
        return false;
    }
    return true;
}

LRESULT CALLBACK framelessWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    // Preserve the resizable WS_THICKFRAME hit targets while removing every
    // pixel of Windows' non-client title bar.
    if (message == WM_NCCALCSIZE && wParam == TRUE) return 0;
    return originalWindowProc
        ? CallWindowProcW(originalWindowProc, window, message, wParam, lParam)
        : DefWindowProcW(window, message, wParam, lParam);
}

void applyAppWindowChrome(HWND window) {
    if (!window) return;
    LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    style &= ~WS_CAPTION;
    style |= WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
    SetWindowLongPtrW(window, GWL_STYLE, style);
    if (!originalWindowProc) {
        originalWindowProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
            window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(framelessWindowProc)));
    }
    SetWindowPos(window, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    MARGINS margins{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(window, &margins);
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    HICON large = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    HICON smallIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (large) SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large));
    if (smallIcon) SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
}

struct ShareJob {
    std::atomic<int> progress{0};
    std::atomic<bool> finished{false};
    std::atomic<bool> failed{false};
    std::mutex mutex;
    std::string message;
    std::string url;
};

struct ReplayJob {
    std::atomic<int> progress{0};
    std::atomic<bool> finished{false};
    std::atomic<bool> failed{false};
    std::mutex mutex;
    std::string stage = "Preparing replay";
    std::string error;
};

fs::path appDirectory() {
    if (const char* appdata = std::getenv("APPDATA")) return fs::path(appdata) / "Y4hrware";
    return fs::temp_directory_path() / "Y4hrware";
}

fs::path configDirectory();

void appendClipStartupLog(const std::string& message) {
    const fs::path directory = configDirectory();
    std::error_code ec;
    fs::create_directories(directory, ec);
    if (ec) {
        OutputDebugStringA((std::string("Could not create Clip self-check log directory: ") +
            ec.message() + "\n").c_str());
        return;
    }
    std::ofstream output(directory / "clip-self-check.log", std::ios::app);
    if (!output) {
        OutputDebugStringA("Could not open Clip self-check log.\n");
        return;
    }
    output << "[startup] " << message << '\n';
    if (!output.good()) OutputDebugStringA("Could not write Clip self-check log.\n");
}

fs::path configDirectory() {
    if (const char* local = std::getenv("LOCALAPPDATA")) return fs::path(local) / "Y4hrware";
    return appDirectory();
}

fs::path replayBufferPath(const fs::path& clips) {
    return clips / ".replay" / ("active-buffer-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()) + ".mp4");
}

bool hasOtherClipInstance() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Could not check for another Y4hrware Clips process.");
    PROCESSENTRY32W process{};
    process.dwSize = sizeof(process);
    if (!Process32FirstW(snapshot, &process)) {
        CloseHandle(snapshot);
        throw std::runtime_error("Could not enumerate running processes before replay recovery.");
    }
    bool found = false;
    do {
        const bool isClipProcess =
            _wcsicmp(process.szExeFile, L"y4hrware-clip.exe") == 0 ||
            _wcsicmp(process.szExeFile, L"Y4hrware Clip.exe") == 0 ||
            _wcsicmp(process.szExeFile, L"Y4hrware Clips.exe") == 0;
        if (process.th32ProcessID != GetCurrentProcessId() && isClipProcess) {
            found = true;
            break;
        }
    } while (Process32NextW(snapshot, &process));
    CloseHandle(snapshot);
    return found;
}

AbandonedBuffer preserveStaleReplayBuffers(const fs::path& bufferFolder,
                                            const fs::path& currentBuffer,
                                            const fs::path& clips) {
    if (hasOtherClipInstance()) return {};
    std::error_code ec;
    if (!fs::exists(bufferFolder, ec)) {
        if (ec) throw std::runtime_error("Could not inspect the replay buffer folder: " + ec.message());
        return {};
    }
    AbandonedBuffer result;
    for (const auto& entry : fs::directory_iterator(bufferFolder)) {
        if (!entry.is_regular_file()) continue;
        const fs::path entryPath = entry.path();
        if (entryPath == currentBuffer || entryPath.extension() != ".mp4") continue;
        const std::wstring filename = entryPath.filename().wstring();
        if (filename.rfind(L"active-buffer", 0) != 0) continue;
        const AbandonedBuffer abandoned = preserveAbandonedBuffer(entryPath, clips);
        if (abandoned.found) {
            result.indexedMp4 = result.found
                ? result.indexedMp4 && abandoned.indexedMp4
                : abandoned.indexedMp4;
            result.found = true;
        }
    }
    return result;
}

fs::path persistentLicensePath() {
    license_state_lock::Guard sharedLicenseStateLock;
    fs::path root;
    if (const char* local = std::getenv("LOCALAPPDATA")) root = fs::path(local) / "Y4hrware";
    else root = appDirectory();
    std::error_code ec; fs::create_directories(root, ec);
    const fs::path stable = root / "license.dat";
    if (!loadLicense(stable.string()).activated) {
        for (const fs::path& legacy : {executableDirectory() / "license.dat", executableDirectory() / "license.json", appDirectory() / "license.dat"}) {
            if (!fs::exists(legacy) || legacy == stable) continue;
            const License candidate = loadLicense(legacy.string());
            if (candidate.activated && saveLicense(stable.string(), candidate)) break;
        }
    }
    return stable;
}

fs::path executableDirectory() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return fs::path(path).parent_path();
}

std::string decodeEmbedded() {
    std::string result;
    result.resize(CLIP_MANAGER_HTML_DATA_SIZE);
    for (std::size_t i = 0; i < CLIP_MANAGER_HTML_DATA_SIZE; ++i)
        result[i] = static_cast<char>(CLIP_MANAGER_HTML_DATA[i] ^ ((i * 131 + 90) & 255));
    return result;
}

std::string fileUrl(const fs::path& path) {
    std::string value = fs::absolute(path).generic_string();
    std::string escaped;
    for (unsigned char c : value) {
        if (c == ' ') escaped += "%20";
        else if (c == '#') escaped += "%23";
        else escaped += static_cast<char>(c);
    }
    return "file:///" + escaped;
}

json argument(const std::string& raw) {
    try {
        json value = json::parse(raw);
        if (value.is_array() && !value.empty()) return value[0];
        return value;
    } catch (...) { return json::object(); }
}

std::string cleanName(std::string value) {
    static constexpr const char* invalid = "<>:\"/\\|?*";
    value.erase(std::remove_if(value.begin(), value.end(), [](unsigned char c) {
        return c < 32 || std::strchr(invalid, c) != nullptr;
    }), value.end());
    while (!value.empty() && (value.back() == ' ' || value.back() == '.')) value.pop_back();
    return value.empty() ? "Untitled" : value;
}

bool videoFile(const fs::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return ext == ".mp4" || ext == ".mkv" || ext == ".webm" || ext == ".mov" ||
           ext == ".avi" || ext == ".m4v" || ext == ".wmv";
}

bool inside(const fs::path& child, const fs::path& root) {
    std::error_code ec;
    const auto c = fs::weakly_canonical(child, ec);
    if (ec) return false;
    const auto r = fs::weakly_canonical(root, ec);
    if (ec) return false;
    auto ci = c.begin();
    for (auto ri = r.begin(); ri != r.end(); ++ri, ++ci)
        if (ci == c.end() || *ci != *ri) return false;
    return true;
}

fs::path clipFolderPath(const fs::path& root, const std::string& relative, bool allowRoot = false) {
    if (relative.empty()) {
        if (allowRoot) return root;
        throw std::runtime_error("Choose a destination folder.");
    }
    const fs::path requested(relative);
    if (requested.is_absolute() || requested.has_root_name() || requested.has_root_directory())
        throw std::runtime_error("Folder path must stay inside the clips library.");
    fs::path clean;
    for (const auto& part : requested) {
        const std::string name = part.string();
        if (name.empty() || name == "." || name == ".." || name.front() == '.' ||
            cleanName(name) != name)
            throw std::runtime_error("Folder path contains an invalid name.");
        clean /= part;
    }
    if (clean.empty()) {
        if (allowRoot) return root;
        throw std::runtime_error("Choose a destination folder.");
    }
    const fs::path target = root / clean;
    if (!inside(target, root)) throw std::runtime_error("Folder path must stay inside the clips library.");
    return target;
}

json clipSettingsJson(const Settings& s) {
    // This is the public bridge schema consumed by clip-manager.js. The
    // Settings member names stay internal and must never leak into the UI.
    return {{"autoRecord", s.clipAutoRecord}, {"autoClipOnKill", s.clipAutoClipOnKill},
        {"hoverPreview", s.clipHoverPreview},
        {"compactGrid", s.clipCompactGrid}, {"sortOrder", s.clipSortOrder},
        {"includeCursor", s.clipIncludeCursor},
        {"audioCapture", s.clipAudioCapture},
        {"compatibilityMode", s.clipCompatibilityMode},
        {"debugFrameDump", s.clipDebugFrameDump},
        {"enhancement", s.clipEnhancement},
        {"captureMode", s.clipCaptureMode}, {"targetGame", s.clipTargetGame},
        {"seconds", s.clipSeconds}, {"fps", s.clipFps}, {"height", s.clipHeight},
        {"hotkey", s.clipHotkey}, {"hotkeyLabel", s.clipHotkeyLabel}};
}

void applyClipSettings(Settings& s, const json& p) {
    if (!p.is_object()) return;
    s.clipAutoRecord = p.value("autoRecord", p.value("clipAutoRecord", s.clipAutoRecord));
    s.clipAutoClipOnKill = p.value("autoClipOnKill", p.value("clipAutoClipOnKill", s.clipAutoClipOnKill));
    s.clipHoverPreview = p.value("hoverPreview", p.value("clipHoverPreview", s.clipHoverPreview));
    s.clipCompactGrid = p.value("compactGrid", p.value("clipCompactGrid", s.clipCompactGrid));
    s.clipSortOrder = p.value("sortOrder", p.value("clipSortOrder", s.clipSortOrder));
    s.clipIncludeCursor = p.value("includeCursor", p.value("clipIncludeCursor", s.clipIncludeCursor));
    const std::string audioCapture =
        p.value("audioCapture", p.value("clipAudioCapture", s.clipAudioCapture));
    s.clipAudioCapture = audioCapture == "system-microphone" ? audioCapture : "system";
    s.clipCompatibilityMode = p.value(
        "compatibilityMode", p.value("clipCompatibilityMode", s.clipCompatibilityMode));
    s.clipDebugFrameDump = p.value(
        "debugFrameDump", p.value("clipDebugFrameDump", s.clipDebugFrameDump));
    s.clipEnhancement = p.value("enhancement", p.value("clipEnhancement", s.clipEnhancement));
    s.clipCaptureMode = p.value("captureMode", p.value("clipCaptureMode", s.clipCaptureMode));
    s.clipTargetGame = p.value("targetGame", p.value("clipTargetGame", s.clipTargetGame));
    s.clipSeconds = std::clamp(p.value("seconds", p.value("clipSeconds", s.clipSeconds)), 5, 300);
    s.clipFps = std::clamp(p.value("fps", p.value("clipFps", s.clipFps)), 15, 240);
    s.clipHeight = std::clamp(p.value("height", p.value("clipHeight", s.clipHeight)), 0, 2160);
    s.clipHotkey = std::clamp(p.value("hotkey", p.value("clipHotkey", s.clipHotkey)), 1, 255);
    s.clipHotkeyLabel = p.value("hotkeyLabel", p.value("clipHotkeyLabel", s.clipHotkeyLabel));
}

std::string listClips(const fs::path& root) {
    std::error_code ec;
    fs::create_directories(root / "Replays", ec);
    std::map<std::string, json> groupedClips;
    const auto addFolder = [&](const fs::path& path) {
        const std::string name = path.lexically_relative(root).generic_string();
        if (!name.empty()) groupedClips.try_emplace(name, json::array());
    };
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; it != end; it.increment(ec)) {
        if (ec) { ec.clear(); continue; }
        const fs::path entryPath = it->path();
        const std::string entryName = entryPath.filename().string();
        if (it->is_directory(ec)) {
            if (!entryName.empty() && entryName.front() == '.') it.disable_recursion_pending();
            else addFolder(entryPath);
            continue;
        }
        if (!it->is_regular_file(ec) || !videoFile(entryPath)) continue;
        const fs::path parentPath = entryPath.parent_path();
        const std::string folderName = parentPath.lexically_relative(root).generic_string();
        if (folderName.empty()) continue;
        auto& clips = groupedClips[folderName];
        if (!clips.is_array()) clips = json::array();
        const auto thumb = parentPath / (entryPath.stem().string() + ".thumb.jpg");
        const auto size = fs::file_size(entryPath, ec);
        const bool sizeOk = !ec;
        ec.clear();
        const auto ft = fs::last_write_time(entryPath, ec);
        long long modified = 0;
        if (!ec) {
            const auto st = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
            modified = std::chrono::duration_cast<std::chrono::milliseconds>(st.time_since_epoch()).count();
        }
        ec.clear();
        json item = {{"name", entryName}, {"filename", entryPath.string()},
                     {"size", sizeOk ? size : 0}, {"modifiedAt", modified}};
        if (fs::exists(thumb)) item["thumbnail"] = fileUrl(thumb);
        clips.push_back(std::move(item));
    }
    json folders = json::array();
    for (auto& [name, clips] : groupedClips)
        folders.push_back({{"folder", name}, {"clips", std::move(clips)}});
    return folders.dump();
}

bool uploadClip(const fs::path& path, const json& p, const std::shared_ptr<ShareJob>& job) {
    std::ifstream input(path, std::ios::binary);
    std::error_code ec;
    const auto fileSize = fs::file_size(path, ec);
    if (!input || ec || fileSize == 0 || fileSize > 100ULL * 1024ULL * 1024ULL) {
        std::lock_guard lock(job->mutex); job->message = "Clip must be smaller than 100 MB."; return false;
    }
    const std::string cloud = p.value("cloudName", std::string());
    const std::string apiKey = p.value("apiKey", std::string());
    const std::string publicId = p.value("publicId", std::string());
    const std::string timestamp = p.value("timestamp", std::string());
    const std::string signature = p.value("signature", std::string());
    if (cloud.empty() || apiKey.empty() || publicId.empty() || timestamp.empty() || signature.empty()) return false;
    const std::string boundary = "----Y4hrware" + std::to_string(GetTickCount64());
    auto field = [&boundary](const std::string& name, const std::string& value) {
        return "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + value + "\r\n";
    };
    std::string prefix = field("api_key", apiKey) + field("timestamp", timestamp) + field("public_id", publicId) + field("signature", signature);
    prefix += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"clip.mp4\"\r\nContent-Type: video/mp4\r\n\r\n";
    const std::string suffix = "\r\n--" + boundary + "--\r\n";
    const auto total = prefix.size() + fileSize + suffix.size();
    if (total > MAXDWORD) return false;
    HINTERNET session = WinHttpOpen(L"Y4hrware Clips/3.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (session) WinHttpSetTimeouts(session, 5000, 5000, 30000, 30000);
    HINTERNET connection = session ? WinHttpConnect(session, L"api.cloudinary.com", INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    const std::wstring requestPath = L"/v1_1/" + std::wstring(cloud.begin(), cloud.end()) + L"/video/upload";
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST", requestPath.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
    const std::wstring headers = L"Content-Type: multipart/form-data; boundary=" + std::wstring(boundary.begin(), boundary.end());
    bool ok = request && WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(headers.size()), nullptr, 0, static_cast<DWORD>(total), 0);
    auto write = [&](const void* bytes, DWORD count) { DWORD written{}; return ok && WinHttpWriteData(request, bytes, count, &written) && written == count; };
    if (ok) ok = write(prefix.data(), static_cast<DWORD>(prefix.size()));
    std::vector<char> buffer(256 * 1024); unsigned long long uploaded = 0;
    while (ok && input) {
        input.read(buffer.data(), buffer.size()); const auto count = input.gcount(); if (count <= 0) break;
        ok = write(buffer.data(), static_cast<DWORD>(count)); uploaded += count; job->progress = static_cast<int>(uploaded * 95 / fileSize);
    }
    if (ok) ok = write(suffix.data(), static_cast<DWORD>(suffix.size()));
    if (ok) ok = WinHttpReceiveResponse(request, nullptr);
    DWORD status{}, statusSize = sizeof(status);
    if (ok) WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &statusSize, nullptr);
    std::string response; DWORD available{};
    while (ok && WinHttpQueryDataAvailable(request, &available) && available) {
        const auto old = response.size(); response.resize(old + available); DWORD read{};
        if (!WinHttpReadData(request, response.data() + old, available, &read)) break; response.resize(old + read);
    }
    if (request) WinHttpCloseHandle(request); if (connection) WinHttpCloseHandle(connection); if (session) WinHttpCloseHandle(session);
    try {
        const json result = json::parse(response); const std::string url = result.value("secure_url", std::string());
        ok = ok && status >= 200 && status < 300 && url.rfind("https://res.cloudinary.com/", 0) == 0;
        std::lock_guard lock(job->mutex); job->url = ok ? url : ""; job->message = ok ? "Clip uploaded." : result.value("error", json::object()).value("message", "Upload failed.");
    } catch (...) { ok = false; std::lock_guard lock(job->mutex); job->message = "Upload failed."; }
    job->progress = ok ? 100 : job->progress.load(); return ok;
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
#ifndef Y4H_DISABLE_AUTO_UPDATE
    if (applyPendingClipUpdate()) return 0;
#endif
    HANDLE instanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\Y4hrware.Clip.Instance");
    if (!instanceMutex) {
        MessageBoxW(nullptr, L"Y4hrware Clips could not establish its single-instance lock.",
                    L"Y4hrware Clips", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(instanceMutex);
        MessageBoxW(nullptr, L"Y4hrware Clips is already running. Close the existing window before opening another.",
                    L"Y4hrware Clips", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
        const fs::path data = appDirectory();
        const fs::path clips = data / "clips";
        const fs::path activeBuffer = replayBufferPath(clips);
        const fs::path config = configDirectory();
        const fs::path clipSettingsPath = config / "clip-settings.json";
        const fs::path mainSettingsPath = data / "settings.json";
        std::error_code ec;
        fs::create_directories(clips / "Replays", ec);
        fs::create_directories(config, ec);
        {
            std::ofstream versionFile(executableDirectory() / "clip-version.txt", std::ios::trunc);
            versionFile << clipVersion;
            if (!versionFile.good())
                appendClipStartupLog("could not update clip-version.txt; executable version resource remains authoritative");
        }
        appendClipStartupLog("installed version=" + std::string(clipVersion) +
            " source=Y4H_APP_VERSION compile definition from apps/apps.json marker=" +
            clipVersionMarker);
#ifdef Y4H_TEMPORARY_OFFLINE_MODE
        appendClipStartupLog("OFFLINE LICENSE MODE ENABLED");
        appendClipStartupLog("Y4H_TEMPORARY_OFFLINE_MODE=1");
#endif
#ifdef Y4H_LOCAL_NO_LICENSE_MODE
        appendClipStartupLog("NO LICENSE MODE ENABLED");
        appendClipStartupLog("Y4H_LOCAL_NO_LICENSE_MODE=1 network=enabled");
#endif
#ifdef Y4H_DISABLE_AUTO_UPDATE
        appendClipStartupLog("Y4H_DISABLE_AUTO_UPDATE=1");
        appendClipStartupLog("startup: Clip self-update disabled for test build");
#endif

        const fs::path roamingClipSettings = data / "clip-settings.json";
        if (!fs::exists(clipSettingsPath) && fs::exists(roamingClipSettings)) {
            fs::copy_file(roamingClipSettings, clipSettingsPath, fs::copy_options::overwrite_existing, ec);
        }
        if (!fs::exists(clipSettingsPath)) {
            Settings migrated = loadSettings(mainSettingsPath.string());
            if (migrated.clipHotkey == VK_F10) {
                migrated.clipHotkey = VK_F6;
                migrated.clipHotkeyLabel = "F6";
            }
            saveSettings(clipSettingsPath.string(), migrated);
        }
        Settings clipSettings = loadSettings(clipSettingsPath.string());
        replaySeconds = clipSettings.clipSeconds;
        replayHotkey = clipSettings.clipHotkey;
        appendClipStartupLog("profile self-check: id=clip modules=clips activeWorkers=none activeModuleLocks=replay");

        const fs::path htmlPath = data / "clip-manager-runtime.html";
        {
            std::string html = decodeEmbedded();
#ifdef Y4H_TEMPORARY_OFFLINE_MODE
            constexpr std::string_view offlineModePlaceholder =
                "window.__Y4HRWARE_TEMPORARY_OFFLINE_MODE__ = false;";
            const size_t offlineModePosition = html.find(offlineModePlaceholder);
            if (offlineModePosition == std::string::npos)
                throw std::runtime_error("The embedded Clips UI is missing its offline-mode setting");
            html.replace(offlineModePosition, offlineModePlaceholder.size(),
                "window.__Y4HRWARE_TEMPORARY_OFFLINE_MODE__ = true;");
#endif
#ifdef Y4H_LOCAL_NO_LICENSE_MODE
            constexpr std::string_view noLicenseModePlaceholder =
                "window.__Y4HRWARE_NO_LICENSE_MODE__ = false;";
            const size_t noLicenseModePosition = html.find(noLicenseModePlaceholder);
            if (noLicenseModePosition == std::string::npos)
                throw std::runtime_error("The embedded Clips UI is missing its no-license mode setting");
            html.replace(noLicenseModePosition, noLicenseModePlaceholder.size(),
                "window.__Y4HRWARE_NO_LICENSE_MODE__ = true;");
#endif
            std::ofstream out(htmlPath, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("Could not create the Clips UI cache.");
            out << html;
            if (!out.good()) throw std::runtime_error("Could not write the Clips UI cache.");
        }

        auto recorder = std::make_shared<ClipRecorder>();
        auto recorderActionMutex = std::make_shared<std::mutex>();
        auto replayJobMutex = std::make_shared<std::mutex>();
        auto replayJob = std::make_shared<std::shared_ptr<ReplayJob>>();
        std::thread replayWorker;
        auto shareJobs = std::make_shared<std::map<std::string, std::shared_ptr<ShareJob>>>();
        auto shareMutex = std::make_shared<std::mutex>();
        auto shareSequence = std::make_shared<std::atomic<unsigned long long>>(0);
        webview::webview window(false, nullptr);
        window.set_title("Y4hrware Clips");
        window.set_size(1180, 760, WEBVIEW_HINT_NONE);

        auto nativeWindow = window.window();
        if (nativeWindow.ok()) {
            HWND hwnd = static_cast<HWND>(nativeWindow.value());
            applyAppWindowChrome(hwnd);
            ShowWindow(hwnd, SW_MAXIMIZE);
            UpdateWindow(hwnd);
        }

        window.bind("appMinimize", [&window](const std::string&) {
            auto handle = window.window();
            if (handle.ok()) ShowWindow(static_cast<HWND>(handle.value()), SW_MINIMIZE);
            return "true";
        });
        window.bind("appClose", [&window](const std::string&) {
            auto handle = window.window();
            if (handle.ok()) ShowWindow(static_cast<HWND>(handle.value()), SW_HIDE);
            window.terminate(); return "true";
        });
        window.bind("nativeShowReplaySaved", [](const std::string&) {
            return json({{"success", showReplaySavedOverlay()}}).dump();
        });

        window.bind("nativeStartDrag", [&window](const std::string&) {
            auto handle = window.window();
            if (handle.ok()) {
                HWND hwnd = static_cast<HWND>(handle.value());
                ReleaseCapture(); SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            }
            return "true";
        });
        window.bind("nativeLoadSettings", [mainSettingsPath](const std::string&) {
            return serializeSettings(loadSettings(mainSettingsPath.string()));
        });
        window.bind("nativeLoadClipSettings", [&clipSettings](const std::string&) {
            return clipSettingsJson(clipSettings).dump();
        });
        window.bind("nativeSaveClipSettings", [&clipSettings, clipSettingsPath, recorder](const std::string& req) {
            applyClipSettings(clipSettings, argument(req));
            replaySeconds = clipSettings.clipSeconds;
            replayHotkey = clipSettings.clipHotkey;
            if (!saveSettings(clipSettingsPath.string(), clipSettings))
                return json({{"success", false}, {"error", "Settings file could not be written"}}).dump();
            // Read the file back before reporting success. This prevents the UI
            // from displaying a value that was never actually persisted.
            clipSettings = loadSettings(clipSettingsPath.string());
            recorder->setAutoClipOnKill(clipSettings.clipAutoClipOnKill);
            return json({{"success", true}, {"settings", clipSettingsJson(clipSettings)}}).dump();
        });
        window.bind("nativeListClips", [clips](const std::string&) { return listClips(clips); });
        window.bind("nativeRecoverInterruptedBuffer", [recorder, clips, activeBuffer, recorderActionMutex](const std::string&) {
            std::lock_guard<std::mutex> actionLock(*recorderActionMutex);
            try {
                if (recorder->isRecording())
                    return json({{"success", true}, {"recoveryFound", false}}).dump();
                const AbandonedBuffer abandoned =
                    preserveStaleReplayBuffers(activeBuffer.parent_path(), activeBuffer, clips);
                return json({{"success", true}, {"recoveryFound", abandoned.found},
                    {"recoveryIndexed", abandoned.indexedMp4}}).dump();
            } catch (const std::exception& error) {
                return json({{"success", false}, {"error", error.what()}}).dump();
            }
        });
        window.bind("nativeCreateClipFolder", [clips](const std::string& req) {
            try {
                const json p = argument(req);
                const std::string requested = p.value("name", std::string());
                if (requested.find_first_not_of(" \t\r\n") == std::string::npos)
                    return json({{"success", false}, {"error", "Enter a folder name."}}).dump();
                const std::string name = cleanName(requested);
                if (name != requested) return json({{"success", false}, {"error", "Folder names cannot contain path separators or reserved characters."}}).dump();
                const fs::path parent = clipFolderPath(clips, p.value("parentFolder", std::string()), true);
                if (!fs::is_directory(parent)) return json({{"success", false}, {"error", "The parent folder no longer exists."}}).dump();
                const fs::path folder = parent / name;
                if (fs::exists(folder)) return json({{"success", false}, {"error", "A folder with that name already exists."}}).dump();
                std::error_code ec;
                fs::create_directory(folder, ec);
                if (ec) return json({{"success", false}, {"error", "The folder could not be created: " + ec.message()}}).dump();
                return json({{"success", true}, {"folder", fs::relative(folder, clips).generic_string()}}).dump();
            } catch (const std::exception& error) {
                return json({{"success", false}, {"error", error.what()}}).dump();
            }
        });
        window.bind("nativeDeleteClipFolder", [clips](const std::string& req) {
            try {
                const json p = argument(req);
                const fs::path folder = clipFolderPath(clips, p.value("folder", std::string()));
                if (folder == clips || !inside(folder, clips) || !fs::is_directory(folder))
                    return json({{"success", false}, {"error", "Folder not found."}}).dump();
                std::wstring source = fs::absolute(folder).wstring();
                source.push_back(L'\0');
                source.push_back(L'\0');
                SHFILEOPSTRUCTW operation{};
                operation.wFunc = FO_DELETE;
                operation.pFrom = source.c_str();
                operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
                const int result = SHFileOperationW(&operation);
                if (result != 0 || operation.fAnyOperationsAborted)
                    return json({{"success", false}, {"error", "The folder could not be moved to the Windows Recycle Bin."}}).dump();
                return json({{"success", true}}).dump();
            } catch (const std::exception& error) {
                return json({{"success", false}, {"error", error.what()}}).dump();
            }
        });
        window.bind("nativeOpenClipsFolder", [clips](const std::string&) {
            ShellExecuteW(nullptr, L"open", clips.c_str(), nullptr, nullptr, SW_SHOWNORMAL); return "true";
        });
        window.bind("nativeGetClipStorageStatus", [clips](const std::string&) {
            ULARGE_INTEGER available{}, total{}, free{};
            const bool ok = GetDiskFreeSpaceExW(clips.c_str(), &available, &total, &free) != FALSE;
            return json({{"success", ok}, {"free", ok ? available.QuadPart : 0},
                         {"capacity", ok ? total.QuadPart : 0}, {"path", clips.string()}}).dump();
        });
        window.bind("nativePickClips", [](const std::string& req) {
            json paths = json::array();
            const bool folderMode = argument(req).value("mode", std::string()) == "folder";
            IFileOpenDialog* dialog = nullptr;
            if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return paths.dump();
            DWORD opts{}; dialog->GetOptions(&opts);
            dialog->SetOptions(opts | FOS_FORCEFILESYSTEM | (folderMode ? FOS_PICKFOLDERS : (FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST)));
            COMDLG_FILTERSPEC filter[] = {{L"Video files", L"*.mp4;*.mkv;*.webm;*.mov;*.avi;*.m4v;*.wmv"}};
            if (!folderMode) dialog->SetFileTypes(1, filter);
            if (SUCCEEDED(dialog->Show(nullptr))) {
                if (folderMode) {
                    IShellItem* item = nullptr; PWSTR raw = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw))) {
                        paths.push_back(fs::path(raw).string()); CoTaskMemFree(raw);
                    }
                    if (item) item->Release();
                    dialog->Release(); return paths.dump();
                }
                IShellItemArray* items = nullptr;
                if (SUCCEEDED(dialog->GetResults(&items))) {
                    DWORD count{}; items->GetCount(&count);
                    for (DWORD i = 0; i < count; ++i) {
                        IShellItem* item = nullptr; PWSTR raw = nullptr;
                        if (SUCCEEDED(items->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw))) {
                            paths.push_back(fs::path(raw).string()); CoTaskMemFree(raw);
                        }
                        if (item) item->Release();
                    }
                    items->Release();
                }
            }
            dialog->Release(); return paths.dump();
        });
        window.bind("nativeImportClip", [clips](const std::string& req) {
            try {
                const json p = argument(req); const fs::path source(p.value("path", std::string()));
                const fs::path destination = clipFolderPath(clips, p.value("destFolder", std::string()), true);
                fs::create_directories(destination);
                unsigned imported = 0;
                if (fs::is_directory(source)) {
                    for (const auto& file : fs::directory_iterator(source)) {
                        if (file.is_regular_file() && videoFile(file.path())) {
                            fs::copy_file(file.path(), destination / file.path().filename(), fs::copy_options::overwrite_existing);
                            ++imported;
                        }
                    }
                } else {
                    if (!fs::is_regular_file(source) || !videoFile(source)) return json({{"success", false}, {"error", "Unsupported clip"}}).dump();
                    fs::copy_file(source, destination / source.filename(), fs::copy_options::overwrite_existing);
                    imported = 1;
                }
                usageClipsImported.fetch_add(imported);
                return json({{"success", true}, {"path", destination.string()}}).dump();
            } catch (const std::exception& e) { return json({{"success", false}, {"error", e.what()}}).dump(); }
        });
        window.bind("nativeRenameClip", [clips](const std::string& req) {
            try {
                const json p = argument(req); const fs::path source(p.value("path", std::string()));
                if (!inside(source, clips) || !fs::is_regular_file(source)) throw std::runtime_error("Clip not found");
                std::string title = cleanName(p.value("name", source.stem().string()));
                if (_stricmp(fs::path(title).extension().string().c_str(),
                             source.extension().string().c_str()) == 0)
                    title = fs::path(title).stem().string();
                const fs::path destination = source.parent_path() / (title + source.extension().string());
                if (destination == source)
                    return json({{"success", true}, {"path", source.string()}, {"name", source.filename().string()}}).dump();
                std::error_code ec;
                bool sameClip = false;
                if (fs::exists(destination)) {
                    sameClip = fs::equivalent(source, destination, ec);
                    if (ec) throw std::runtime_error("Could not verify the destination clip: " + ec.message());
                    if (!sameClip) {
                        throw std::runtime_error("A clip named \"" + destination.filename().string() +
                                                 "\" already exists in this folder.");
                    }
                }
                const fs::path oldThumb = source.parent_path() / (source.stem().string() + ".thumb.jpg");
                const fs::path newThumb = destination.parent_path() / (destination.stem().string() + ".thumb.jpg");
                const auto renamePath = [](const fs::path& from, const fs::path& to, std::error_code& error) {
                    bool sameFile = false;
                    if (fs::exists(to)) {
                        sameFile = fs::equivalent(from, to, error);
                        if (error) return;
                    }
                    if (!sameFile) {
                        fs::rename(from, to, error);
                        return;
                    }
                    fs::path temporary = from;
                    temporary += L".y4h-rename-" + std::to_wstring(GetTickCount64()) + L".tmp";
                    fs::rename(from, temporary, error);
                    if (error) return;
                    fs::rename(temporary, to, error);
                    if (error) {
                        std::error_code restoreError;
                        fs::rename(temporary, from, restoreError);
                        if (restoreError)
                            error = restoreError;
                    }
                };
                bool thumbnailMoved = false;
                if (fs::exists(oldThumb) && oldThumb != newThumb) {
                    const bool sameThumbnail = fs::exists(newThumb) && fs::equivalent(oldThumb, newThumb, ec);
                    if (ec) throw std::runtime_error("Could not verify the destination thumbnail: " + ec.message());
                    if (fs::exists(newThumb) && !sameThumbnail) {
                        fs::remove(newThumb, ec);
                        if (ec) throw std::runtime_error("The existing thumbnail could not be replaced: " + ec.message());
                    }
                    renamePath(oldThumb, newThumb, ec);
                    if (ec) throw std::runtime_error("The clip thumbnail could not be renamed: " + ec.message());
                    thumbnailMoved = true;
                }
                for (int attempt = 0; attempt < 6; ++attempt) {
                    renamePath(source, destination, ec);
                    if (!ec || (ec.value() != ERROR_SHARING_VIOLATION &&
                                ec.value() != ERROR_LOCK_VIOLATION) || attempt == 5)
                        break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
                if (ec) {
                    if (thumbnailMoved) {
                        std::error_code restoreError;
                        renamePath(newThumb, oldThumb, restoreError);
                        if (restoreError)
                            throw std::runtime_error("The clip could not be renamed and its thumbnail could not be restored: " + restoreError.message());
                    }
                    throw std::runtime_error("The clip could not be renamed: " + ec.message());
                }
                return json({{"success", true}, {"path", destination.string()}, {"name", destination.filename().string()}}).dump();
            } catch (const std::exception& e) { return json({{"success", false}, {"error", e.what()}}).dump(); }
        });
        window.bind("nativeDeleteClip", [clips](const std::string& req) {
            try {
                const fs::path source(argument(req).value("path", std::string()));
                if (!inside(source, clips) || !fs::is_regular_file(source)) throw std::runtime_error("Clip not found");
                fs::path trash = clips / ".trash"; fs::create_directories(trash);
                fs::path destination = trash / source.filename();
                if (fs::exists(destination)) destination = trash / (source.stem().string() + "_" + std::to_string(GetTickCount64()) + source.extension().string());
                const fs::path thumb = source.parent_path() / (source.stem().string() + ".thumb.jpg");
                fs::rename(source, destination);
                if (fs::exists(thumb)) fs::rename(thumb, trash / (destination.stem().string() + ".thumb.jpg"));
                return json({{"success", true}}).dump();
            } catch (const std::exception& e) { return json({{"success", false}, {"error", e.what()}}).dump(); }
        });
        window.bind("nativeMoveClip", [clips](const std::string& req) {
            try {
                const json p = argument(req); const fs::path source(p.value("path", std::string()));
                if (!inside(source, clips) || !fs::is_regular_file(source)) throw std::runtime_error("Clip not found");
                const fs::path target = clipFolderPath(clips, p.value("destFolder", std::string())); fs::create_directories(target);
                const fs::path thumb = source.parent_path() / (source.stem().string() + ".thumb.jpg");
                const fs::path destination = target / source.filename();
                if (destination == source) return json({{"success", false}, {"error", "Clip is already in this folder."}}).dump();
                if (fs::exists(destination)) return json({{"success", false}, {"error", "A clip with this name already exists in the destination folder."}}).dump();
                fs::rename(source, destination);
                if (fs::exists(thumb)) fs::rename(thumb, target / thumb.filename());
                return json({{"success", true}, {"path", destination.string()}}).dump();
            } catch (const std::exception& e) { return json({{"success", false}, {"error", e.what()}}).dump(); }
        });
        window.bind("nativeStartClipRecording", [recorder, clips, activeBuffer, recorderActionMutex, &clipSettings](const std::string& req) {
            std::lock_guard<std::mutex> actionLock(*recorderActionMutex);
            try {
                if (recorder->isRecording())
                    return json({{"success", false}, {"error", "The replay recorder is already running."}}).dump();
                const json p = argument(req);
                replaySeconds = std::clamp(p.value("seconds", 30), 5, 300);
                replayHotkey = std::clamp(p.value("hotkey", static_cast<int>(VK_F6)), 1, 255);
                std::error_code ec;
                fs::create_directories(activeBuffer.parent_path(), ec);
                if (ec) return json({{"success", false}, {"error", "The replay buffer folder could not be created: " + ec.message()}}).dump();
                const AbandonedBuffer abandoned =
                    preserveStaleReplayBuffers(activeBuffer.parent_path(), activeBuffer, clips);
                const bool ok = recorder->start(activeBuffer.string(), std::clamp(p.value("fps", 60), 15, 240),
                    std::clamp(p.value("height", 1080), 0, 2160),
                    p.value("includeCursor", true), p.value("enhancement", std::string("off")),
                    p.value("captureMode", std::string("screen")), p.value("game", std::string("auto")),
                    p.value("autoClipOnKill", false),
                    p.value("compatibilityMode", clipSettings.clipCompatibilityMode),
                    p.value("debugFrameDump", clipSettings.clipDebugFrameDump),
                    p.value("audioCapture", clipSettings.clipAudioCapture));
                const json status = json::parse(recorder->statusJson());
                return json({{"success", ok}, {"path", activeBuffer.string()},
                    {"error", ok ? "" : status.value("error", std::string("Recorder could not start"))},
                    {"recoveryFound", abandoned.found}, {"recoveryIndexed", abandoned.indexedMp4}}).dump();
            } catch (const std::exception& error) {
                return json({{"success", false}, {"error", error.what()}}).dump();
            }
        });
        window.bind("nativeStopClipRecording", [recorder, recorderActionMutex](const std::string&) {
            std::lock_guard<std::mutex> actionLock(*recorderActionMutex);
            recorder->stop();
            return recorder->statusJson();
        });
        window.bind("nativeClipRecordingStatus", [recorder](const std::string&) { return recorder->statusJson(); });
        window.bind("nativeSaveReplayClip", [recorder, clips, recorderActionMutex, replayJobMutex, replayJob, &replayWorker](const std::string&) {
            std::lock_guard<std::mutex> jobLock(*replayJobMutex);
            if (*replayJob && !(*replayJob)->finished.load())
                return json({{"success", false}, {"error", "A replay is already being saved."}}).dump();
            if (!recorder->isRecording())
                return json({{"success", false}, {"error", "Turn on the replay recorder before saving a replay."}}).dump();
            if (!recorder->hasCapturedFrames())
                return json({{"success", false}, {"error", "No frames have been captured yet. Wait for capture to start before saving a replay."}}).dump();
            if (replayWorker.joinable()) replayWorker.join();
            auto job = std::make_shared<ReplayJob>();
            *replayJob = job;
            replayWorker = std::thread([recorder, clips, recorderActionMutex, job, seconds = replaySeconds.load()] {
                try {
                    const auto now = std::chrono::system_clock::now();
                    const auto stamp = std::chrono::system_clock::to_time_t(now);
                    std::tm local{};
                    localtime_s(&local, &stamp);
                    std::ostringstream name;
                    name << "Replay_" << std::put_time(&local, "%Y-%m-%d_%H-%M-%S")
                         << "_" << GetTickCount64() << ".mp4";
                    const fs::path destination = clips / "Replays" / name.str();
                    {
                        std::error_code ec;
                        fs::create_directories(destination.parent_path(), ec);
                        if (ec) throw std::runtime_error("The replay folder could not be created: " + ec.message());
                    }
                    bool saved = false;
                    {
                        std::lock_guard<std::mutex> actionLock(*recorderActionMutex);
                        saved = recorder->saveReplay(destination.string(), seconds, [job](int progress) {
                            job->progress = std::clamp(progress, 0, 100);
                            std::lock_guard<std::mutex> lock(job->mutex);
                            job->stage = progress < 10 ? "Finalizing the current recording"
                                : progress < 95 ? "Trimming and encoding replay"
                                : "Restarting replay capture";
                        });
                    }
                    if (!saved) {
                        job->failed = true;
                        std::lock_guard<std::mutex> lock(job->mutex);
                        const json status = json::parse(recorder->statusJson());
                        job->error = status.value("error", std::string("Replay could not be saved."));
                    } else {
                        usageClipsSaved.fetch_add(1);
                        job->progress = 100;
                        std::lock_guard<std::mutex> lock(job->mutex);
                        job->stage = "Replay saved";
                    }
                } catch (const std::exception& error) {
                    job->failed = true;
                    std::lock_guard<std::mutex> lock(job->mutex);
                    job->error = error.what();
                } catch (...) {
                    job->failed = true;
                    std::lock_guard<std::mutex> lock(job->mutex);
                    job->error = "Replay could not be saved because of an unknown error.";
                }
                job->finished = true;
            });
            return json({{"success", true}, {"jobId", "active"}}).dump();
        });
        window.bind("nativeReplaySaveStatus", [replayJobMutex, replayJob](const std::string&) {
            std::lock_guard<std::mutex> jobLock(*replayJobMutex);
            if (!*replayJob) return json({{"success", false}, {"error", "No replay save is running."}}).dump();
            const auto job = *replayJob;
            std::lock_guard<std::mutex> lock(job->mutex);
            return json({{"success", true}, {"finished", job->finished.load()},
                {"failed", job->failed.load()}, {"progress", job->progress.load()},
                {"stage", job->stage}, {"error", job->error}}).dump();
        });
        window.bind("nativeValidateClipSession", [](const std::string&) {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
            return json({{"success", true}, {"localTest", true}}).dump();
#else
            try {
                license_state_lock::Guard sharedLicenseStateLock;
                const fs::path licensePath = persistentLicensePath();
                License license = loadLicense(licensePath.string());
                if (!license.activated || license.sessionToken.empty())
                    return json({{"success", false}, {"error", "Sign in with Discord in Y4hrware or the Launcher, then reopen Y4hrware Clip."}}).dump();

                HINTERNET session = WinHttpOpen(L"Y4hrware Clips Auth/1.0",
                    WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
                if (!session)
                    return json({{"success", false}, {"error", "Discord session verification could not initialize HTTP."}}).dump();
                WinHttpSetTimeouts(session, 5000, 5000, 7000, 7000);
                HINTERNET connection = WinHttpConnect(
                    session, L"y4hrware.vercel.app", INTERNET_DEFAULT_HTTPS_PORT, 0);
                HINTERNET request = connection ? WinHttpOpenRequest(connection,
                    L"POST", L"/api/license/heartbeat", nullptr, WINHTTP_NO_REFERER,
                    WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
                const std::wstring headers = L"Authorization: Bearer " +
                    std::wstring(license.sessionToken.begin(), license.sessionToken.end()) +
                    L"\r\nContent-Type: application/json\r\n";
                const char body[] = "{\"client\":\"clips\"}";
                const BOOL sent = request && WinHttpSendRequest(request, headers.c_str(),
                    static_cast<DWORD>(-1L), const_cast<char*>(body),
                    static_cast<DWORD>(sizeof(body) - 1), static_cast<DWORD>(sizeof(body) - 1), 0);
                const BOOL received = sent && WinHttpReceiveResponse(request, nullptr);
                DWORD status = 0, statusSize = sizeof(status);
                if (received) WinHttpQueryHeaders(request,
                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
                std::string response;
                DWORD available = 0;
                while (received && response.size() < 65536 &&
                    WinHttpQueryDataAvailable(request, &available) && available > 0) {
                    std::vector<char> buffer(std::min<DWORD>(
                        available, 65536 - static_cast<DWORD>(response.size())));
                    DWORD read = 0;
                    if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read) ||
                        read == 0) break;
                    response.append(buffer.data(), read);
                }
                if (request) WinHttpCloseHandle(request);
                if (connection) WinHttpCloseHandle(connection);
                WinHttpCloseHandle(session);
                if (!received || status < 200 || status >= 300)
                    return json({{"success", false}, {"error", "Discord session verification failed (HTTP " +
                        std::to_string(status) + "). Please sign in again."}}).dump();

                const json payload = json::parse(response);
                if (!payload.is_object() || !payload.value("valid", false))
                    return json({{"success", false}, {"error", "Discord session is invalid. Please sign in again."}}).dump();
                const std::string role = payload.value("role", std::string{});
                if (role != "member" && role != "crew" && role != "owner")
                    return json({{"success", false}, {"error", "Discord session returned an invalid account role."}}).dump();
                license.role = role;
                const std::string refreshedToken = payload.value("sessionToken", std::string{});
                if (!refreshedToken.empty()) license.sessionToken = refreshedToken;
                if (!saveLicense(licensePath.string(), license))
                    return json({{"success", false}, {"error", "Could not safely save the verified Discord session."}}).dump();
                return json({{"success", true}}).dump();
            } catch (const std::exception& error) {
                return json({{"success", false}, {"error", std::string("Discord session verification failed: ") +
                    error.what()}}).dump();
            }
#endif
        });
        window.bind("nativeClipUsageHeartbeat", [](const std::string&) {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
            return json({{"success", true}}).dump();
#else
            license_state_lock::Guard sharedLicenseStateLock;
            const fs::path licensePath = persistentLicensePath();
            License license = loadLicense(licensePath.string());
            if (!license.activated || license.sessionToken.empty())
                return json({{"success", false}, {"error", "No active license session."}}).dump();

            const unsigned clipsSaved = usageClipsSaved.exchange(0);
            const unsigned clipsImported = usageClipsImported.exchange(0);
            const unsigned clipsShared = usageClipsShared.exchange(0);
            const unsigned reportedClipsSaved = clipsSaved < 10u ? clipsSaved : 10u;
            const unsigned reportedClipsImported = clipsImported < 10u ? clipsImported : 10u;
            const unsigned reportedClipsShared = clipsShared < 10u ? clipsShared : 10u;
            auto restoreUsageActions = [&]() {
                usageClipsSaved.fetch_add(clipsSaved);
                usageClipsImported.fetch_add(clipsImported);
                usageClipsShared.fetch_add(clipsShared);
            };
            HINTERNET session = WinHttpOpen(L"Y4hrware Clips Usage/1.0",
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (!session) {
                restoreUsageActions();
                return json({{"success", false}, {"error", "Usage heartbeat could not initialize HTTP."}}).dump();
            }
            WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
            HINTERNET connection = WinHttpConnect(session, L"y4hrware.vercel.app", INTERNET_DEFAULT_HTTPS_PORT, 0);
            HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST",
                L"/api/license/heartbeat", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                WINHTTP_FLAG_SECURE) : nullptr;
            const std::wstring headers = L"Authorization: Bearer " +
                std::wstring(license.sessionToken.begin(), license.sessionToken.end()) +
                L"\r\nContent-Type: application/json\r\n";
            const std::string body = json({
                {"client", "clips"},
                {"actions", {
                    {"clipsSaved", reportedClipsSaved},
                    {"clipsImported", reportedClipsImported},
                    {"clipsShared", reportedClipsShared}
                }}
            }).dump();
            const BOOL sent = request && WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(-1L),
                const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                static_cast<DWORD>(body.size()), 0);
            const BOOL received = sent && WinHttpReceiveResponse(request, nullptr);
            DWORD status = 0, statusSize = sizeof(status);
            if (received) WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
            std::string response;
            DWORD available = 0;
            while (received && WinHttpQueryDataAvailable(request, &available) && available > 0) {
                const size_t offset = response.size();
                response.resize(offset + available);
                DWORD read = 0;
                if (!WinHttpReadData(request, response.data() + offset, available, &read)) break;
                response.resize(offset + read);
            }
            if (request) WinHttpCloseHandle(request);
            if (connection) WinHttpCloseHandle(connection);
            WinHttpCloseHandle(session);
            if (!received || status < 200 || status >= 300) {
                restoreUsageActions();
                return json({{"success", false}, {"error", "Usage heartbeat request failed (HTTP " +
                    std::to_string(status) + ")."}}).dump();
            }
            usageClipsSaved.fetch_add(clipsSaved - reportedClipsSaved);
            usageClipsImported.fetch_add(clipsImported - reportedClipsImported);
            usageClipsShared.fetch_add(clipsShared - reportedClipsShared);
            if (!response.empty()) {
                try {
                    const json payload = json::parse(response);
                    const std::string refreshedToken = payload.value("sessionToken", std::string());
                    if (!refreshedToken.empty()) {
                        license.sessionToken = refreshedToken;
                        if (!saveLicense(licensePath.string(), license))
                            return json({{"success", false}, {"error", "Could not save the refreshed license session."}}).dump();
                    }
                } catch (const json::exception& error) {
                    return json({{"success", false}, {"error", error.what()}}).dump();
                }
            }
            return json({{"success", true}}).dump();
#endif
        });
        window.bind("nativeGetClipShareAuthorization", [](const std::string&) {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
#ifdef Y4H_LOCAL_NO_LICENSE_MODE
            return std::string(R"({"success":false,"error":"Clip sharing requires an authenticated license session and is unavailable in this no-license test build."})");
#else
            return std::string(R"({"success":false,"error":"Clip sharing is temporarily unavailable."})");
#endif
#else
            license_state_lock::Guard sharedLicenseStateLock;
            const License license = loadLicense(persistentLicensePath().string());
            if (!license.activated || license.sessionToken.empty()) return std::string(R"({"success":false,"error":"Sign in to Y4hrware before sharing a clip."})");
            return json({{"success", true}, {"server", "https://y4hrware.vercel.app"}, {"token", license.sessionToken}}).dump();
#endif
        });
        window.bind("nativeStartClipShare", [clips, shareJobs, shareMutex, shareSequence](const std::string& req) {
#if defined(Y4H_TEMPORARY_OFFLINE_MODE) || defined(Y4H_LOCAL_NO_LICENSE_MODE)
            (void)clips;
            (void)shareJobs;
            (void)shareMutex;
            (void)shareSequence;
            (void)req;
#ifdef Y4H_LOCAL_NO_LICENSE_MODE
            return json({{"success", false}, {"error", "Clip sharing requires an authenticated license session and is unavailable in this no-license test build."}}).dump();
#else
            return json({{"success", false}, {"error", "Clip sharing is temporarily unavailable."}}).dump();
#endif
#else
            const json p = argument(req); const fs::path source(p.value("path", std::string()));
            if (!inside(source, clips) || !fs::is_regular_file(source) || !videoFile(source)) return json({{"success", false}, {"error", "Clip not found"}}).dump();
            const std::string id = std::to_string(++*shareSequence); auto job = std::make_shared<ShareJob>();
            { std::lock_guard lock(*shareMutex); (*shareJobs)[id] = job; }
            std::thread([source, p, job] {
                const bool ok = uploadClip(source, p, job);
                if (ok) usageClipsShared.fetch_add(1);
                job->failed = !ok;
                job->finished = true;
            }).detach();
            return json({{"success", true}, {"jobId", id}}).dump();
#endif
        });
        window.bind("nativeClipShareStatus", [shareJobs, shareMutex](const std::string& req) {
            const std::string id = argument(req).value("jobId", std::string()); std::shared_ptr<ShareJob> job;
            { std::lock_guard lock(*shareMutex); const auto it = shareJobs->find(id); if (it == shareJobs->end()) return json({{"success", false}, {"error", "Upload job not found"}}).dump(); job = it->second; }
            json result; { std::lock_guard lock(job->mutex); result = {{"success", true}, {"finished", job->finished.load()}, {"failed", job->failed.load()}, {"progress", job->progress.load()}, {"message", job->message}, {"url", job->url}}; }
            if (job->finished) { std::lock_guard lock(*shareMutex); shareJobs->erase(id); }
            return result.dump();
        });

        std::thread hotkey;
        std::thread updateThread;
        struct WorkerThreadGuard {
            std::thread& hotkey;
            std::thread& update;
            std::thread& replay;
            ~WorkerThreadGuard() {
                running = false;
                if (update.joinable()) update.join();
                if (hotkey.joinable()) hotkey.join();
                if (replay.joinable()) replay.join();
            }
        } workerGuard{hotkey, updateThread, replayWorker};

        hotkey = std::thread([&window, recorder]() {
            bool down = false;
            while (running) {
                const bool current = (GetAsyncKeyState(replayHotkey.load()) & 0x8000) != 0;
                if (current && !down && recorder->isRecording()) window.dispatch([&window] { window.eval("triggerReplayClipFromNative()"); });
                down = current; std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });

        window.navigate(fileUrl(htmlPath));
#ifndef Y4H_DISABLE_AUTO_UPDATE
        updateThread = std::thread([&window] {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            auto progress = [&window](int percent, const std::string& detail) {
                window.dispatch([&window, percent, detail] {
                    window.eval("showClipUpdateProgress(" + std::to_string(percent) + "," + json(detail).dump() + ")");
                });
            };
            if (!running || !downloadAndLaunchClipUpdate(clipVersion, progress, [] { return !running.load(); })) return;
            progress(100, "Restarting with the new version");
            std::this_thread::sleep_for(std::chrono::milliseconds(700));
            window.dispatch([&window] { window.terminate(); });
        });
#endif
        window.run();
        running = false;
        if (updateThread.joinable()) updateThread.join();
        if (hotkey.joinable()) hotkey.join();
        if (replayWorker.joinable()) replayWorker.join();
        recorder->stop();
        const json finalRecorderStatus = json::parse(recorder->statusJson());
        if (!finalRecorderStatus.value("error", std::string()).empty()) {
            try {
                const AbandonedBuffer preserved = preserveAbandonedBuffer(activeBuffer, clips);
                if (preserved.found) {
                    const std::string message = preserved.indexedMp4
                        ? "A replay buffer with an MP4 index was preserved in the Recovery folder after recorder shutdown.\n"
                        : "An incomplete replay buffer was preserved in the Recovery folder after recorder shutdown.\n";
                    OutputDebugStringA(message.c_str());
                }
            } catch (const std::exception& error) {
                const std::string message = std::string("Could not preserve the replay buffer during shutdown: ") + error.what() + "\n";
                OutputDebugStringA(message.c_str());
            }
        } else {
            std::error_code bufferCleanupError;
            fs::remove(activeBuffer, bufferCleanupError);
            if (bufferCleanupError) {
                const std::string message = "Could not remove the temporary replay buffer: " + bufferCleanupError.message();
                OutputDebugStringA(message.c_str());
            }
        }
    } catch (const std::exception& error) {
        const std::string message = std::string("Y4hrware Clips could not start:\n") + error.what();
        OutputDebugStringA(message.c_str());
        MessageBoxA(nullptr, message.c_str(), "Y4hrware Clips", MB_OK | MB_ICONERROR);
        CoUninitialize(); return 1;
    } catch (...) {
        OutputDebugStringA("Y4hrware Clips could not start: unknown native error\n");
        MessageBoxA(nullptr, "Y4hrware Clips could not start because of an unknown native error.",
                    "Y4hrware Clips", MB_OK | MB_ICONERROR);
        CoUninitialize(); return 1;
    }
    CoUninitialize();
    CloseHandle(instanceMutex);
    return 0;
}
