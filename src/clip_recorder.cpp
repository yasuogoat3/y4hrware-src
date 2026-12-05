#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "clip_recorder.hpp"
#include "clip_audio_capture.hpp"
#include "clip_recovery.hpp"
#include "clip_frame_utils.hpp"

#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <d3d10.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/base.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#endif

#include <chrono>
#include <algorithm>
#include <array>
#include <vector>
#include <iterator>
#include <cwctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <ctime>
#include <sstream>
#include <condition_variable>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

using namespace std::chrono;

static std::string jsonEscapeRecorder(const std::string& value) {
    std::string out;
    for (char ch : value) {
        if (ch == '\\' || ch == '"') out.push_back('\\');
        if (ch == '\n') out += "\\n";
        else if (ch != '\r') out.push_back(ch);
    }
    return out;
}

static std::string recorderHresult(const char* stage, HRESULT result) {
    std::ostringstream message;
    message << stage << " failed (HRESULT 0x"
            << std::hex << std::uppercase << static_cast<unsigned long>(result) << ").";
    return message.str();
}

#ifdef _WIN32
static void appendClipRecorderLog(const std::string& message) {
    const wchar_t* appData = _wgetenv(L"APPDATA");
    if (!appData || !*appData) {
        OutputDebugStringA((message + "\n").c_str());
        return;
    }
    const std::filesystem::path directory =
        std::filesystem::path(appData) / L"Y4hrware";
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        OutputDebugStringA((message + "\n").c_str());
        return;
    }
    std::ofstream log(directory / L"clip-recorder.log", std::ios::app);
    if (!log) {
        OutputDebugStringA((message + "\n").c_str());
        return;
    }
    const auto now = system_clock::to_time_t(system_clock::now());
    std::tm localTime{};
    localtime_s(&localTime, &now);
    log << std::put_time(&localTime, "%Y-%m-%d %H:%M:%S") << " " << message << '\n';
}

static std::string wideToUtf8Recorder(std::wstring_view value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
            static_cast<int>(value.size()), result.data(), size, nullptr, nullptr) != size)
        return {};
    return result;
}

static bool writeBgraPng(const std::filesystem::path& path, const std::uint8_t* pixels,
                         UINT width, UINT height, UINT stride, std::string& error) {
    if (!pixels || width == 0 || height == 0 ||
        stride < static_cast<unsigned long long>(width) * 4 ||
        static_cast<unsigned long long>(stride) * height > MAXDWORD) {
        error = "The PNG frame dimensions or stride are invalid.";
        return false;
    }
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&factory));
    ComPtr<IWICStream> stream;
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    ComPtr<IWICBitmapEncoder> encoder;
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &properties);
    if (SUCCEEDED(hr)) hr = frame->Initialize(properties.Get());
    if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&pixelFormat);
    if (SUCCEEDED(hr) && pixelFormat != GUID_WICPixelFormat32bppBGRA)
        hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    if (SUCCEEDED(hr)) hr = frame->WritePixels(height, stride,
        stride * height, const_cast<BYTE*>(pixels));
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) {
        error = recorderHresult("PNG frame dump", hr);
        return false;
    }
    return true;
}

static bool dumpTexturePng(ID3D11DeviceContext* context, ID3D11Texture2D* texture,
                           const std::filesystem::path& path, std::string& error) {
    if (!context || !texture) {
        error = "The captured frame is unavailable for PNG export.";
        return false;
    }
    D3D11_TEXTURE2D_DESC description{};
    texture->GetDesc(&description);
    if (description.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
        description.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
        error = "The captured frame is not BGRA and cannot be written as a raw PNG.";
        return false;
    }
    description.Usage = D3D11_USAGE_STAGING;
    description.BindFlags = 0;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    description.MiscFlags = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    HRESULT hr = E_FAIL;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    texture->GetDevice(&device);
    hr = device ? device->CreateTexture2D(&description, nullptr, &staging) : E_FAIL;
    if (FAILED(hr)) {
        error = recorderHresult("Create PNG staging texture", hr);
        return false;
    }
    context->CopyResource(staging.Get(), texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) {
        error = recorderHresult("Map PNG staging texture", hr);
        return false;
    }
    std::vector<std::uint8_t> pixels;
    const bool copied = y4h::clips::copyPitchedBgraToContiguous(
        static_cast<const std::uint8_t*>(mapped.pData), mapped.RowPitch,
        description.Width, description.Height, pixels);
    context->Unmap(staging.Get(), 0);
    if (!copied) {
        error = "The captured BGRA frame has an invalid mapped row pitch.";
        return false;
    }
    return writeBgraPng(path, pixels.data(), description.Width, description.Height,
                        description.Width * 4, error);
}

static std::string sinkWriterTransformNames(IMFSinkWriter* writer, DWORD streamIndex) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IMFSinkWriterEx> writerEx;
    if (FAILED(writer->QueryInterface(IID_PPV_ARGS(&writerEx))))
        return "Sink Writer did not expose its transform chain";
    std::vector<std::string> names;
    for (DWORD index = 0; index < 16; ++index) {
        ComPtr<IMFTransform> transform;
        GUID category{};
        if (FAILED(writerEx->GetTransformForStream(streamIndex, index, &category, &transform))) break;
        ComPtr<IMFAttributes> attributes;
        std::wstring name;
        if (SUCCEEDED(transform->GetAttributes(&attributes))) {
            UINT32 length = 0;
            if (SUCCEEDED(attributes->GetStringLength(MFT_FRIENDLY_NAME_Attribute, &length))) {
                name.resize(static_cast<std::size_t>(length) + 1);
                if (SUCCEEDED(attributes->GetString(MFT_FRIENDLY_NAME_Attribute,
                        name.data(), static_cast<UINT32>(name.size()), &length)))
                    name.resize(length);
                else
                    name.clear();
            }
        }
        names.push_back(name.empty() ? "Unnamed Media Foundation transform"
                                     : wideToUtf8Recorder(name));
    }
    if (names.empty()) return "Media Foundation Sink Writer (no transform name exposed)";
    std::string result;
    for (std::size_t index = 0; index < names.size(); ++index) {
        if (!result.empty()) result += " -> ";
        result += names[index];
    }
    return result;
}

static bool dumpFirstDecodedFramePng(const std::filesystem::path& videoPath,
                                     const std::filesystem::path& pngPath,
                                     std::string& error) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IMFAttributes> attributes;
    HRESULT hr = MFCreateAttributes(&attributes, 2);
    if (SUCCEEDED(hr))
        hr = attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);
    if (SUCCEEDED(hr))
        hr = attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    ComPtr<IMFSourceReader> reader;
    if (SUCCEEDED(hr))
        hr = MFCreateSourceReaderFromURL(videoPath.c_str(), attributes.Get(), &reader);
    ComPtr<IMFMediaType> outputType;
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&outputType);
    if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    if (SUCCEEDED(hr))
        hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                         nullptr, outputType.Get());
    if (FAILED(hr)) {
        error = recorderHresult("Configure decoded PNG frame", hr);
        return false;
    }
    DWORD flags = 0;
    ComPtr<IMFSample> sample;
    hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr,
                            &flags, nullptr, &sample);
    if (FAILED(hr) || !sample) {
        error = recorderHresult("Read decoded PNG frame", FAILED(hr) ? hr : MF_E_INVALID_FILE_FORMAT);
        return false;
    }
    ComPtr<IMFMediaType> actualType;
    hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &actualType);
    UINT32 width = 0;
    UINT32 height = 0;
    if (SUCCEEDED(hr)) hr = MFGetAttributeSize(actualType.Get(), MF_MT_FRAME_SIZE, &width, &height);
    UINT32 strideValue = 0;
    if (SUCCEEDED(hr)) {
        hr = actualType->GetUINT32(MF_MT_DEFAULT_STRIDE, &strideValue);
        if (FAILED(hr)) {
            strideValue = width;
            hr = S_OK;
        }
    }
    ComPtr<IMFMediaBuffer> buffer;
    if (SUCCEEDED(hr)) hr = sample->ConvertToContiguousBuffer(&buffer);
    BYTE* data = nullptr;
    DWORD maxLength = 0;
    DWORD currentLength = 0;
    if (SUCCEEDED(hr)) hr = buffer->Lock(&data, &maxLength, &currentLength);
    const std::size_t stride = strideValue;
    std::size_t alignedHeight = height;
    if (stride != 0) {
        const std::size_t totalRows = currentLength / stride;
        if (totalRows * 2 % 3 == 0 && totalRows * 2 / 3 >= height)
            alignedHeight = totalRows * 2 / 3;
    }
    std::vector<std::uint8_t> pixels;
    if (SUCCEEDED(hr) && !y4h::clips::convertPitchedNv12ToBgra(
            data, currentLength, stride, width, height, alignedHeight, pixels))
        hr = MF_E_INVALID_FILE_FORMAT;
    if (data) buffer->Unlock();
    if (FAILED(hr)) {
        error = recorderHresult("Copy decoded PNG frame", hr);
        return false;
    }
    return writeBgraPng(pngPath, pixels.data(), width, height, width * 4, error);
}

static std::wstring normalizeOcrText(std::wstring_view text) {
    std::wstring normalized;
    normalized.reserve(text.size());
    for (wchar_t ch : text) {
        WORD characterType = 0;
        const bool cjkLetter = (ch >= 0x3040 && ch <= 0x30FF) ||
            (ch >= 0x3400 && ch <= 0x9FFF) ||
            (ch >= 0xAC00 && ch <= 0xD7AF) ||
            (ch >= 0xF900 && ch <= 0xFAFF);
        if (cjkLetter || (GetStringTypeW(CT_CTYPE1, &ch, 1, &characterType) &&
            (characterType & (C1_ALPHA | C1_DIGIT)))) {
            normalized.push_back(static_cast<wchar_t>(std::towlower(ch)));
        }
    }
    return normalized;
}

static bool isBloxFruitsKillMessage(const std::wstring& text) {
    const auto normalized = normalizeOcrText(text);
    const auto contains = [&normalized](std::wstring_view term) {
        return normalized.find(term) != std::wstring::npos;
    };
    return (contains(L"bounty") && contains(L"notawarded") && contains(L"friendly") && contains(L"pvp")) ||
        (contains(L"earned") && contains(L"bountyfromkilling")) ||
        (contains(L"noreward") && contains(L"alreadykilledeachother"));
}

static HRESULT drawCursorOnTexture(ID3D11Texture2D* texture, const RECT& desktopCoordinates) {
    if (!texture) return E_INVALIDARG;
    Microsoft::WRL::ComPtr<IDXGISurface1> surface;
    HRESULT hr = texture->QueryInterface(IID_PPV_ARGS(&surface));
    if (FAILED(hr)) return hr;

    HDC dc = nullptr;
    hr = surface->GetDC(FALSE, &dc);
    if (FAILED(hr) || !dc) return FAILED(hr) ? hr : E_FAIL;

    POINT position{};
    if (!GetCursorPos(&position)) {
        surface->ReleaseDC(nullptr);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    CURSORINFO cursorInfo{};
    cursorInfo.cbSize = sizeof(cursorInfo);
    HCURSOR cursor = nullptr;
    if (GetCursorInfo(&cursorInfo) && cursorInfo.hCursor) cursor = cursorInfo.hCursor;
    // Roblox can deliberately hide its cursor. Replay clips must still show a
    // pointer, so fall back to the standard arrow at the physical mouse position.
    if (!cursor) cursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));

    ICONINFO iconInfo{};
    int hotspotX = 0;
    int hotspotY = 0;
    if (cursor && GetIconInfo(cursor, &iconInfo)) {
        hotspotX = static_cast<int>(iconInfo.xHotspot);
        hotspotY = static_cast<int>(iconInfo.yHotspot);
        if (iconInfo.hbmMask) DeleteObject(iconInfo.hbmMask);
        if (iconInfo.hbmColor) DeleteObject(iconInfo.hbmColor);
    }

    const int x = position.x - desktopCoordinates.left - hotspotX;
    const int y = position.y - desktopCoordinates.top - hotspotY;
    const BOOL drawn = cursor && DrawIconEx(
        dc, x, y, cursor, 0, 0, 0, nullptr, DI_NORMAL | DI_COMPAT);
    const DWORD drawError = drawn ? ERROR_SUCCESS : GetLastError();
    const HRESULT releaseResult = surface->ReleaseDC(nullptr);
    if (!drawn) return HRESULT_FROM_WIN32(drawError ? drawError : ERROR_GEN_FAILURE);
    return releaseResult;
}

