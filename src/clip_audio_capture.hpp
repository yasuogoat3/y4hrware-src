#pragma once

#include <memory>
#include <string>

#ifdef _WIN32
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#endif

class ClipAudioCapture {
public:
    ClipAudioCapture();
    ~ClipAudioCapture();
    ClipAudioCapture(const ClipAudioCapture&) = delete;
    ClipAudioCapture& operator=(const ClipAudioCapture&) = delete;

#ifdef _WIN32
    bool start(bool includeMicrophone, std::string& error);
    bool writeAvailable(IMFSinkWriter* writer, DWORD streamIndex, std::string& error);
#else
    bool start(bool includeMicrophone, std::string& error);
    bool writeAvailable(void* writer, unsigned long streamIndex, std::string& error);
#endif
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
