#include "music_controller.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/base.h>
#endif

namespace y4hrware::music {
namespace {

using json = nlohmann::json;

json makeEmptyState(bool ready, const std::string& error = {}) {
    return {
        {"ready", ready},
        {"hasSession", false},
        {"sessions", json::array()},
        {"selectedSessionId", ""},
        {"title", ""},
        {"artist", ""},
        {"album", ""},
        {"sourceApp", ""},
        {"artwork", ""},
        {"artworkVersion", 0},
        {"playbackStatus", "Unavailable"},
        {"positionMs", 0},
        {"durationMs", 0},
        {"canPlayPause", false},
        {"canPrevious", false},
        {"canNext", false},
        {"canSeek", false},
        {"volumeAvailable", false},
        {"volume", 0.0},
        {"volumeError", ""},
        {"error", error},
        {"commandError", ""}
    };
}

#ifdef _WIN32

using Session = winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
using SessionManager = winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;

constexpr std::size_t kMaxArtworkBytes = 3 * 1024 * 1024;
constexpr std::size_t kMaxQueuedCommands = 16;
constexpr auto kPollInterval = std::chrono::milliseconds(750);

std::string describeError(const std::string& operation, const winrt::hresult_error& error) {
    const auto detail = winrt::to_string(error.message());
    return operation + ": " + (detail.empty() ? "Windows reported an unspecified error." : detail);
}

std::string describeError(const std::string& operation, const std::exception& error) {
    return operation + ": " + error.what();
}

std::string encodeBase64(const std::vector<std::uint8_t>& bytes) {
    static constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    encoded.reserve(((bytes.size() + 2) / 3) * 4);

    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const auto first = static_cast<std::uint32_t>(bytes[i]);
        const auto second = i + 1 < bytes.size() ? static_cast<std::uint32_t>(bytes[i + 1]) : 0U;
        const auto third = i + 2 < bytes.size() ? static_cast<std::uint32_t>(bytes[i + 2]) : 0U;
        const auto block = (first << 16U) | (second << 8U) | third;

        encoded.push_back(alphabet[(block >> 18U) & 0x3FU]);
        encoded.push_back(alphabet[(block >> 12U) & 0x3FU]);
        encoded.push_back(i + 1 < bytes.size() ? alphabet[(block >> 6U) & 0x3FU] : '=');
        encoded.push_back(i + 2 < bytes.size() ? alphabet[block & 0x3FU] : '=');
    }

    return encoded;
}

std::string readArtwork(
    const winrt::Windows::Storage::Streams::IRandomAccessStreamReference& thumbnail) {
    auto stream = thumbnail.OpenReadAsync().get();
    const auto size = stream.Size();
    if (size == 0 || size > kMaxArtworkBytes) {
        throw std::runtime_error("The album artwork is empty or exceeds the 3 MB limit.");
    }

    const auto contentType = winrt::to_string(stream.ContentType());
    if (contentType != "image/jpeg" && contentType != "image/png" &&
        contentType != "image/bmp" && contentType != "image/gif" &&
        contentType != "image/webp") {
        throw std::runtime_error("Windows returned an unsupported album artwork format.");
    }

    winrt::Windows::Storage::Streams::DataReader reader(stream.GetInputStreamAt(0));
    const auto loaded = reader.LoadAsync(static_cast<std::uint32_t>(size)).get();
    if (loaded == 0) {
        throw std::runtime_error("Windows returned empty album artwork data.");
    }

    std::vector<std::uint8_t> bytes(loaded);
    reader.ReadBytes(bytes);
    reader.Close();
    return "data:" + contentType + ";base64," + encodeBase64(bytes);
}

HRESULT openDefaultAudioEndpoint(
    Microsoft::WRL::ComPtr<IAudioEndpointVolume>& endpoint) {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    auto result = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(enumerator.GetAddressOf()));
    if (FAILED(result)) {
        return result;
    }

    Microsoft::WRL::ComPtr<IMMDevice> device;
    result = enumerator->GetDefaultAudioEndpoint(
        eRender,
        eMultimedia,
        device.GetAddressOf());
    if (FAILED(result)) {
        return result;
    }

    return device->Activate(
        __uuidof(IAudioEndpointVolume),
        CLSCTX_ALL,
        nullptr,
        reinterpret_cast<void**>(endpoint.GetAddressOf()));
}

std::string describeHresult(const std::string& operation, HRESULT result) {
    char code[11]{};
    sprintf_s(code, "0x%08lX", static_cast<unsigned long>(result));
    return operation + " failed (" + code + ").";
}