static std::wstring windowProcessName(HWND hwnd) {
    DWORD processId = 0;
    GetWindowThreadProcessId(hwnd, &processId);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return {};
    wchar_t path[2048]{};
    DWORD size = static_cast<DWORD>(std::size(path));
    const BOOL read = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    if (!read) return {};
    std::wstring executable(path, size);
    const size_t separator = executable.find_last_of(L"\\/");
    executable = separator == std::wstring::npos ? executable : executable.substr(separator + 1);
    std::transform(executable.begin(), executable.end(), executable.begin(), ::towlower);
    return executable;
}

static bool isKnownGameProcess(const std::wstring& executable) {
    static const std::unordered_set<std::wstring_view> names = {
        L"robloxplayerbeta.exe", L"valorant-win64-shipping.exe", L"r5apex.exe",
        L"fortniteclient-win64-shipping.exe", L"minecraft.windows.exe", L"javaw.exe",
        L"cs2.exe", L"csgo.exe", L"overwatch.exe", L"overwatch2.exe",
        L"league of legends.exe", L"leagueclient.exe", L"dota2.exe",
        L"destiny2.exe", L"rainbow6.exe", L"rainbowsix.exe",
        L"pubg.exe", L"tslgame.exe", L"deadbydaylight-win64-shipping.exe",
        L"rocketleague.exe", L"gta5.exe", L"cyberpunk2077.exe", L"eldenring.exe",
        L"helldivers2.exe", L"starfield.exe", L"palworld-win64-shipping.exe",
        L"forza_horizon5.exe", L"forza_x64_release_final.exe",
        L"thefinals.exe", L"arcraiders.exe", L"deltaforceclient-win64-shipping.exe",
        L"cod.exe", L"modernwarfare.exe", L"blackops.exe", L"battlefield.exe",
        L"bf2042.exe", L"titanfall2.exe", L"rustclient.exe", L"rust.exe",
        L"dayz_x64.exe", L"7daystodie.exe", L"valheim.exe", L"terraria.exe",
        L"among us.exe", L"amongus.exe", L"stardew valley.exe", L"hades.exe",
        L"baldursgate3.exe", L"bg3.exe", L"witcher3.exe",
        L"sekiro.exe", L"liesofp.exe", L"genshinimpact.exe", L"starrail.exe",
        L"zenlesszonezero.exe", L"wutheringwaves.exe", L"warframe.x64.exe",
        L"warframe.exe", L"escape from tarkov.exe", L"eft.exe", L"eftclient.exe",
        L"arma3_x64.exe", L"arma3.exe", L"satisfactory.exe", L"factorio.exe",
        L"noita.exe", L"risk of rain 2.exe", L"rungame.exe", L"eurotrucks2.exe",
        L"american truck simulator.exe", L"trackmania.exe", L"geometrydash.exe",
        L"fallguys_client_game.exe", L"fallguys_client.exe", L"splitgate.exe",
        L"splitgate2.exe", L"battlebit.exe", L"content warning.exe", L"lethal company.exe",
        L"phasmophobia.exe", L"theforest.exe", L"sons of the forest.exe",
        L"amnesia.exe", L"fivem.exe", L"gta_sa.exe", L"wow.exe", L"wowclassic.exe",
        L"runescape.exe", L"rs2client.exe", L"runescape.exe", L"golfit.exe",
        L"unreal.exe", L"unity.exe"
    };
    return names.count(executable) != 0;
}

static RECT monitorBoundsForWindow(HWND hwnd) {
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (monitor && GetMonitorInfoW(monitor, &monitorInfo)) return monitorInfo.rcMonitor;
    return {};
}

