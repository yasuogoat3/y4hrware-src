#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

class ClipRecorder {
public:
    ClipRecorder() = default;
    ~ClipRecorder();
    ClipRecorder(const ClipRecorder&) = delete;
    ClipRecorder& operator=(const ClipRecorder&) = delete;

    bool start(const std::string& outputPath, int fps = 60, int outputHeight = 1080,
               bool includeCursor = true, const std::string& enhancement = "off",
               const std::string& captureMode = "screen", const std::string& game = "auto",
               bool autoClipOnKill = false, bool compatibilityMode = false,
               bool debugFrameDump = false, const std::string& audioCapture = "system");
    bool stop();
    void setAutoClipOnKill(bool enabled) { autoClipOnKill_ = enabled; }
    bool saveReplay(const std::string& destinationPath, int seconds,
                    const std::function<void(int)>& progress = {});
    bool isRecording() const { return recording_.load(); }
    bool hasCapturedFrames() const { return frames_.load() > 0; }
    std::string statusJson() const;

private:
    void recordLoop(std::wstring outputPath, int fps, int outputHeight, bool includeCursor,
                    std::string enhancement, std::string captureMode, std::string game,
                    bool compatibilityMode, bool debugFrameDump, std::string audioCapture);
    void setError(const std::string& error);

    std::atomic<bool> recording_{false};
    std::atomic<bool> starting_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> writerFinalized_{false};
    std::atomic<bool> gameDetected_{false};
    std::atomic<bool> compatibilityModeActive_{false};
    std::atomic<unsigned long long> autoClipEventCount_{0};
    std::atomic<bool> autoClipMessageLatched_{false};
    std::atomic<long long> autoClipLastEventMs_{0};
    std::atomic<long long> frames_{0};
    std::atomic<long long> startedAtMs_{0};
    mutable std::mutex stateMutex_;
    std::string outputPath_;
    std::string error_;
    int fps_ = 30;
    int bitrate_ = 8000000;
    int outputWidth_ = 0;
    int outputHeight_ = 0;
    bool includeCursor_ = true;
    std::string enhancement_ = "off";
    std::string captureMode_ = "screen";
    std::string game_ = "auto";
    std::atomic<bool> autoClipOnKill_{false};
    bool compatibilityMode_ = false;
    bool debugFrameDump_ = false;
    std::string audioCapture_ = "system";
    std::string autoClipError_;
    std::thread worker_;
};