bool readSystemVolume(float& volume, std::string& error) {
    Microsoft::WRL::ComPtr<IAudioEndpointVolume> endpoint;
    const auto openResult = openDefaultAudioEndpoint(endpoint);
    if (FAILED(openResult)) {
        error = describeHresult("Reading Windows output volume", openResult);
        return false;
    }

    const auto readResult = endpoint->GetMasterVolumeLevelScalar(&volume);
    if (FAILED(readResult)) {
        error = describeHresult("Reading Windows output volume", readResult);
        return false;
    }

    volume = std::clamp(volume, 0.0f, 1.0f);
    error.clear();
    return true;
}

bool writeSystemVolume(double value, std::string& error) {
    Microsoft::WRL::ComPtr<IAudioEndpointVolume> endpoint;
    const auto openResult = openDefaultAudioEndpoint(endpoint);
    if (FAILED(openResult)) {
        error = describeHresult("Opening the Windows audio output", openResult);
        return false;
    }

    const auto result = endpoint->SetMasterVolumeLevelScalar(
        static_cast<float>(std::clamp(value, 0.0, 1.0)),
        nullptr);
    if (FAILED(result)) {
        error = describeHresult("Changing Windows output volume", result);
        return false;
    }

    error.clear();
    return true;
}

std::string playbackStatusName(
    winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus status) {
    using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;
    switch (status) {
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed:
        return "Closed";
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Opened:
        return "Opened";
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Changing:
        return "Changing";
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Stopped:
        return "Stopped";
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing:
        return "Playing";
    case GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused:
        return "Paused";
    default:
        return "Unavailable";
    }
}

std::int64_t toMilliseconds(const winrt::Windows::Foundation::TimeSpan& duration) {
    return std::max<std::int64_t>(0, duration.count() / 10000);
}

struct Command {
    std::string action;
    double value = 0.0;
    std::string sessionId;
};

class MusicController {
public:
    static MusicController& instance() {
        static MusicController controller;
        return controller;
    }

    json state(bool includeArtwork) {
        ensureStarted();
        std::lock_guard<std::mutex> lock(stateMutex_);
        auto current = state_;
        if (!includeArtwork) {
            current.erase("artwork");
            return current;
        }
        const auto version = current.value("artworkVersion", std::uint64_t{0});
        if (hasSentArtwork_ && version == sentArtworkVersion_) {
            current.erase("artwork");
        } else {
            sentArtworkVersion_ = version;
            hasSentArtwork_ = true;
        }
        return current;
    }

    json stateForOverlay(std::uint64_t knownArtworkVersion) {
        ensureStarted();
        std::lock_guard<std::mutex> lock(stateMutex_);
        auto current = state_;
        if (current.value("artworkVersion", std::uint64_t{0}) == knownArtworkVersion) {
            current.erase("artwork");
        }
        return current;
    }

    json submit(std::string action, double value, std::string sessionId) {
        ensureStarted();

        if (action != "playPause" && action != "previous" && action != "next" &&
            action != "seek" && action != "volume" && action != "selectSession") {
            return {{"success", false}, {"error", "Unsupported music control action."}};
        }
        if (!std::isfinite(value)) {
            return {{"success", false}, {"error", "The requested music control value is invalid."}};
        }
        if (action == "volume" && (value < 0.0 || value > 1.0)) {
            return {{"success", false}, {"error", "System volume must be between 0 and 1."}};
        }
        if (action == "seek" && value < 0.0) {
            return {{"success", false}, {"error", "Playback position cannot be negative."}};
        }
        if (action == "selectSession" && sessionId.empty()) {
            return {{"success", false}, {"error", "A Windows media session must be selected."}};
        }

        json current;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            current = state_;
        }