static bool isFullscreenForegroundWindow(HWND hwnd, const std::wstring& executable) {
    if (!hwnd || hwnd != GetForegroundWindow() || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
    static const std::unordered_set<std::wstring_view> excluded = {
        L"explorer.exe", L"applicationframehost.exe", L"searchhost.exe",
        L"startmenuexperiencehost.exe", L"y4hrware.exe", L"y4hrware-clip.exe",
        L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"opera.exe",
        L"discord.exe", L"vlc.exe", L"mpc-hc64.exe", L"mpc-hc.exe",
        L"obs64.exe", L"obs32.exe", L"code.exe", L"notepad.exe", L"steam.exe",
        L"epicgameslauncher.exe", L"riotclientservices.exe", L"battle.net.exe",
        L"ubisoftconnect.exe", L"eadesktop.exe", L"goggalaxy.exe",
        L"photoshop.exe", L"premiere.exe", L"afterfx.exe"
    };
    if (executable.empty() || isKnownGameProcess(executable) ||
        excluded.count(executable) != 0) return false;
    RECT bounds{};
    if (!GetWindowRect(hwnd, &bounds)) return false;
    const RECT monitorBounds = monitorBoundsForWindow(hwnd);
    const LONG width = (std::min)(bounds.right, monitorBounds.right) -
        (std::max)(bounds.left, monitorBounds.left);
    const LONG height = (std::min)(bounds.bottom, monitorBounds.bottom) -
        (std::max)(bounds.top, monitorBounds.top);
    const LONG monitorWidth = monitorBounds.right - monitorBounds.left;
    const LONG monitorHeight = monitorBounds.bottom - monitorBounds.top;
    return monitorWidth > 0 && monitorHeight > 0 &&
        static_cast<long long>(width) * 100 >= static_cast<long long>(monitorWidth) * 80 &&
        static_cast<long long>(height) * 100 >= static_cast<long long>(monitorHeight) * 80;
}

static bool getWindowClientRect(HWND hwnd, RECT& captureRect) {
    RECT client{};
    if (!hwnd || !GetClientRect(hwnd, &client)) return false;
    POINT topLeft{client.left, client.top};
    POINT bottomRight{client.right, client.bottom};
    if (!ClientToScreen(hwnd, &topLeft) || !ClientToScreen(hwnd, &bottomRight)) return false;
    captureRect = {topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
    return captureRect.right - captureRect.left >= 64 &&
        captureRect.bottom - captureRect.top >= 64;
}

static HWND findGameWindow(const std::string& game) {
    const HWND foreground = GetForegroundWindow();
    const std::wstring foregroundExecutable = windowProcessName(foreground);
    if (isKnownGameProcess(foregroundExecutable)) return foreground;
    if (isFullscreenForegroundWindow(foreground, foregroundExecutable)) return foreground;
    struct Search {
        HWND foreground;
        HWND result = nullptr;
        long long largestArea = 0;
        std::unordered_map<DWORD, std::wstring> processNames;
    } search{foreground};
    DWORD foregroundProcessId = 0;
    GetWindowThreadProcessId(foreground, &foregroundProcessId);
    if (foregroundProcessId) search.processNames.emplace(foregroundProcessId, foregroundExecutable);
    EnumWindows([](HWND hwnd, LPARAM value) -> BOOL {
        auto* state = reinterpret_cast<Search*>(value);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
        DWORD processId = 0;
        GetWindowThreadProcessId(hwnd, &processId);
        auto processName = state->processNames.find(processId);
        if (processName == state->processNames.end()) {
            processName = state->processNames.emplace(processId, windowProcessName(hwnd)).first;
        }
        if (!isKnownGameProcess(processName->second)) return TRUE;
        RECT bounds{};
        if (!getWindowClientRect(hwnd, bounds)) return TRUE;
        const long long area = static_cast<long long>(bounds.right - bounds.left) *
            (bounds.bottom - bounds.top);
        if (hwnd == state->foreground) {
            state->result = hwnd;
            return FALSE;
        }
        if (area > state->largestArea) {
            state->largestArea = area;
            state->result = hwnd;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    (void)game;
    return search.result;
}

class GameWindowCapture {
public:
    bool start(HWND hwnd, ID3D11Device* d3dDevice, bool includeCursor, std::string& error) {
        try {
            if (!winrt::Windows::Graphics::Capture::GraphicsCaptureSession::IsSupported()) {
                error = "This version of Windows does not support isolated game-window capture.";
                return false;
            }
            auto interop = winrt::get_activation_factory<
                winrt::Windows::Graphics::Capture::GraphicsCaptureItem,
                IGraphicsCaptureItemInterop>();
            winrt::check_hresult(interop->CreateForWindow(
                hwnd,
                winrt::guid_of<winrt::Windows::Graphics::Capture::GraphicsCaptureItem>(),
                winrt::put_abi(item_)));

            Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
            HRESULT hr = d3dDevice->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
            if (FAILED(hr)) {
                error = "The game capture device could not be connected to Windows Graphics Capture.";
                return false;
            }
            winrt::com_ptr<IInspectable> inspectableDevice;
            winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(
                dxgiDevice.Get(), inspectableDevice.put()));
            winrtDevice_ = inspectableDevice.as<
                winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice>();
            const auto size = item_.Size();
            if (size.Width < 64 || size.Height < 64) {
                error = "The detected game window is too small to capture.";
                return false;
            }
            poolSize_ = size;
            framePool_ = winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool::CreateFreeThreaded(
                winrtDevice_,
                winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                2,
                poolSize_);
            session_ = framePool_.CreateCaptureSession(item_);
            session_.IsCursorCaptureEnabled(includeCursor);
            session_.StartCapture();
            window_ = hwnd;
            return true;
        } catch (const winrt::hresult_error& exception) {
            error = "Isolated game-window capture could not start (HRESULT " +
                std::to_string(static_cast<unsigned long>(exception.code())) + ").";
            stop();
            return false;
        }
    }

    void stop() {
        try {
            if (session_) session_.Close();
            if (framePool_) framePool_.Close();
        } catch (const winrt::hresult_error&) {
        }
        session_ = nullptr;
        framePool_ = nullptr;
        item_ = nullptr;
        winrtDevice_ = nullptr;
        window_ = nullptr;
    }

    HWND window() const { return window_; }

    HRESULT copyNextFrame(ID3D11DeviceContext* context, ID3D11Texture2D* destination,
                          ID3D11RenderTargetView* destinationView,
                          int maxWidth, int maxHeight, SIZE& contentSize, bool& copied) {
        copied = false;
        try {
            auto frame = framePool_.TryGetNextFrame();
            if (!frame) return S_OK;
            const auto size = frame.ContentSize();
            if (size.Width < 1 || size.Height < 1 ||
                size.Width > maxWidth || size.Height > maxHeight) return E_BOUNDS;

            auto surface = frame.Surface();
            Microsoft::WRL::ComPtr<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
            HRESULT hr = reinterpret_cast<IInspectable*>(winrt::get_abi(surface))->QueryInterface(
                IID_PPV_ARGS(&access));
            if (FAILED(hr)) return hr;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> source;
            hr = access->GetInterface(IID_PPV_ARGS(&source));
            if (FAILED(hr)) return hr;
            D3D11_TEXTURE2D_DESC sourceDescription{};
            source->GetDesc(&sourceDescription);
            if (size.Width > static_cast<int>(sourceDescription.Width) ||
                size.Height > static_cast<int>(sourceDescription.Height) ||
                sourceDescription.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
                return MF_E_INVALIDMEDIATYPE;

            const FLOAT black[4]{0, 0, 0, 1};
            context->ClearRenderTargetView(destinationView, black);
            D3D11_BOX sourceBox{0, 0, 0,
                static_cast<UINT>(size.Width), static_cast<UINT>(size.Height), 1};
            context->CopySubresourceRegion(destination, 0, 0, 0, 0, source.Get(), 0, &sourceBox);
            contentSize = {size.Width, size.Height};
            copied = true;
            frame.Close();
            if (size.Width != poolSize_.Width || size.Height != poolSize_.Height) {
                poolSize_ = size;
                framePool_.Recreate(
                    winrtDevice_,
                    winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                    2,
                    poolSize_);
            }
            return S_OK;
        } catch (const winrt::hresult_error& exception) {
            return exception.code();
        }
    }

private:
    HWND window_ = nullptr;
    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice winrtDevice_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureItem item_{nullptr};
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool framePool_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureSession session_{nullptr};
    winrt::Windows::Graphics::SizeInt32 poolSize_{};
};
#endif

ClipRecorder::~ClipRecorder() {
    stop();
}

bool ClipRecorder::start(const std::string& outputPath, int fps, int outputHeight, bool includeCursor,
                         const std::string& enhancement, const std::string& captureMode,
                         const std::string& game, bool autoClipOnKill,
                         bool compatibilityMode, bool debugFrameDump,
                         const std::string& audioCapture) {
    if (recording_.load() || starting_.exchange(true)) return false;
    const auto failStart = [this](const std::string& error) {
        setError(error);
        starting_ = false;
        return false;
    };
    if (worker_.joinable()) worker_.join();
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        outputPath_ = outputPath;
        error_.clear();
        fps_ = fps;
        outputHeight_ = outputHeight;
        includeCursor_ = includeCursor;
        enhancement_ = enhancement;
        captureMode_ = captureMode;
        game_ = game;
        autoClipOnKill_ = autoClipOnKill;
        compatibilityMode_ = compatibilityMode;
        debugFrameDump_ = debugFrameDump;
        audioCapture_ = audioCapture == "system-microphone" ? audioCapture : "system";
        autoClipError_.clear();
    }
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(outputPath).parent_path(), ec);
    if (ec) {
        return failStart("The replay buffer folder could not be created: " + ec.message());
    }
    std::filesystem::remove(outputPath, ec);
    if (ec) {
        return failStart("The previous replay buffer could not be replaced: " + ec.message());
    }
    frames_ = 0;
    compatibilityModeActive_ = false;
    stopRequested_ = false;
    writerFinalized_ = false;
    gameDetected_ = false;
    startedAtMs_ = 0;
#ifdef _WIN32
    try {
        const auto widePath = std::filesystem::path(outputPath).wstring();
        worker_ = std::thread([this, widePath, fps, outputHeight, includeCursor,
                               enhancement, captureMode, game, compatibilityMode,
                               debugFrameDump, audioCapture = audioCapture_] {
            try {
                recordLoop(widePath, fps, outputHeight, includeCursor, enhancement,
                           captureMode, game, compatibilityMode, debugFrameDump, audioCapture);
            } catch (const std::exception& error) {
                setError(std::string("Recorder stopped unexpectedly: ") + error.what());
                recording_ = false;
                starting_ = false;
            } catch (...) {
                setError("Recorder stopped unexpectedly because of an unknown error.");
                recording_ = false;
                starting_ = false;
            }
        });
    } catch (const std::exception& error) {
        return failStart(std::string("The recorder worker could not start: ") + error.what());
    }
    return true;
#else
    return failStart("Native recording is only available on Windows.");
#endif
}

bool ClipRecorder::saveReplay(const std::string& destinationPath, int seconds,
                              const std::function<void(int)>& progress) {
#ifdef _WIN32
    if (!recording_.load()) return false;
    const auto reportProgress = [&progress](int value) { if (progress) progress(value); };
    reportProgress(2);
    const std::string sourcePath = outputPath_;
    const std::filesystem::path sourceFilePath(sourcePath);
    const auto temporarySuffix = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string temporaryPath =
        (sourceFilePath.parent_path() / ("replay-export-" + temporarySuffix + ".mp4")).string();
    const int restartFps = fps_;
    const int restartHeight = outputHeight_;
    const bool restartCursor = includeCursor_;
    const std::string restartEnhancement = enhancement_;
    const std::string restartCaptureMode = captureMode_;
    const std::string restartGame = game_;
    const bool restartAutoClipOnKill = autoClipOnKill_.load();
    const bool restartCompatibilityMode = compatibilityMode_;
    const bool restartDebugFrameDump = debugFrameDump_;
    const std::string restartAudioCapture = audioCapture_;
    const bool compatibilityExportMode = compatibilityModeActive_.load();
    std::error_code sourceBeforeStopError;
    const bool sourceExistedBeforeStop = std::filesystem::is_regular_file(
        sourceFilePath, sourceBeforeStopError);
    std::uintmax_t sourceSizeBeforeStop = 0;
    if (sourceExistedBeforeStop)
        sourceSizeBeforeStop = std::filesystem::file_size(sourceFilePath, sourceBeforeStopError);
    stop();
    reportProgress(10);

    using Microsoft::WRL::ComPtr;
    bool saved = false;
    const bool sourceFinalized = writerFinalized_.load();
    if (!sourceFinalized) setError("The replay buffer did not finalize successfully.");
    std::error_code sourceCheckError;
    const bool sourceExists = std::filesystem::is_regular_file(sourceFilePath, sourceCheckError);
    std::uintmax_t sourceSize = 0;
    if (sourceExists) {
        sourceSize = std::filesystem::file_size(sourceFilePath, sourceCheckError);
    }
    if (sourceCheckError) {
        setError("The finalized replay buffer could not be inspected: " + sourceCheckError.message());
    } else if (!sourceExists) {
        setError("The finalized replay buffer is missing before export.");
    }
    HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HRESULT mfStarted = SUCCEEDED(initialized) ? MFStartup(MF_VERSION) : initialized;
    if (sourceFinalized && FAILED(mfStarted))
        setError(recorderHresult("Media Foundation startup", mfStarted));
    if (sourceFinalized && sourceExists && !sourceCheckError && SUCCEEDED(mfStarted)) {
        ComPtr<IMFSourceReader> reader;
        ComPtr<IMFSinkWriter> writer;
        bool readerFinished = false;
        const char* exportStage = "Open replay buffer";
        ComPtr<IMFAttributes> readerAttributes;
        HRESULT hr = MFCreateAttributes(&readerAttributes, 1);
        if (SUCCEEDED(hr))
            hr = readerAttributes->SetUINT32(
                MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, compatibilityExportMode ? FALSE : TRUE);
        if (SUCCEEDED(hr))
            hr = MFCreateSourceReaderFromURL(
                std::filesystem::path(sourcePath).wstring().c_str(),
                readerAttributes.Get(), &reader);
        DWORD videoSourceStream = MF_SOURCE_READER_FIRST_VIDEO_STREAM;
        DWORD audioSourceStream = MF_SOURCE_READER_FIRST_AUDIO_STREAM;
        bool hasVideoStream = false;
        bool hasAudioStream = false;
        for (DWORD sourceStream = 0; SUCCEEDED(hr); ++sourceStream) {
            ComPtr<IMFMediaType> nativeType;
            const HRESULT nativeTypeResult =
                reader->GetNativeMediaType(sourceStream, 0, &nativeType);
            if (nativeTypeResult == MF_E_INVALIDSTREAMNUMBER) break;
            if (FAILED(nativeTypeResult)) {
                hr = nativeTypeResult;
                break;
            }
            GUID majorType{};
            if (FAILED(nativeType->GetGUID(MF_MT_MAJOR_TYPE, &majorType))) continue;
            if (majorType == MFMediaType_Video && !hasVideoStream) {
                videoSourceStream = sourceStream;
                hasVideoStream = true;
            } else if (majorType == MFMediaType_Audio && !hasAudioStream) {
                audioSourceStream = sourceStream;
                hasAudioStream = true;
            }
            if (sourceStream == MAXDWORD) hr = MF_E_INVALID_FILE_FORMAT;
        }
        if (SUCCEEDED(hr) && !hasVideoStream) hr = MF_E_INVALID_FILE_FORMAT;
        if (SUCCEEDED(hr)) hr = reader->SetStreamSelection(videoSourceStream, TRUE);
        if (SUCCEEDED(hr) && hasAudioStream)
            hr = reader->SetStreamSelection(audioSourceStream, TRUE);
        PROPVARIANT durationValue;
        PropVariantInit(&durationValue);
        LONGLONG duration = 0;
        if (SUCCEEDED(hr)) {
            exportStage = "Read replay duration";
            hr = reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &durationValue);
            if (SUCCEEDED(hr) && durationValue.vt == VT_UI8)
                duration = static_cast<LONGLONG>(durationValue.uhVal.QuadPart);
            if (SUCCEEDED(hr) && duration <= 0) hr = MF_E_INVALID_FILE_FORMAT;
        }
        PropVariantClear(&durationValue);
        ComPtr<IMFMediaType> sourceType;
        if (SUCCEEDED(hr)) {
            exportStage = "Read replay video format";
            hr = reader->GetNativeMediaType(
                videoSourceStream, 0, &sourceType);
        }
        UINT32 width = 0;
        UINT32 height = 0;
        UINT32 frameRateNumerator = 0;
        UINT32 frameRateDenominator = 0;
        if (SUCCEEDED(hr)) hr = MFGetAttributeSize(sourceType.Get(), MF_MT_FRAME_SIZE, &width, &height);
        if (SUCCEEDED(hr)) hr = MFGetAttributeRatio(
            sourceType.Get(), MF_MT_FRAME_RATE, &frameRateNumerator, &frameRateDenominator);
        if (SUCCEEDED(hr) && (width == 0 || height == 0 ||
                              frameRateNumerator == 0 || frameRateDenominator == 0)) {
            hr = MF_E_INVALIDMEDIATYPE;
        }

        int bitrate = 4000000;
        if (SUCCEEDED(hr)) {
            const double estimatedBitrate = static_cast<double>(width) * height *
                (static_cast<double>(frameRateNumerator) / frameRateDenominator) * 0.16;
            bitrate = static_cast<int>(std::clamp(estimatedBitrate, 4000000.0, 80000000.0));
        }
        ComPtr<IMFMediaType> inputType;
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(&inputType);
        if (SUCCEEDED(hr)) hr = inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(hr)) hr = inputType->SetGUID(MF_MT_SUBTYPE,
            compatibilityExportMode ? MFVideoFormat_RGB32 : MFVideoFormat_NV12);
        if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        if (SUCCEEDED(hr)) hr = MFSetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, width, height);
        if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(
            inputType.Get(), MF_MT_FRAME_RATE, frameRateNumerator, frameRateDenominator);
        if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(inputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (SUCCEEDED(hr) && compatibilityExportMode)
            hr = inputType->SetUINT32(MF_MT_DEFAULT_STRIDE, width * 4);
        if (SUCCEEDED(hr)) {
            exportStage = "Configure replay decoder";
            hr = reader->SetCurrentMediaType(
                videoSourceStream, nullptr, inputType.Get());
        }

        UINT32 audioChannels = 2;
        UINT32 audioSampleRate = 48000;
        ComPtr<IMFMediaType> inputAudioType;
        ComPtr<IMFMediaType> outputAudioType;
        if (SUCCEEDED(hr) && hasAudioStream) {
            ComPtr<IMFMediaType> nativeAudioType;
            exportStage = "Read replay audio format";
            hr = reader->GetNativeMediaType(audioSourceStream, 0, &nativeAudioType);
            if (SUCCEEDED(hr))
                hr = nativeAudioType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &audioChannels);
            if (SUCCEEDED(hr))
                hr = nativeAudioType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &audioSampleRate);
            if (SUCCEEDED(hr) && (audioChannels == 0 || audioChannels > 8 ||
                                  audioSampleRate < 8000 || audioSampleRate > 192000))
                hr = MF_E_INVALIDMEDIATYPE;
            if (SUCCEEDED(hr)) hr = MFCreateMediaType(&inputAudioType);
            if (SUCCEEDED(hr))
                hr = inputAudioType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            if (SUCCEEDED(hr))
                hr = inputAudioType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            if (SUCCEEDED(hr))
                hr = inputAudioType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, audioChannels);
            if (SUCCEEDED(hr))
                hr = inputAudioType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audioSampleRate);
            if (SUCCEEDED(hr))
                hr = inputAudioType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            if (SUCCEEDED(hr))
                hr = inputAudioType->SetUINT32(
                    MF_MT_AUDIO_BLOCK_ALIGNMENT, audioChannels * sizeof(std::int16_t));
            if (SUCCEEDED(hr))
                hr = inputAudioType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                    audioSampleRate * audioChannels * sizeof(std::int16_t));
            if (SUCCEEDED(hr))
                hr = inputAudioType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
            if (SUCCEEDED(hr)) {
                exportStage = "Configure replay audio decoder";
                hr = reader->SetCurrentMediaType(audioSourceStream, nullptr, inputAudioType.Get());
            }
        }

        ComPtr<IMFMediaType> outputType;
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(&outputType);
        if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(bitrate));
        if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        if (SUCCEEDED(hr)) hr = MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, width, height);
        if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(
            outputType.Get(), MF_MT_FRAME_RATE, frameRateNumerator, frameRateDenominator);
        if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(outputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (SUCCEEDED(hr)) {
            exportStage = "Create replay encoder";
            ComPtr<IMFAttributes> writerAttributes;
            hr = MFCreateAttributes(&writerAttributes, 2);
            if (SUCCEEDED(hr))
                hr = writerAttributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,
                    compatibilityExportMode ? FALSE : TRUE);
            if (SUCCEEDED(hr))
                hr = writerAttributes->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
            if (SUCCEEDED(hr))
                hr = MFCreateSinkWriterFromURL(
                    std::filesystem::path(temporaryPath).wstring().c_str(),
                    nullptr, writerAttributes.Get(), &writer);
        }
        DWORD outputStream = 0;
        DWORD outputAudioStream = 0;
        if (SUCCEEDED(hr)) {
            exportStage = "Configure replay encoder";
            hr = writer->AddStream(outputType.Get(), &outputStream);
        }
        if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(outputStream, inputType.Get(), nullptr);
        if (SUCCEEDED(hr) && hasAudioStream) {
            hr = MFCreateMediaType(&outputAudioType);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, audioChannels);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audioSampleRate);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                    audioChannels * 10000);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
            if (SUCCEEDED(hr))
                hr = outputAudioType->SetUINT32(
                    MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
            if (SUCCEEDED(hr)) {
                exportStage = "Configure replay audio encoder";
                hr = writer->AddStream(outputAudioType.Get(), &outputAudioStream);
            }
            if (SUCCEEDED(hr))
                hr = writer->SetInputMediaType(
                    outputAudioStream, inputAudioType.Get(), nullptr);
        }
        if (SUCCEEDED(hr)) {
            exportStage = "Start replay encoding";
            hr = writer->BeginWriting();
        }

        const LONGLONG startAt = (duration > static_cast<LONGLONG>(seconds) * 10000000LL)
            ? duration - static_cast<LONGLONG>(seconds) * 10000000LL : 0;
        const LONGLONG clipDuration = duration - startAt;
        const LONGLONG videoFrameDuration = (std::max<LONGLONG>)(
            1, 10000000LL * frameRateDenominator / frameRateNumerator);
        PROPVARIANT position;
        PropVariantInit(&position);
        position.vt = VT_I8;
        position.hVal.QuadPart = startAt;
        if (SUCCEEDED(hr)) {
            exportStage = "Seek replay buffer";
            hr = reader->SetCurrentPosition(GUID_NULL, position);
        }
        PropVariantClear(&position);

        LONGLONG firstTimestamp = -1;
        LONGLONG pendingVideoTime = 0;
        bool pendingVideoBeforeStart = false;
        bool wroteVideoSample = false;
        ComPtr<IMFSample> pendingVideoSample;
        const auto writePendingVideo = [&](LONGLONG sampleDuration) {
            if (!pendingVideoSample) return S_OK;
            const LONGLONG remaining = clipDuration - pendingVideoTime;
            if (remaining <= 0) {
                pendingVideoSample.Reset();
                return S_OK;
            }
            HRESULT writeResult = pendingVideoSample->SetSampleTime(pendingVideoTime);
            if (SUCCEEDED(writeResult))
                writeResult = pendingVideoSample->SetSampleDuration(
                    (std::min)(sampleDuration, remaining));
            if (SUCCEEDED(writeResult))
                writeResult = writer->WriteSample(outputStream, pendingVideoSample.Get());
            if (SUCCEEDED(writeResult)) {
                wroteVideoSample = true;
                pendingVideoSample.Reset();
            }
            return writeResult;
        };
        bool videoFinished = false;
        bool audioFinished = !hasAudioStream;
        while (SUCCEEDED(hr) && !(videoFinished && audioFinished)) {
            exportStage = "Read replay streams";
            DWORD flags = 0;
            DWORD actualSourceStream = 0;
            LONGLONG timestamp = 0;
            ComPtr<IMFSample> sample;
            hr = reader->ReadSample(
                MF_SOURCE_READER_ANY_STREAM, 0, &actualSourceStream, &flags, &timestamp, &sample);
            if (FAILED(hr)) break;
            if (flags & MF_SOURCE_READERF_ERROR) {
                hr = MF_E_INVALID_FILE_FORMAT;
                break;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (actualSourceStream == videoSourceStream) videoFinished = true;
                if (hasAudioStream && actualSourceStream == audioSourceStream) audioFinished = true;
                continue;
            }
            if (!sample) continue;
            if (timestamp >= startAt && timestamp < duration && duration > startAt) {
                const auto percent = static_cast<int>((timestamp - startAt) * 80 / (duration - startAt));
                reportProgress(12 + std::clamp(percent, 0, 80));
            }
            if (actualSourceStream == videoSourceStream) {
                if (firstTimestamp < 0) firstTimestamp = timestamp;
                if (timestamp < startAt) {
                    // A seek may return a keyframe before the requested clip window.
                    pendingVideoSample = sample;
                    pendingVideoTime = 0;
                    pendingVideoBeforeStart = true;
                    continue;
                }
                if (timestamp >= duration) continue;

                const LONGLONG outputTime = timestamp - startAt;
                if (pendingVideoSample && !pendingVideoBeforeStart &&
                    outputTime <= pendingVideoTime) {
                    pendingVideoSample = sample;
                    continue;
                }
                if (pendingVideoSample) {
                    if (pendingVideoBeforeStart && outputTime == 0) {
                        pendingVideoSample.Reset();
                    } else {
                        exportStage = "Encode replay frame";
                        const LONGLONG pendingDuration = outputTime - pendingVideoTime;
                        hr = writePendingVideo((std::max)(videoFrameDuration, pendingDuration));
                    }
                    pendingVideoBeforeStart = false;
                }
                if (SUCCEEDED(hr)) {
                    pendingVideoSample = sample;
                    pendingVideoTime = outputTime;
                    exportStage = "Timestamp replay frame";
                }
            } else if (hasAudioStream && actualSourceStream == audioSourceStream) {
                if (timestamp < startAt || timestamp >= duration) continue;
                exportStage = "Timestamp replay audio";
                const LONGLONG outputTime = timestamp - startAt;
                hr = sample->SetSampleTime(outputTime);
                LONGLONG audioSampleDuration = 0;
                if (SUCCEEDED(hr) && SUCCEEDED(sample->GetSampleDuration(&audioSampleDuration)) &&
                    audioSampleDuration > duration - timestamp) {
                    hr = sample->SetSampleDuration(duration - timestamp);
                }
                if (SUCCEEDED(hr)) {
                    exportStage = "Encode replay audio";
                    hr = writer->WriteSample(outputAudioStream, sample.Get());
                }
            }
        }
        if (SUCCEEDED(hr) && videoFinished && pendingVideoSample) {
            exportStage = "Finalize replay frame";
            hr = writePendingVideo((std::max<LONGLONG>)(
                videoFrameDuration, clipDuration - pendingVideoTime));
        }
        readerFinished = SUCCEEDED(hr) && videoFinished && audioFinished;
        HRESULT finalizeResult = E_FAIL;
        if (writer) {
            exportStage = "Finalize replay export";
            finalizeResult = writer->Finalize();
        }
        writer.Reset();
        reader.Reset();
        const bool outputIndexComplete = y4h::clips::isCompleteMp4(temporaryPath);
        std::error_code exportSizeError;
        const auto exportSize = std::filesystem::file_size(temporaryPath, exportSizeError);
        saved = readerFinished && firstTimestamp >= 0 && wroteVideoSample && SUCCEEDED(finalizeResult) &&
            outputIndexComplete;
        std::ostringstream exportCheckLog;
        exportCheckLog << "replay export validation: readerFinished="
            << (readerFinished ? "true" : "false")
            << " firstVideoSample=" << (firstTimestamp >= 0 ? "true" : "false")
            << " finalizeResult=0x" << std::hex << std::uppercase
            << static_cast<unsigned long>(finalizeResult) << std::dec
            << " completeMp4=" << (outputIndexComplete ? "true" : "false")
            << " outputBytes=";
        if (exportSizeError) exportCheckLog << "unavailable (" << exportSizeError.message() << ")";
        else exportCheckLog << exportSize;
        appendClipRecorderLog(exportCheckLog.str());
        if (saved && restartDebugFrameDump) {
            std::string dumpError;
            const auto debugPngPath = std::filesystem::path(destinationPath).wstring() +
                L".first-decoded.png";
            if (dumpFirstDecodedFramePng(temporaryPath, debugPngPath, dumpError))
                appendClipRecorderLog("debug frame dump: first decoded export=" +
                    wideToUtf8Recorder(debugPngPath));
            else
                appendClipRecorderLog("debug frame dump failed for decoded export: " + dumpError);
        }
        if (!saved && FAILED(hr)) setError(recorderHresult(exportStage, hr));
        else if (!saved && FAILED(finalizeResult)) setError(recorderHresult("Replay finalization", finalizeResult));
        else if (!saved) {
            std::string detail = "Replay export produced an incomplete MP4 file (";
            detail += readerFinished ? "reader reached end" : "reader did not reach end";
            detail += firstTimestamp >= 0 ? ", video samples were read" : ", no video sample was read";
            detail += ", finalized=";
            detail += SUCCEEDED(finalizeResult) ? "yes" : "no";
            detail += ", valid MP4 index=";
            detail += outputIndexComplete ? "yes" : "no";
            detail += ").";
            setError(detail);
        }
        MFShutdown();
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    bool restartSafe = true;
    bool sourcePreserved = false;
    std::string recoveryFailure;
    if (saved) {
        std::error_code ec;
        std::filesystem::rename(temporaryPath, destinationPath, ec);
        saved = !ec;
        if (ec) setError("The completed replay could not be moved into the clips library: " + ec.message());
    }
    if (!saved) {
        std::error_code removeError;
        std::filesystem::remove(temporaryPath, removeError);
        if (removeError)
            recoveryFailure = "The incomplete replay export could not be removed: " + removeError.message();

        try {
            const auto preserved = y4h::clips::preserveAbandonedBuffer(
                sourceFilePath, sourceFilePath.parent_path().parent_path());
            sourcePreserved = preserved.found;
            restartSafe = true;
        } catch (const std::exception& error) {
            restartSafe = false;
            recoveryFailure = recoveryFailure.empty()
                ? error.what()
                : recoveryFailure + " " + error.what();
        }
    }
    reportProgress(96);
    std::string exportError;
    if (!saved) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        exportError = error_;
    }
    if (sourceExists)
        exportError += " Finalized replay buffer size: " + std::to_string(sourceSize) + " bytes.";
    exportError += " Replay buffer before finalization: ";
    if (sourceBeforeStopError)
        exportError += "inspection failed (" + sourceBeforeStopError.message() + ").";
    else if (sourceExistedBeforeStop)
        exportError += "present (" + std::to_string(sourceSizeBeforeStop) + " bytes).";
    else
        exportError += "missing.";
    exportError += " Replay buffer after finalization: ";
    if (sourceCheckError)
        exportError += "inspection failed (" + sourceCheckError.message() + ").";
    else if (sourceExists)
        exportError += "present.";
    else
        exportError += "missing.";
    const bool restarted = restartSafe && start(sourcePath, restartFps, restartHeight, restartCursor,
        restartEnhancement, restartCaptureMode, restartGame, restartAutoClipOnKill,
        restartCompatibilityMode, restartDebugFrameDump, restartAudioCapture);
    if (saved) reportProgress(100);
    if (!saved) {
        std::string restartError;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (restartSafe && !restarted) restartError = error_;
            error_.clear();
        }
        if (!restartSafe) {
            recoveryFailure = recoveryFailure.empty()
                ? "The original replay buffer could not be moved to Recovery and was left untouched."
                : recoveryFailure + " The original replay buffer was left untouched.";
        }
        std::lock_guard<std::mutex> lock(stateMutex_);
        error_ += "Replay export failed. ";
        if (!exportError.empty()) error_ += "Export detail: " + exportError + " ";
        if (!recoveryFailure.empty()) error_ += recoveryFailure + " ";
        if (sourcePreserved) error_ += "The source recording was preserved in Recovery. ";
        else if (restartSafe) error_ += "The source recording was unavailable for Recovery. ";
        error_ += restarted ? "The replay buffer restarted." : "The replay buffer could not restart.";
        if (!restarted && !restartError.empty())
            error_ += " Recorder restart detail: " + restartError;
    } else if (!restarted) {
        setError("The replay was saved, but the replay buffer could not restart.");
    }
    return saved;