        if (action == "volume") {
            if (!current.value("volumeAvailable", false)) {
                const auto message = current.value(
                    "volumeError",
                    std::string("Windows system volume is not available."));
                return {{"success", false}, {"error", message}};
            }
        } else if (action == "selectSession") {
            const auto sessions = current.value("sessions", json::array());
            const auto found = std::find_if(sessions.begin(), sessions.end(), [&](const json& session) {
                return session.value("id", std::string{}) == sessionId;
            });
            if (found == sessions.end()) {
                return {{"success", false}, {"error", "The requested Windows media session is no longer available."}};
            }
        } else {
            if (!current.value("hasSession", false)) {
                return {{"success", false}, {"error", "No active Windows media session is available."}};
            }
            if (action == "playPause" && !current.value("canPlayPause", false)) {
                return {{"success", false}, {"error", "The active media session does not support play or pause."}};
            }
            if (action == "previous" && !current.value("canPrevious", false)) {
                return {{"success", false}, {"error", "The active media session does not support the previous track control."}};
            }
            if (action == "next" && !current.value("canNext", false)) {
                return {{"success", false}, {"error", "The active media session does not support the next track control."}};
            }
            if (action == "seek" &&
                (!current.value("canSeek", false) ||
                 value > static_cast<double>(current.value("durationMs", std::int64_t{0})))) {
                return {{"success", false}, {"error", "The requested playback position is unavailable."}};
            }
        }

        const bool optimisticPlayPause = action == "playPause";
        std::string optimisticPlaybackStatus;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (stopping_.load()) {
                return {{"success", false}, {"error", "The Windows media controller is shutting down."}};
            }

            if (action == "volume") {
                const auto existing = std::find_if(
                    commands_.begin(),
                    commands_.end(),
                    [](const Command& queued) { return queued.action == "volume"; });
                if (existing != commands_.end()) {
                    existing->value = value;
                    wake_.notify_one();
                    return {{"success", true}, {"queued", true}};
                }
            }
            if (commands_.size() >= kMaxQueuedCommands) {
                return {{"success", false}, {"error", "The Windows media controller is busy. Try again shortly."}};
            }
            commands_.push_back({std::move(action), value, std::move(sessionId)});
            if (optimisticPlayPause) {
                std::lock_guard<std::mutex> stateLock(stateMutex_);
                const auto currentStatus = state_.value("playbackStatus", std::string{"Unavailable"});
                optimisticPlaybackStatus = currentStatus == "Playing" ? "Paused" : "Playing";
                optimisticPlaybackStatus_ = optimisticPlaybackStatus;
                optimisticPlaybackDeadline_ = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(2500);
                state_["playbackStatus"] = optimisticPlaybackStatus;
                state_["commandError"] = "";
            }
        }
        wake_.notify_one();
        if (optimisticPlayPause) {
            return {
                {"success", true},
                {"queued", true},
                {"playbackStatus", optimisticPlaybackStatus}
            };
        }
        return {{"success", true}, {"queued", true}};
    }