#else
    (void)destinationPath; (void)seconds;
    return false;
#endif
}

bool ClipRecorder::stop() {
    stopRequested_ = true;
    if (worker_.joinable()) worker_.join();
    starting_ = false;
    return !outputPath_.empty();
}

void ClipRecorder::setError(const std::string& error) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (error_.empty()) error_ = error;
}

std::string ClipRecorder::statusJson() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    const auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    const auto elapsed = recording_.load() ? (now - startedAtMs_.load()) : 0;
    std::error_code sizeError;
    const auto bufferBytes = outputPath_.empty() ? 0 : std::filesystem::file_size(outputPath_, sizeError);
    std::uint64_t availableDiskBytes = 0;
    bool diskSpaceAvailable = false;
#ifdef _WIN32
    ULARGE_INTEGER availableDisk{};
    diskSpaceAvailable = !outputPath_.empty() &&
        GetDiskFreeSpaceExW(std::filesystem::path(outputPath_).c_str(),
            &availableDisk, nullptr, nullptr);
    if (diskSpaceAvailable) availableDiskBytes = availableDisk.QuadPart;
#endif
    std::ostringstream out;
    out << "{\"success\":true,\"recording\":" << (recording_.load() ? "true" : "false")
        << ",\"starting\":" << (starting_.load() ? "true" : "false")
        << ",\"frames\":" << frames_.load()
        << ",\"gameDetected\":" << (gameDetected_.load() ? "true" : "false")
        << ",\"compatibilityMode\":" << (compatibilityModeActive_.load() ? "true" : "false")
        << ",\"autoClipOnKill\":" << (autoClipOnKill_.load() ? "true" : "false")
        << ",\"autoClipEvents\":" << autoClipEventCount_.load()
        << ",\"autoClipError\":\"" << jsonEscapeRecorder(autoClipError_) << "\""
        << ",\"fps\":" << fps_
        << ",\"bitrate\":" << bitrate_
        << ",\"width\":" << outputWidth_
        << ",\"height\":" << outputHeight_
        << ",\"elapsedMs\":" << elapsed
        << ",\"bufferBytes\":" << (sizeError ? 0 : bufferBytes)
        << ",\"diskSpaceAvailable\":" << (diskSpaceAvailable ? "true" : "false")
        << ",\"availableDiskBytes\":" << availableDiskBytes
        << ",\"path\":\"" << jsonEscapeRecorder(outputPath_) << "\""
        << ",\"error\":\"" << jsonEscapeRecorder(error_) << "\"}";
    return out.str();
}