private:
    MusicController() : state_(makeEmptyState(false, "Connecting to Windows media controls...")) {}

    ~MusicController() {
        stopping_.store(true);
        wake_.notify_all();
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    void ensureStarted() {
        std::lock_guard<std::mutex> lock(lifecycleMutex_);
        if (started_) {
            return;
        }
        stopping_.store(false);
        try {
            worker_ = std::thread([this] { run(); });
            started_ = true;
        } catch (const std::system_error& error) {
            std::lock_guard<std::mutex> stateLock(stateMutex_);
            state_ = makeEmptyState(false, describeError("Starting the Windows media controller", error));
        }
    }

    void publish(json state) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!optimisticPlaybackStatus_.empty()) {
            const auto actualStatus = state.value("playbackStatus", std::string{"Unavailable"});
            if (!state.value("hasSession", false) ||
                actualStatus == optimisticPlaybackStatus_ ||
                std::chrono::steady_clock::now() >= optimisticPlaybackDeadline_) {
                optimisticPlaybackStatus_.clear();
            } else {
                state["playbackStatus"] = optimisticPlaybackStatus_;
            }
        }
        state_ = std::move(state);
    }

    void clearOptimisticPlayback() {
        std::lock_guard<std::mutex> lock(stateMutex_);
        optimisticPlaybackStatus_.clear();
    }

    void publishUnavailable(const std::string& error) {
        auto next = makeEmptyState(false, error);
        next["commandError"] = commandError_;
        float volume = 0.0f;
        std::string volumeError;
        next["volumeAvailable"] = readSystemVolume(volume, volumeError);
        next["volume"] = volume;
        next["volumeError"] = volumeError;
        publish(std::move(next));
    }

    void processCommands(const SessionManager& manager) {
        std::deque<Command> pending;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            pending.swap(commands_);
        }

        for (const auto& command : pending) {
            if (command.action == "volume") {
                std::string error;
                if (!writeSystemVolume(command.value, error)) {
                    commandError_ = error;
                } else {
                    commandError_.clear();
                }
                continue;
            }
            if (command.action == "selectSession") {
                if (sessionsById_.find(command.sessionId) == sessionsById_.end()) {
                    commandError_ = "The selected Windows media session is no longer available.";
                    continue;
                }
                selectedSessionId_ = command.sessionId;
                commandError_.clear();
                continue;
            }

            if (!manager) {
                commandError_ = "Windows media controls are not connected yet.";
                if (command.action == "playPause") clearOptimisticPlayback();
                continue;
            }

            try {
                const auto selected = sessionsById_.find(selectedSessionId_);
                if (selected == sessionsById_.end()) {
                    commandError_ = "No selected Windows media session is available.";
                    if (command.action == "playPause") clearOptimisticPlayback();
                    continue;
                }
                const auto& session = selected->second;

                bool accepted = false;
                if (command.action == "playPause") {
                    accepted = session.TryTogglePlayPauseAsync().get();
                } else if (command.action == "previous") {
                    accepted = session.TrySkipPreviousAsync().get();
                } else if (command.action == "next") {
                    accepted = session.TrySkipNextAsync().get();
                } else if (command.action == "seek") {
                    const auto ticks = static_cast<std::int64_t>(std::llround(command.value * 10000.0));
                    accepted = session.TryChangePlaybackPositionAsync(ticks).get();
                }

                commandError_ = accepted
                    ? std::string{}
                    : "The active Windows media session rejected that control.";
                if (!accepted && command.action == "playPause") clearOptimisticPlayback();
            } catch (const winrt::hresult_error& error) {
                commandError_ = describeError("Controlling the Windows media session", error);
                if (command.action == "playPause") clearOptimisticPlayback();
            } catch (const std::exception& error) {
                commandError_ = describeError("Controlling the Windows media session", error);
                if (command.action == "playPause") clearOptimisticPlayback();
            }
        }
    }

    void refreshState(
        const SessionManager& manager,
        std::string& trackKey,
        std::string& artwork,
        std::string& artworkError) {
        auto next = makeEmptyState(true);
        next["commandError"] = commandError_;

        float volume = 0.0f;
        std::string volumeError;
        next["volumeAvailable"] = readSystemVolume(volume, volumeError);
        next["volume"] = volume;
        next["volumeError"] = volumeError;

        const auto currentSession = manager.GetCurrentSession();
        std::vector<Session> availableSessions;
        const auto sessionView = manager.GetSessions();
        availableSessions.reserve(sessionView.Size());
        for (std::uint32_t index = 0; index < sessionView.Size(); ++index) {
            availableSessions.push_back(sessionView.GetAt(index));
        }
        if (availableSessions.empty() && currentSession) {
            availableSessions.push_back(currentSession);
        }

        sessionsById_.clear();
        json sessionStates = json::array();
        std::unordered_map<std::string, std::size_t> appOccurrences;
        std::string currentSessionId;
        std::string currentSourceApp;
        if (currentSession) {
            currentSourceApp = winrt::to_string(currentSession.SourceAppUserModelId());
        }
        for (const auto& session : availableSessions) {
            auto sourceApp = winrt::to_string(session.SourceAppUserModelId());
            if (sourceApp.empty()) {
                sourceApp = "Windows media session";
            }
            const auto ordinal = appOccurrences[sourceApp]++;
            const auto id = sourceApp + "#" + std::to_string(ordinal);
            sessionsById_.emplace(id, session);
            if (currentSession &&
                winrt::get_abi(session) == winrt::get_abi(currentSession)) {
                currentSessionId = id;
            }

            json sessionState{
                {"id", id},
                {"sourceApp", sourceApp},
                {"title", ""},
                {"artist", ""},
                {"playbackStatus", "Unavailable"}
            };
            try {
                const auto sessionPlayback = session.GetPlaybackInfo();
                sessionState["playbackStatus"] = playbackStatusName(sessionPlayback.PlaybackStatus());
            } catch (const winrt::hresult_error& error) {
                sessionState["error"] = describeError("Reading Windows media session status", error);
            } catch (const std::exception& error) {
                sessionState["error"] = describeError("Reading Windows media session status", error);
            }
            try {
                const auto properties = session.TryGetMediaPropertiesAsync().get();
                if (properties) {
                    sessionState["title"] = winrt::to_string(properties.Title());
                    sessionState["artist"] = winrt::to_string(properties.Artist());
                }
            } catch (const winrt::hresult_error& error) {
                sessionState["error"] = describeError("Reading Windows media session information", error);
            } catch (const std::exception& error) {
                sessionState["error"] = describeError("Reading Windows media session information", error);
            }
            sessionStates.push_back(std::move(sessionState));
        }

        if (currentSessionId.empty() && !currentSourceApp.empty()) {
            const auto current = std::find_if(
                sessionStates.begin(),
                sessionStates.end(),
                [&](const json& session) {
                    return session.value("sourceApp", std::string{}) == currentSourceApp;
                });
            if (current != sessionStates.end()) {
                currentSessionId = current->value("id", std::string{});
            }
        }
        const auto isPlayingTrack = [](const json& session) {
            if (session.value("playbackStatus", std::string{}) != "Playing") return false;
            const auto title = session.value("title", std::string{});
            if (title.empty()) return false;
            if (!session.value("artist", std::string{}).empty()) return true;
            auto normalize = [](std::string value) {
                std::transform(value.begin(), value.end(), value.begin(),
                    [](unsigned char character) {
                        return static_cast<char>(std::tolower(character));
                    });
                return value;
            };
            std::string sourceApp = session.value("sourceApp", std::string{});
            const auto separator = sourceApp.find_last_of("\\/!");
            if (separator != std::string::npos) sourceApp.erase(0, separator + 1);
            if (sourceApp.size() >= 4 &&
                normalize(sourceApp.substr(sourceApp.size() - 4)) == ".exe") {
                sourceApp.resize(sourceApp.size() - 4);
            }
            return normalize(title) != normalize(sourceApp);
        };
        const auto currentState = std::find_if(
            sessionStates.begin(), sessionStates.end(),
            [&](const json& session) {
                return session.value("id", std::string{}) == currentSessionId;
            });
        if (currentState == sessionStates.end() || !isPlayingTrack(*currentState)) {
            const auto activeTrack = std::find_if(
                sessionStates.begin(), sessionStates.end(), isPlayingTrack);
            if (activeTrack != sessionStates.end()) {
                currentSessionId = activeTrack->value("id", std::string{});
            }
        }
        if (selectedSessionId_.empty() ||
            sessionsById_.find(selectedSessionId_) == sessionsById_.end()) {
            selectedSessionId_ = currentSessionId;
            if (selectedSessionId_.empty() && !sessionStates.empty()) {
                selectedSessionId_ = sessionStates.front().value("id", std::string{});
            }
        }

        next["sessions"] = sessionStates;
        next["selectedSessionId"] = selectedSessionId_;
        const auto selected = sessionsById_.find(selectedSessionId_);
        if (selected == sessionsById_.end()) {
            if (!trackKey.empty() || !artwork.empty()) {
                ++artworkVersion_;
            }
            trackKey.clear();
            artwork.clear();
            artworkError.clear();
            next["artworkVersion"] = artworkVersion_;
            next["artwork"] = artwork;
            publish(std::move(next));
            return;
        }

        const auto& session = selected->second;
        next["hasSession"] = true;
        next["sourceApp"] = winrt::to_string(session.SourceAppUserModelId());

        const auto playbackInfo = session.GetPlaybackInfo();
        next["playbackStatus"] = playbackStatusName(playbackInfo.PlaybackStatus());
        const auto controls = playbackInfo.Controls();
        next["canPlayPause"] = controls.IsPlayEnabled() || controls.IsPauseEnabled();
        next["canPrevious"] = controls.IsPreviousEnabled();
        next["canNext"] = controls.IsNextEnabled();

        const auto timeline = session.GetTimelineProperties();
        const auto durationMs = toMilliseconds(timeline.EndTime());
        auto positionMs = toMilliseconds(timeline.Position());
        if (playbackInfo.PlaybackStatus() ==
            winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
            const auto updatedAt = timeline.LastUpdatedTime();
            if (updatedAt.time_since_epoch().count() > 0) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    winrt::clock::now() - updatedAt).count();
                if (elapsed > 0) {
                    positionMs += elapsed;
                }
            }
        }
        next["durationMs"] = durationMs;
        next["positionMs"] = std::min(positionMs, durationMs);
        next["canSeek"] = durationMs > 0 && controls.IsPlaybackPositionEnabled();

        try {
            const auto properties = session.TryGetMediaPropertiesAsync().get();
            if (properties) {
                const auto title = winrt::to_string(properties.Title());
                const auto artist = winrt::to_string(properties.Artist());
                const auto album = winrt::to_string(properties.AlbumTitle());
                next["title"] = title;
                next["artist"] = artist;
                next["album"] = album;

                const auto nextTrackKey =
                    next["sourceApp"].get<std::string>() + "\n" +
                    title + "\n" + artist + "\n" + album;
                if (nextTrackKey != trackKey) {
                    trackKey = nextTrackKey;
                    artwork.clear();
                    artworkError.clear();
                    ++artworkVersion_;
                }

                if (artwork.empty() && artworkError.empty() && properties.Thumbnail()) {
                    try {
                        auto thumbnail = readArtwork(properties.Thumbnail());
                        if (!thumbnail.empty()) {
                            artwork = std::move(thumbnail);
                            ++artworkVersion_;
                        }
                    } catch (const winrt::hresult_error& error) {
                        artworkError = describeError("Reading album artwork", error);
                    } catch (const std::exception& error) {
                        artworkError = describeError("Reading album artwork", error);
                    }
                }
            }
        } catch (const winrt::hresult_error& error) {
            next["error"] = describeError("Reading Windows media information", error);
        } catch (const std::exception& error) {
            next["error"] = describeError("Reading Windows media information", error);
        }

        next["artwork"] = artwork;
        next["artworkVersion"] = artworkVersion_;
        if (!artworkError.empty()) {
            next["artworkError"] = artworkError;
        }
        publish(std::move(next));
    }

    void run() {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        } catch (const winrt::hresult_error& error) {
            publishUnavailable(describeError("Initializing Windows media controls", error));
            return;
        } catch (const std::exception& error) {
            publishUnavailable(describeError("Initializing Windows media controls", error));
            return;
        }

        SessionManager manager{nullptr};
        std::string managerError = "Connecting to Windows media controls...";
        std::string trackKey;
        std::string artwork;
        std::string artworkError;

        while (!stopping_.load()) {
            if (!manager) {
                try {
                    manager = SessionManager::RequestAsync().get();
                    managerError.clear();
                } catch (const winrt::hresult_error& error) {
                    managerError = describeError("Connecting to Windows media controls", error);
                } catch (const std::exception& error) {
                    managerError = describeError("Connecting to Windows media controls", error);
                }
            }

            processCommands(manager);
            if (manager) {
                try {
                    refreshState(manager, trackKey, artwork, artworkError);
                } catch (const winrt::hresult_error& error) {
                    managerError = describeError("Reading Windows media session", error);
                    manager = nullptr;
                    publishUnavailable(managerError);
                } catch (const std::exception& error) {
                    managerError = describeError("Reading Windows media session", error);
                    manager = nullptr;
                    publishUnavailable(managerError);
                }
            } else {
                publishUnavailable(managerError);
            }

            std::unique_lock<std::mutex> lock(queueMutex_);
            wake_.wait_for(lock, kPollInterval, [this] {
                return stopping_.load() || !commands_.empty();
            });
        }

        winrt::uninit_apartment();
    }

    std::mutex lifecycleMutex_;
    std::mutex stateMutex_;
    std::mutex queueMutex_;
    std::condition_variable wake_;
    std::thread worker_;
    std::deque<Command> commands_;
    std::unordered_map<std::string, Session> sessionsById_;
    json state_;
    std::atomic_bool stopping_{false};
    bool started_ = false;
    std::string commandError_;
    std::string selectedSessionId_;
    std::string optimisticPlaybackStatus_;
    std::chrono::steady_clock::time_point optimisticPlaybackDeadline_{};
    std::uint64_t sentArtworkVersion_ = 0;
    bool hasSentArtwork_ = false;
    std::uint64_t artworkVersion_ = 0;
};

#else

json unavailableState() {
    return makeEmptyState(false, "Windows media controls are only available on Windows.");
}

#endif

}

json getState(bool includeArtwork) {
#ifdef _WIN32
    return MusicController::instance().state(includeArtwork);
#else
    (void)includeArtwork;
    return unavailableState();
#endif
}

json getStateForOverlay(std::uint64_t knownArtworkVersion) {
#ifdef _WIN32
    return MusicController::instance().stateForOverlay(knownArtworkVersion);
#else
    (void)knownArtworkVersion;
    return unavailableState();
#endif
}

json submitCommand(std::string action, double value, std::string sessionId) {
#ifdef _WIN32
    return MusicController::instance().submit(
        std::move(action),
        value,
        std::move(sessionId));
#else
    (void)action;
    (void)value;
    (void)sessionId;
    return {{"success", false}, {"error", "Windows media controls are only available on Windows."}};
#endif
}

}