#ifdef _WIN32
void ClipRecorder::recordLoop(std::wstring outputPath, int fps, int requestedHeight, bool includeCursor,
                              std::string enhancement, std::string captureMode, std::string game,
                              bool requestedCompatibilityMode, bool debugFrameDump,
                              std::string audioCapture) {
    using Microsoft::WRL::ComPtr;
    HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT hr = MFStartup(MF_VERSION);
    const bool mediaFoundationStarted = SUCCEEDED(hr);
    ComPtr<IMFSinkWriter> writer;
    bool writerStarted = false;
    DWORD streamIndex = 0;
    DWORD audioStreamIndex = 0;
    bool audioStreamAdded = false;
    ClipAudioCapture audioWriter;
    try {
      do {
        if (FAILED(hr)) { setError("Windows Media Foundation could not start."); break; }

        ComPtr<IDXGIFactory1> factory;
        ComPtr<IDXGIAdapter1> primaryAdapter;
        ComPtr<IDXGIOutput> primaryOutput;
        hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        for (UINT adapterIndex = 0; SUCCEEDED(hr); ++adapterIndex) {
            ComPtr<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(adapterIndex, &adapter) == DXGI_ERROR_NOT_FOUND) break;
            for (UINT outputIndex = 0;; ++outputIndex) {
                ComPtr<IDXGIOutput> output;
                if (adapter->EnumOutputs(outputIndex, &output) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_OUTPUT_DESC description{};
                if (SUCCEEDED(output->GetDesc(&description)) && description.AttachedToDesktop &&
                    description.DesktopCoordinates.left == 0 && description.DesktopCoordinates.top == 0) {
                    primaryAdapter = adapter;
                    primaryOutput = output;
                    break;
                }
            }
            if (primaryOutput) break;
        }
        if (!primaryAdapter || !primaryOutput) { setError("Screen 1 could not be found by the GPU."); break; }

        DXGI_ADAPTER_DESC1 adapterDescription{};
        hr = primaryAdapter->GetDesc1(&adapterDescription);
        if (FAILED(hr)) { setError("The capture GPU could not be identified."); break; }
        LARGE_INTEGER driverVersion{};
        const HRESULT driverVersionResult =
            primaryAdapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driverVersion);
        const bool compatibilityActive =
            requestedCompatibilityMode || adapterDescription.VendorId == 0x1002;
        compatibilityModeActive_ = compatibilityActive;
        std::ostringstream gpuLog;
        gpuLog << "recording start: gpuVendor=0x" << std::hex << std::uppercase
               << adapterDescription.VendorId << std::dec
               << " gpuModel=\"" << wideToUtf8Recorder(adapterDescription.Description) << "\""
               << " driverVersion=";
        if (SUCCEEDED(driverVersionResult))
            gpuLog << static_cast<unsigned long long>(driverVersion.QuadPart);
        else
            gpuLog << "unavailable";
        gpuLog << " amdCompatibility=" << (compatibilityActive ? "true" : "false")
               << " requestedCompatibility=" << (requestedCompatibilityMode ? "true" : "false");
        appendClipRecorderLog(gpuLog.str());

        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        D3D_FEATURE_LEVEL featureLevel{};
        hr = D3D11CreateDevice(primaryAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &device, &featureLevel, &context);
        if (FAILED(hr)) { setError("The D3D11 capture device could not be created."); break; }
        ComPtr<ID3D10Multithread> multithread;
        hr = device.As(&multithread);
        if (SUCCEEDED(hr)) multithread->SetMultithreadProtected(TRUE);
        if (FAILED(hr)) { setError("The GPU device does not support protected multithread access."); break; }

        ComPtr<IDXGIOutput1> output1;
        hr = primaryOutput.As(&output1);
        ComPtr<IDXGIOutputDuplication> duplication;
        if (SUCCEEDED(hr) && captureMode != "game")
            hr = output1->DuplicateOutput(device.Get(), &duplication);
        if (FAILED(hr) || (captureMode != "game" && !duplication)) {
            setError(captureMode == "game"
                ? "The GPU output could not be initialized for isolated game capture."
                : "GPU desktop capture is unavailable. Close other screen recorders and try again.");
            break;
        }
        DXGI_OUTDUPL_DESC duplicationDescription{};
        DXGI_OUTPUT_DESC outputDescription{};
        hr = primaryOutput->GetDesc(&outputDescription);
        if (FAILED(hr)) { setError("Screen 1 could not be queried."); break; }
        if (duplication) duplication->GetDesc(&duplicationDescription);
        const DXGI_FORMAT captureFormat = captureMode == "game"
            ? DXGI_FORMAT_B8G8R8A8_UNORM : duplicationDescription.ModeDesc.Format;
        const int outputSourceWidth = captureMode == "game"
            ? outputDescription.DesktopCoordinates.right - outputDescription.DesktopCoordinates.left
            : static_cast<int>(duplicationDescription.ModeDesc.Width);
        const int outputSourceHeight = captureMode == "game"
            ? outputDescription.DesktopCoordinates.bottom - outputDescription.DesktopCoordinates.top
            : static_cast<int>(duplicationDescription.ModeDesc.Height);
        int captureWidth = outputSourceWidth;
        int captureHeight = outputSourceHeight;
        if (captureMode == "game") {
            for (UINT adapterIndex = 0;; ++adapterIndex) {
                ComPtr<IDXGIAdapter1> adapter;
                if (factory->EnumAdapters1(adapterIndex, &adapter) == DXGI_ERROR_NOT_FOUND) break;
                for (UINT outputIndex = 0;; ++outputIndex) {
                    ComPtr<IDXGIOutput> output;
                    if (adapter->EnumOutputs(outputIndex, &output) == DXGI_ERROR_NOT_FOUND) break;
                    DXGI_OUTPUT_DESC description{};
                    if (SUCCEEDED(output->GetDesc(&description)) && description.AttachedToDesktop) {
                        captureWidth = (std::max)(captureWidth,
                            static_cast<int>(description.DesktopCoordinates.right - description.DesktopCoordinates.left));
                        captureHeight = (std::max)(captureHeight,
                            static_cast<int>(description.DesktopCoordinates.bottom - description.DesktopCoordinates.top));
                    }
                }
                captureWidth += 128;
                captureHeight += 128;
            }
        }
        captureWidth &= ~1;
        captureHeight &= ~1;
        if (captureWidth < 2 || captureHeight < 2) { setError("No screen was found."); break; }
        RECT captureRect{0, 0, captureWidth, captureHeight};
        const int sourceWidth = captureMode == "game" ? outputSourceWidth
            : static_cast<int>(captureRect.right - captureRect.left);
        const int sourceHeight = captureMode == "game" ? outputSourceHeight
            : static_cast<int>(captureRect.bottom - captureRect.top);
        const int height = (requestedHeight > 0 ? (std::min)(requestedHeight, sourceHeight) : sourceHeight) & ~1;
        const int width = (static_cast<int>(std::llround(
            static_cast<double>(sourceWidth) * height / sourceHeight)) & ~1);
        const int bitrate = std::clamp(static_cast<int>(
            static_cast<double>(width) * height * fps * 0.16), 4000000, 80000000);
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            outputWidth_ = width;
            outputHeight_ = height;
            bitrate_ = bitrate;
        }

        ComPtr<ID3D11VideoDevice> videoDevice;
        ComPtr<ID3D11VideoContext> videoContext;
        hr = device.As(&videoDevice);
        if (SUCCEEDED(hr)) hr = context.As(&videoContext);
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC processorDescription{};
        processorDescription.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        processorDescription.InputFrameRate.Numerator = fps;
        processorDescription.InputFrameRate.Denominator = 1;
        processorDescription.InputWidth = captureWidth;
        processorDescription.InputHeight = captureHeight;
        processorDescription.OutputFrameRate.Numerator = fps;
        processorDescription.OutputFrameRate.Denominator = 1;
        processorDescription.OutputWidth = width;
        processorDescription.OutputHeight = height;
        processorDescription.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        const DXGI_FORMAT encoderInputSurfaceFormat = compatibilityActive
            ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_NV12;
        ComPtr<ID3D11VideoProcessorEnumerator> processorEnumerator;
        if (SUCCEEDED(hr)) hr = videoDevice->CreateVideoProcessorEnumerator(
            &processorDescription, &processorEnumerator);
        UINT inputFormatFlags = 0, outputFormatFlags = 0;
        if (SUCCEEDED(hr)) hr = processorEnumerator->CheckVideoProcessorFormat(
            captureFormat, &inputFormatFlags);
        if (SUCCEEDED(hr) && !(inputFormatFlags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT))
            hr = MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(hr)) hr = processorEnumerator->CheckVideoProcessorFormat(
            encoderInputSurfaceFormat, &outputFormatFlags);
        if (SUCCEEDED(hr) && !(outputFormatFlags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT))
            hr = MF_E_INVALIDMEDIATYPE;
        ComPtr<ID3D11VideoProcessor> videoProcessor;
        if (SUCCEEDED(hr)) hr = videoDevice->CreateVideoProcessor(
            processorEnumerator.Get(), 0, &videoProcessor);
        if (FAILED(hr)) {
            setError(compatibilityActive
                ? "The GPU cannot prepare compatibility-mode BGRA frames."
                : "The GPU cannot convert captured frames to NV12.");
            break;
        }

        constexpr size_t surfaceCount = 4;
        std::array<ComPtr<ID3D11Texture2D>, surfaceCount> encoderInputTextures;
        std::array<ComPtr<ID3D11VideoProcessorOutputView>, surfaceCount> encoderInputViews;
        D3D11_TEXTURE2D_DESC encoderInputDescription{};
        encoderInputDescription.Width = width;
        encoderInputDescription.Height = height;
        encoderInputDescription.MipLevels = 1;
        encoderInputDescription.ArraySize = 1;
        encoderInputDescription.Format = encoderInputSurfaceFormat;
        encoderInputDescription.SampleDesc.Count = 1;
        encoderInputDescription.Usage = D3D11_USAGE_DEFAULT;
        encoderInputDescription.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputViewDescription{};
        outputViewDescription.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        for (size_t index = 0; index < surfaceCount && SUCCEEDED(hr); ++index) {
            hr = device->CreateTexture2D(
                &encoderInputDescription, nullptr, &encoderInputTextures[index]);
            if (SUCCEEDED(hr)) hr = videoDevice->CreateVideoProcessorOutputView(
                encoderInputTextures[index].Get(), processorEnumerator.Get(),
                &outputViewDescription, &encoderInputViews[index]);
        }
        if (FAILED(hr)) {
            setError(compatibilityActive
                ? "The GPU could not allocate compatibility-mode BGRA surfaces."
                : "The GPU could not allocate NV12 replay surfaces.");
            break;
        }

        ComPtr<ID3D11Texture2D> compatibilityStaging;
        ComPtr<ID3D11Texture2D> nv12LayoutStaging;
        if (compatibilityActive) {
            D3D11_TEXTURE2D_DESC stagingDescription = encoderInputDescription;
            stagingDescription.Usage = D3D11_USAGE_STAGING;
            stagingDescription.BindFlags = 0;
            stagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            stagingDescription.MiscFlags = 0;
            hr = device->CreateTexture2D(&stagingDescription, nullptr, &compatibilityStaging);
        } else {
            D3D11_TEXTURE2D_DESC stagingDescription = encoderInputDescription;
            stagingDescription.Usage = D3D11_USAGE_STAGING;
            stagingDescription.BindFlags = 0;
            stagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            stagingDescription.MiscFlags = 0;
            hr = device->CreateTexture2D(&stagingDescription, nullptr, &nv12LayoutStaging);
        }
        if (FAILED(hr)) {
            if (compatibilityActive) {
                setError("The CPU-readable compatibility frame could not be allocated.");
                break;
            }
            appendClipRecorderLog(
                "NV12 diagnostic staging is unavailable; recording continues with driver-managed surface layout");
            hr = S_OK;
        }

        D3D11_TEXTURE2D_DESC cursorFrameDescription{};
        cursorFrameDescription.Width = captureWidth;
        cursorFrameDescription.Height = captureHeight;
        cursorFrameDescription.MipLevels = 1;
        cursorFrameDescription.ArraySize = 1;
        cursorFrameDescription.Format = captureFormat;
        cursorFrameDescription.SampleDesc.Count = 1;
        cursorFrameDescription.Usage = D3D11_USAGE_DEFAULT;
        cursorFrameDescription.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        cursorFrameDescription.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
        ComPtr<ID3D11Texture2D> cursorFrameTexture;
        hr = device->CreateTexture2D(&cursorFrameDescription, nullptr, &cursorFrameTexture);
        ComPtr<ID3D11RenderTargetView> initialFrameView;
        if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(
            cursorFrameTexture.Get(), nullptr, &initialFrameView);
        if (FAILED(hr)) {
            setError("The GPU could not allocate the cursor composition surface.");
            break;
        }
        ComPtr<ID3D11Texture2D> ocrStagingTexture;
        std::mutex ocrMutex;
        std::condition_variable ocrReady;
        std::vector<std::uint8_t> pendingOcrFrame;
        int pendingOcrWidth = 0;
        int pendingOcrHeight = 0;
        bool ocrStopping = false;
        std::thread ocrWorker;
        struct OcrWorkerCleanup {
            std::mutex& mutex;
            std::condition_variable& ready;
            bool& stopping;
            std::thread& worker;
            ~OcrWorkerCleanup() {
                if (!worker.joinable()) return;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    stopping = true;
                }
                ready.notify_one();
                worker.join();
            }
        } ocrWorkerCleanup{ocrMutex, ocrReady, ocrStopping, ocrWorker};
        const auto setOcrError = [this](const std::string& message) {
            std::lock_guard<std::mutex> lock(stateMutex_);
            autoClipError_ = message;
        };
        {
            if (captureFormat != DXGI_FORMAT_B8G8R8A8_UNORM &&
                captureFormat != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
                setOcrError("Automatic kill clips need an 8-bit BGRA capture format.");
            } else {
                D3D11_TEXTURE2D_DESC stagingDescription = cursorFrameDescription;
                stagingDescription.Width = static_cast<UINT>((std::max)(
                    2, (static_cast<int>(captureWidth * 0.96) & ~1)));
                stagingDescription.Height = static_cast<UINT>((std::max)(
                    2, (static_cast<int>(captureHeight * 0.55) & ~1)));
                stagingDescription.Usage = D3D11_USAGE_STAGING;
                stagingDescription.BindFlags = 0;
                stagingDescription.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                stagingDescription.MiscFlags = 0;
                hr = device->CreateTexture2D(&stagingDescription, nullptr, &ocrStagingTexture);
                if (FAILED(hr)) {
                    setOcrError("The GPU could not prepare local kill-message detection.");
                } else {
                    ocrWorker = std::thread([this, &ocrMutex, &ocrReady, &pendingOcrFrame,
                                             &pendingOcrWidth, &pendingOcrHeight, &ocrStopping,
                                             &setOcrError] {
                        const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                        if (FAILED(comResult)) {
                            setOcrError("Windows OCR could not be initialized.");
                            return;
                        }
                        try {
                            const auto availableLanguages =
                                winrt::Windows::Media::Ocr::OcrEngine::AvailableRecognizerLanguages();
                            winrt::Windows::Media::Ocr::OcrEngine engine{nullptr};
                            for (const auto& language : availableLanguages) {
                                if (language.LanguageTag() == L"en-US") {
                                    engine = winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(language);
                                    break;
                                }
                            }
                            if (!engine) {
                                setOcrError("Install the English (United States) Windows OCR language pack to use kill auto-clips.");
                            } else {
                                setOcrError("");
                                long long lastMessageSeenMs = autoClipLastEventMs_.load();
                                constexpr long long rearmAfterMs = 5000;
                                constexpr long long duplicateCooldownMs = 10000;
                                while (true) {
                                    std::vector<std::uint8_t> pixels;
                                    int frameWidth = 0;
                                    int frameHeight = 0;
                                    {
                                        std::unique_lock<std::mutex> lock(ocrMutex);
                                        ocrReady.wait(lock, [&] { return ocrStopping || !pendingOcrFrame.empty(); });
                                        if (ocrStopping && pendingOcrFrame.empty()) break;
                                        pixels = std::move(pendingOcrFrame);
                                        pendingOcrFrame.clear();
                                        frameWidth = pendingOcrWidth;
                                        frameHeight = pendingOcrHeight;
                                    }
                                    winrt::Windows::Storage::Streams::DataWriter dataWriter;
                                    dataWriter.WriteBytes({pixels.data(), pixels.data() + pixels.size()});
                                    const auto bitmap = winrt::Windows::Graphics::Imaging::SoftwareBitmap::CreateCopyFromBuffer(
                                        dataWriter.DetachBuffer(),
                                        winrt::Windows::Graphics::Imaging::BitmapPixelFormat::Bgra8,
                                        frameWidth,
                                        frameHeight,
                                        winrt::Windows::Graphics::Imaging::BitmapAlphaMode::Ignore);
                                    const auto result = engine.RecognizeAsync(bitmap).get();
                                    const bool messageDetected =
                                        isBloxFruitsKillMessage(std::wstring(result.Text().c_str()));
                                    const auto nowMs = duration_cast<milliseconds>(
                                        steady_clock::now().time_since_epoch()).count();
                                    if (messageDetected) {
                                        lastMessageSeenMs = nowMs;
                                        bool expected = false;
                                        if (autoClipMessageLatched_.compare_exchange_strong(expected, true) &&
                                            nowMs - autoClipLastEventMs_.load() >= duplicateCooldownMs) {
                                            autoClipLastEventMs_ = nowMs;
                                            autoClipEventCount_.fetch_add(1);
                                        }
                                    } else if (autoClipMessageLatched_.load() &&
                                               nowMs - lastMessageSeenMs >= rearmAfterMs) {
                                        autoClipMessageLatched_ = false;
                                    }
                                }
                            }
                        } catch (const winrt::hresult_error& error) {
                            setOcrError(recorderHresult("Windows OCR", error.code()));
                        } catch (const std::exception& error) {
                            setOcrError(std::string("Windows OCR failed: ") + error.what());
                        }
                        CoUninitialize();
                    });
                }
            }
        }
        const FLOAT black[4]{0, 0, 0, 1};
        context->ClearRenderTargetView(initialFrameView.Get(), black);
        RECT sourceFrameRect{0, 0, captureWidth, captureHeight};
        RECT outputFrameRect{0, 0, width, height};
        videoContext->VideoProcessorSetOutputTargetRect(videoProcessor.Get(), TRUE, &outputFrameRect);
        videoContext->VideoProcessorSetStreamSourceRect(videoProcessor.Get(), 0, TRUE, &sourceFrameRect);
        videoContext->VideoProcessorSetStreamDestRect(videoProcessor.Get(), 0, TRUE, &outputFrameRect);
        videoContext->VideoProcessorSetStreamFrameFormat(
            videoProcessor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        videoContext->VideoProcessorSetStreamAutoProcessingMode(videoProcessor.Get(), 0, FALSE);
        auto enableFilter = [&](D3D11_VIDEO_PROCESSOR_FILTER filter, int strength) {
            D3D11_VIDEO_PROCESSOR_FILTER_RANGE range{};
            if (SUCCEEDED(processorEnumerator->GetVideoProcessorFilterRange(filter, &range))) {
                const int value = std::clamp(range.Default + strength, range.Minimum, range.Maximum);
                videoContext->VideoProcessorSetStreamFilter(videoProcessor.Get(), 0, filter, TRUE, value);
            }
        };
        if (enhancement == "auto" || enhancement == "clarity") {
            enableFilter(D3D11_VIDEO_PROCESSOR_FILTER_CONTRAST, 8);
            enableFilter(D3D11_VIDEO_PROCESSOR_FILTER_SATURATION, 5);
        } else if (enhancement == "vibrant") {
            enableFilter(D3D11_VIDEO_PROCESSOR_FILTER_CONTRAST, 6);
            enableFilter(D3D11_VIDEO_PROCESSOR_FILTER_SATURATION, 14);
        } else if (enhancement == "bright") {
            enableFilter(D3D11_VIDEO_PROCESSOR_FILTER_BRIGHTNESS, 10);
            enableFilter(D3D11_VIDEO_PROCESSOR_FILTER_CONTRAST, 4);
        }
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE inputColorSpace{};
        inputColorSpace.Usage = 1; // authoring/processing, not display playback
        inputColorSpace.RGB_Range = 0; // desktop duplication is full-range RGB
        inputColorSpace.YCbCr_Matrix = 1; // BT.709 for HD desktop capture
        inputColorSpace.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE outputColorSpace{};
        if (compatibilityActive) {
            outputColorSpace.Usage = 0;
            outputColorSpace.RGB_Range = 0;
        } else {
            outputColorSpace.Usage = 1;
            outputColorSpace.YCbCr_Matrix = 1;
            outputColorSpace.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        }
        videoContext->VideoProcessorSetStreamColorSpace(videoProcessor.Get(), 0, &inputColorSpace);
        videoContext->VideoProcessorSetOutputColorSpace(videoProcessor.Get(), &outputColorSpace);

        UINT managerToken = 0;
        ComPtr<IMFDXGIDeviceManager> deviceManager;
        if (!compatibilityActive) {
            hr = MFCreateDXGIDeviceManager(&managerToken, &deviceManager);
            if (SUCCEEDED(hr)) hr = deviceManager->ResetDevice(device.Get(), managerToken);
        }
        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(hr)) hr = MFCreateAttributes(&attributes, compatibilityActive ? 2 : 3);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(
            MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, compatibilityActive ? FALSE : TRUE);
        if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        if (SUCCEEDED(hr) && !compatibilityActive)
            hr = attributes->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, deviceManager.Get());
        if (SUCCEEDED(hr))
            hr = MFCreateSinkWriterFromURL(outputPath.c_str(), nullptr, attributes.Get(), &writer);
        if (FAILED(hr)) { setError("Could not create the MP4 encoder."); break; }

        ComPtr<IMFMediaType> outputType;
        MFCreateMediaType(&outputType);
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        outputType->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(bitrate));
        outputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        outputType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        outputType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        outputType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        outputType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(outputType.Get(), MF_MT_FRAME_RATE, fps, 1);
        MFSetAttributeRatio(outputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = writer->AddStream(outputType.Get(), &streamIndex);
        if (FAILED(hr)) { setError("No compatible H.264 encoder is available."); break; }

        ComPtr<IMFMediaType> inputType;
        MFCreateMediaType(&inputType);
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inputType->SetGUID(MF_MT_SUBTYPE,
            compatibilityActive ? MFVideoFormat_RGB32 : MFVideoFormat_NV12);
        inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        inputType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        inputType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        inputType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        if (!compatibilityActive)
            inputType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        MFSetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(inputType.Get(), MF_MT_FRAME_RATE, fps, 1);
        MFSetAttributeRatio(inputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (compatibilityActive)
            inputType->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(width * 4));
        hr = writer->SetInputMediaType(streamIndex, inputType.Get(), nullptr);
        if (FAILED(hr)) {
            setError(recorderHresult(
                compatibilityActive ? "H.264 software RGB32 input setup" : "H.264 NV12 input setup", hr));
            break;
        }
        ComPtr<IMFMediaType> outputAudioType;
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(&outputAudioType);
        if (SUCCEEDED(hr)) hr = outputAudioType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        if (SUCCEEDED(hr)) hr = outputAudioType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        if (SUCCEEDED(hr)) hr = outputAudioType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        if (SUCCEEDED(hr)) hr = outputAudioType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        if (SUCCEEDED(hr)) hr = outputAudioType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        if (SUCCEEDED(hr)) hr = outputAudioType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 20000);
        if (SUCCEEDED(hr)) hr = outputAudioType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
        if (SUCCEEDED(hr)) hr = outputAudioType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        if (SUCCEEDED(hr))
            hr = outputAudioType->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
        if (SUCCEEDED(hr)) hr = writer->AddStream(outputAudioType.Get(), &audioStreamIndex);
        if (SUCCEEDED(hr)) audioStreamAdded = true;
        ComPtr<IMFMediaType> inputAudioType;
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(&inputAudioType);
        if (SUCCEEDED(hr)) hr = inputAudioType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        if (SUCCEEDED(hr)) hr = inputAudioType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        if (SUCCEEDED(hr)) hr = inputAudioType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        if (SUCCEEDED(hr)) hr = inputAudioType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        if (SUCCEEDED(hr)) hr = inputAudioType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        if (SUCCEEDED(hr)) hr = inputAudioType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        if (SUCCEEDED(hr)) hr = inputAudioType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000);
        if (SUCCEEDED(hr)) hr = inputAudioType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        if (SUCCEEDED(hr))
            hr = writer->SetInputMediaType(audioStreamIndex, inputAudioType.Get(), nullptr);
        if (FAILED(hr)) {
            setError(recorderHresult("Configure AAC audio capture", hr));
            break;
        }
        std::string audioError;
        if (!audioWriter.start(audioCapture == "system-microphone", audioError)) {
            setError(audioError.empty() ? "Audio capture could not be started." : audioError);
            hr = E_FAIL;
            break;
        }
        hr = writer->BeginWriting();
        if (FAILED(hr)) { setError("The MP4 recording could not begin."); break; }
        writerStarted = true;
        appendClipRecorderLog(
            std::string("encoder selected: mftChain=\"") +
            sinkWriterTransformNames(writer.Get(), streamIndex) +
            "\" inputType=" + (compatibilityActive ? "RGB32/system-memory" : "NV12/DXGI-surface") +
            " dimensions=" + std::to_string(width) + "x" + std::to_string(height) +
            " pitch=" + (compatibilityActive ? std::to_string(width * 4) : "pending-first-frame-map") +
            " alignedHeight=" + (compatibilityActive ? std::to_string(height) : "pending-first-frame-map"));
        recording_ = true;
        starting_ = false;
        startedAtMs_ = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
        const LONGLONG frameDuration = 10000000LL / fps;
        auto nextFrame = steady_clock::now();
        const auto recordingStart = nextFrame;
        const auto pumpAudio = [&]() {
            std::string error;
            if (audioWriter.writeAvailable(writer.Get(), audioStreamIndex, error)) return true;
            setError(error.empty() ? "Captured audio could not be written." : error);
            hr = E_FAIL;
            return false;
        };
        steady_clock::time_point nextGameDetection{};
        auto nextOcrCapture = steady_clock::now();
        bool hasLastFrame = captureMode == "game";
        bool gameWindowActive = false;
        bool hasCapturedGameFrame = false;
        HWND activeGameWindow = nullptr;
        GameWindowCapture gameWindowCapture;
        RECT activeGameRect{0, 0, captureWidth, captureHeight};
        long long recordedFrames = 0;
        while (!stopRequested_.load()) {
            const char* frameStage = "AcquireNextFrame";
            ID3D11Texture2D* inputTexture = nullptr;
            if (captureMode == "game") {
                while (!inputTexture && !stopRequested_.load()) {
                    if (!pumpAudio()) break;
                    const auto now = steady_clock::now();
                    if (now >= nextGameDetection) {
                        nextGameDetection = now + milliseconds(120);
                        const HWND target = findGameWindow(game);
                        RECT detectedRect{};
                        gameWindowActive = target && target == GetForegroundWindow() &&
                            getWindowClientRect(target, detectedRect);
                        gameDetected_ = gameWindowActive;
                        if (target != activeGameWindow) {
                            gameWindowCapture.stop();
                            activeGameWindow = target;
                            hasCapturedGameFrame = false;
                            context->ClearRenderTargetView(initialFrameView.Get(), black);
                        }
                        if (gameWindowActive && gameWindowCapture.window() != target) {
                            std::string captureError;
                            if (!gameWindowCapture.start(target, device.Get(), includeCursor, captureError)) {
                                setError(captureError);
                                hr = E_FAIL;
                                break;
                            }
                            activeGameRect = detectedRect;
                        }
                    }
                    if (gameWindowActive && activeGameWindow != GetForegroundWindow()) {
                        gameWindowActive = false;
                        gameDetected_ = false;
                    }
                    if (!gameWindowActive || !gameWindowCapture.window()) {
                        std::this_thread::sleep_for(milliseconds(25));
                        continue;
                    }

                    SIZE contentSize{};
                    bool copied = false;
                    hr = gameWindowCapture.copyNextFrame(
                        context.Get(), cursorFrameTexture.Get(), initialFrameView.Get(),
                        captureWidth, captureHeight,
                        contentSize, copied);
                    if (FAILED(hr)) {
                        setError(hr == E_BOUNDS
                            ? "The game window is larger than the capture canvas. Capture stopped without recording the desktop."
                            : recorderHresult("Isolated game-window capture", hr));
                        break;
                    }
                    if (copied) {
                        activeGameRect = {0, 0, contentSize.cx, contentSize.cy};
                        sourceFrameRect = activeGameRect;
                        RECT destination{0, 0, width, height};
                        const double gameAspect = static_cast<double>(contentSize.cx) / contentSize.cy;
                        const double outputAspect = static_cast<double>(width) / height;
                        if (gameAspect > outputAspect) {
                            const LONG fittedHeight = static_cast<LONG>(
                                std::llround(width / gameAspect)) & ~1L;
                            destination.top = (height - fittedHeight) / 2;
                            destination.bottom = destination.top + fittedHeight;
                        } else {
                            const LONG fittedWidth = static_cast<LONG>(
                                std::llround(height * gameAspect)) & ~1L;
                            destination.left = (width - fittedWidth) / 2;
                            destination.right = destination.left + fittedWidth;
                        }
                        videoContext->VideoProcessorSetStreamSourceRect(
                            videoProcessor.Get(), 0, TRUE, &sourceFrameRect);
                        videoContext->VideoProcessorSetStreamDestRect(
                            videoProcessor.Get(), 0, TRUE, &destination);
                        hasCapturedGameFrame = true;
                    }
                    if (hasCapturedGameFrame && steady_clock::now() >= nextFrame)
                        inputTexture = cursorFrameTexture.Get();
                    else
                        std::this_thread::sleep_for(milliseconds(4));
                }
            } else {
              while (!inputTexture && !stopRequested_.load()) {
                if (!pumpAudio()) break;
                DWORD timeoutMs = 100;
                if (hasLastFrame) {
                    const auto remaining = nextFrame - steady_clock::now();
                    const auto roundedMilliseconds =
                        duration_cast<milliseconds>(remaining + milliseconds(1)).count();
                    timeoutMs = static_cast<DWORD>(std::clamp<long long>(roundedMilliseconds, 0, 100));
                }
                DXGI_OUTDUPL_FRAME_INFO frameInfo{};
                ComPtr<IDXGIResource> desktopResource;
                hr = duplication->AcquireNextFrame(timeoutMs, &frameInfo, &desktopResource);
                if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
                    if (hasLastFrame && steady_clock::now() >= nextFrame) {
                        inputTexture = cursorFrameTexture.Get();
                        hr = S_OK;
                    }
                    continue;
                }
                if (FAILED(hr)) {
                    setError("GPU screen capture was interrupted.");
                    break;
                }

                ComPtr<ID3D11Texture2D> desktopTexture;
                frameStage = "Desktop texture";
                hr = desktopResource.As(&desktopTexture);
                if (SUCCEEDED(hr)) {
                    frameStage = "Capture frame copy";
                    context->CopyResource(cursorFrameTexture.Get(), desktopTexture.Get());
                    if (includeCursor) {
                        frameStage = "Mouse cursor composition";
                        hr = drawCursorOnTexture(cursorFrameTexture.Get(), outputDescription.DesktopCoordinates);
                    }
                }
                const HRESULT releaseResult = duplication->ReleaseFrame();
                if (SUCCEEDED(hr) && FAILED(releaseResult)) {
                    frameStage = "Release desktop frame";
                    hr = releaseResult;
                }
                if (FAILED(hr)) break;
                hasLastFrame = true;
                if (recordedFrames == 0 || steady_clock::now() >= nextFrame)
                    if (hasLastFrame) inputTexture = cursorFrameTexture.Get();
              }
            }
            if (stopRequested_.load()) break;
            if (FAILED(hr)) { setError(recorderHresult(frameStage, hr)); break; }
            if (!inputTexture) continue;
            if (captureMode == "game" && !hasCapturedGameFrame) {
                nextFrame = steady_clock::now() + microseconds(1000000 / fps);
                continue;
            }
            if (debugFrameDump && recordedFrames == 0) {
                std::string dumpError;
                const auto rawFramePath = std::filesystem::path(outputPath).wstring() +
                    L".first-captured.png";
                if (dumpTexturePng(context.Get(), inputTexture, rawFramePath, dumpError)) {
                    appendClipRecorderLog("debug frame dump: raw capture=" +
                        wideToUtf8Recorder(rawFramePath));
                } else {
                    appendClipRecorderLog("debug frame dump failed for raw capture: " + dumpError);
                }
            }
            if (autoClipOnKill_.load() && ocrStagingTexture && steady_clock::now() >= nextOcrCapture) {
                nextOcrCapture = steady_clock::now() + milliseconds(700);
                constexpr double ocrWidthFraction = 0.96;
                constexpr double ocrHeightFraction = 0.55;
                const int sourceWidth = captureMode == "game"
                    ? static_cast<int>(activeGameRect.right) : static_cast<int>(cursorFrameDescription.Width);
                const int sourceHeight = captureMode == "game"
                    ? static_cast<int>(activeGameRect.bottom) : static_cast<int>(cursorFrameDescription.Height);
                const int cropWidth = (std::max)(2, static_cast<int>(sourceWidth * ocrWidthFraction)) & ~1;
                const int cropHeight = (std::max)(2, static_cast<int>(sourceHeight * ocrHeightFraction)) & ~1;
                const int cropX = (sourceWidth - cropWidth) / 2;
                const D3D11_BOX cropRegion{
                    static_cast<UINT>(cropX), 0, 0,
                    static_cast<UINT>(cropX + cropWidth), static_cast<UINT>(cropHeight), 1
                };
                context->CopySubresourceRegion(
                    ocrStagingTexture.Get(), 0, 0, 0, 0, inputTexture, 0, &cropRegion);
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(context->Map(ocrStagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                    const size_t rowBytes = static_cast<size_t>(cropWidth) * 4;
                    std::vector<std::uint8_t> crop(rowBytes * cropHeight);
                    const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
                    for (int row = 0; row < cropHeight; ++row) {
                        std::memcpy(crop.data() + static_cast<size_t>(row) * rowBytes,
                            source + static_cast<size_t>(row) * mapped.RowPitch,
                            rowBytes);
                    }
                    context->Unmap(ocrStagingTexture.Get(), 0);
                    {
                        std::lock_guard<std::mutex> lock(ocrMutex);
                        if (pendingOcrFrame.empty()) {
                            pendingOcrFrame = std::move(crop);
                            pendingOcrWidth = cropWidth;
                            pendingOcrHeight = cropHeight;
                            ocrReady.notify_one();
                        }
                    }
                }
            }
            D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputViewDescription{};
            inputViewDescription.FourCC = 0;
            inputViewDescription.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
            inputViewDescription.Texture2D.MipSlice = 0;
            inputViewDescription.Texture2D.ArraySlice = 0;
            ComPtr<ID3D11VideoProcessorInputView> inputView;
            if (SUCCEEDED(hr)) {
                frameStage = "Video processor input view";
                hr = videoDevice->CreateVideoProcessorInputView(
                    inputTexture, processorEnumerator.Get(), &inputViewDescription, &inputView);
            }
            const size_t surfaceIndex = static_cast<size_t>(recordedFrames) % surfaceCount;
            D3D11_VIDEO_PROCESSOR_STREAM stream{};
            stream.Enable = TRUE;
            stream.pInputSurface = inputView.Get();
            if (SUCCEEDED(hr)) {
                frameStage = compatibilityActive
                    ? "BGRA compatibility frame preparation"
                    : "BGRA to NV12 GPU conversion";
                hr = videoContext->VideoProcessorBlt(
                    videoProcessor.Get(), encoderInputViews[surfaceIndex].Get(), 0, 1, &stream);
            }
            ComPtr<IMFMediaBuffer> buffer;
            if (SUCCEEDED(hr) && compatibilityActive) {
                frameStage = "Copy compatibility BGRA frame to staging";
                context->CopyResource(compatibilityStaging.Get(),
                    encoderInputTextures[surfaceIndex].Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                frameStage = "Map compatibility BGRA staging";
                hr = context->Map(compatibilityStaging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
                if (SUCCEEDED(hr)) {
                    std::vector<std::uint8_t> contiguousFrame;
                    const bool copied = y4h::clips::copyPitchedBgraToContiguous(
                        static_cast<const std::uint8_t*>(mapped.pData), mapped.RowPitch,
                        static_cast<std::size_t>(width), static_cast<std::size_t>(height),
                        contiguousFrame);
                    const UINT mappedPitch = mapped.RowPitch;
                    context->Unmap(compatibilityStaging.Get(), 0);
                    if (!copied) {
                        hr = E_INVALIDARG;
                        frameStage = "Validate compatibility BGRA row pitch";
                    } else {
                        if (recordedFrames == 0) {
                            appendClipRecorderLog(
                                "input layout: type=RGB32/system-memory dimensions=" +
                                std::to_string(width) + "x" + std::to_string(height) +
                                " mappedPitch=" + std::to_string(mappedPitch) +
                                " inputPitch=" + std::to_string(width * 4) +
                                " alignedHeight=" + std::to_string(height));
                        }
                        hr = MFCreateMemoryBuffer(
                            static_cast<DWORD>(contiguousFrame.size()), &buffer);
                        BYTE* destination = nullptr;
                        DWORD maxLength = 0;
                        DWORD currentLength = 0;
                        if (SUCCEEDED(hr))
                            hr = buffer->Lock(&destination, &maxLength, &currentLength);
                        if (SUCCEEDED(hr) && maxLength < contiguousFrame.size()) hr = E_INVALIDARG;
                        if (SUCCEEDED(hr))
                            std::memcpy(destination, contiguousFrame.data(), contiguousFrame.size());
                        if (destination) {
                            const HRESULT unlockResult = buffer->Unlock();
                            if (SUCCEEDED(hr) && FAILED(unlockResult)) hr = unlockResult;
                        }
                        if (SUCCEEDED(hr))
                            hr = buffer->SetCurrentLength(static_cast<DWORD>(contiguousFrame.size()));
                    }
                }
            } else if (SUCCEEDED(hr)) {
                if (recordedFrames == 0 && nv12LayoutStaging) {
                    context->CopyResource(nv12LayoutStaging.Get(),
                        encoderInputTextures[surfaceIndex].Get());
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    const HRESULT layoutResult = context->Map(
                        nv12LayoutStaging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
                    if (SUCCEEDED(layoutResult)) {
                        std::size_t alignedHeight = static_cast<std::size_t>(height);
                        if (mapped.RowPitch != 0) {
                            const std::size_t storageRows =
                                mapped.DepthPitch / mapped.RowPitch;
                            if (storageRows * 2 % 3 == 0 &&
                                storageRows * 2 / 3 >= static_cast<std::size_t>(height))
                                alignedHeight = storageRows * 2 / 3;
                        }
                        appendClipRecorderLog(
                            "input layout: type=NV12/DXGI-surface dimensions=" +
                            std::to_string(width) + "x" + std::to_string(height) +
                            " mappedPitch=" + std::to_string(mapped.RowPitch) +
                            " depthPitch=" + std::to_string(mapped.DepthPitch) +
                            " alignedHeight=" + std::to_string(alignedHeight) +
                            " uvPlaneOffset=" +
                            std::to_string(static_cast<std::size_t>(mapped.RowPitch) * alignedHeight));
                        context->Unmap(nv12LayoutStaging.Get(), 0);
                    } else {
                        appendClipRecorderLog("input layout: NV12 staging map failed (HRESULT " +
                            std::to_string(static_cast<unsigned long>(layoutResult)) + ")");
                    }
                }
                frameStage = "Media Foundation DXGI surface";
                hr = MFCreateDXGISurfaceBuffer(
                    __uuidof(ID3D11Texture2D),
                    encoderInputTextures[surfaceIndex].Get(), 0, FALSE, &buffer);
                if (SUCCEEDED(hr)) {
                    frameStage = "NV12 surface length";
                    hr = buffer->SetCurrentLength(static_cast<DWORD>(
                        static_cast<unsigned long long>(width) * height * 3ULL / 2ULL));
                }
            }
            ComPtr<IMFSample> sample;
            if (SUCCEEDED(hr)) {
                frameStage = "Media Foundation sample";
                hr = MFCreateSample(&sample);
            }
            if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
            const LONGLONG sampleTime = duration_cast<duration<LONGLONG, std::ratio<1, 10000000>>>(
                steady_clock::now() - recordingStart).count();
            if (SUCCEEDED(hr)) hr = sample->SetSampleTime(sampleTime);
            if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(frameDuration);
            if (SUCCEEDED(hr) && recordedFrames == 0)
                hr = sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
            if (SUCCEEDED(hr)) {
                frameStage = "H.264 WriteSample";
                hr = writer->WriteSample(streamIndex, sample.Get());
            }
            if (FAILED(hr)) { setError(recorderHresult(frameStage, hr)); break; }
            if (!pumpAudio()) break;
            ++recordedFrames;
            frames_.store(recordedFrames, std::memory_order_relaxed);
            if (recordedFrames % (static_cast<long long>(fps) * 5) == 0) {
                ULARGE_INTEGER available{}, total{}, free{};
                if (GetDiskFreeSpaceExW(outputPath.c_str(), &available, &total, &free) &&
                    available.QuadPart < 1024ULL * 1024ULL * 1024ULL) {
                    setError("Replay capture stopped to preserve at least 1 GB of free disk space.");
                    break;
                }
            }
            const auto frameInterval = microseconds(1000000 / fps);
            nextFrame += frameInterval;
            if (nextFrame <= steady_clock::now()) nextFrame = steady_clock::now();
            std::this_thread::sleep_until(nextFrame);
        }
        gameWindowCapture.stop();
        if (audioStreamAdded && writerStarted && SUCCEEDED(hr)) {
            for (int attempt = 0; attempt < 3 && SUCCEEDED(hr); ++attempt) {
                if (!pumpAudio()) break;
                std::this_thread::sleep_for(milliseconds(10));
            }
        }
      } while (false);
    } catch (const std::exception& error) {
        setError(std::string("Recorder stopped unexpectedly: ") + error.what());
    } catch (...) {
        setError("Recorder stopped unexpectedly because of an unknown error.");
    }
    audioWriter.stop();
    if (writerStarted && writer) {
        const HRESULT finalizeResult = writer->Finalize();
        if (FAILED(finalizeResult)) {
            setError(recorderHresult("MP4 finalization", finalizeResult));
        } else {
            writerFinalized_ = true;
        }
    }
    writer.Reset();
    if (mediaFoundationStarted) MFShutdown();
    if (SUCCEEDED(initialized)) CoUninitialize();
    recording_ = false;
    starting_ = false;
}
#else
void ClipRecorder::recordLoop(std::wstring, int, int, bool, std::string,
                              std::string, std::string, bool, bool, std::string) {}
#endif
