#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "clip_audio_capture.hpp"

#ifdef _WIN32
#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;

constexpr UINT32 kSampleRate = 48000;
constexpr UINT32 kChannels = 2;
constexpr UINT32 kBytesPerSample = sizeof(std::int16_t);
constexpr UINT32 kBlockAlign = kChannels * kBytesPerSample;
constexpr LONGLONG kAudioTimelineToleranceFrames = kSampleRate / 10;
constexpr double kMicrophoneGain = 3.0;
constexpr REFERENCE_TIME kCaptureBufferDuration = 2000000;

std::int16_t limitAndConvertSample(double value) {
    const double magnitude = std::abs(value);
    if (magnitude > 0.98) {
        const double limited = 0.98 + 0.02 * std::tanh((magnitude - 0.98) / 0.02);
        value = std::copysign(limited, value);
    }
    const long sample = static_cast<long>(
        std::lround(value * (value < 0 ? 32768.0 : 32767.0)));
    return static_cast<std::int16_t>(std::clamp(sample, -32768L, 32767L));
}

HRESULT writePcmSample(IMFSinkWriter* writer, DWORD streamIndex,
                       const std::int16_t* samples, std::size_t frameCount,
                       LONGLONG sampleTime) {
    const auto byteCount = frameCount * kBlockAlign;
    if (byteCount > MAXDWORD) return E_OUTOFMEMORY;
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = MFCreateMemoryBuffer(static_cast<DWORD>(byteCount), &buffer);
    BYTE* destination = nullptr;
    DWORD maxLength = 0;
    DWORD currentLength = 0;
    if (SUCCEEDED(hr)) hr = buffer->Lock(&destination, &maxLength, &currentLength);
    if (SUCCEEDED(hr) && maxLength < byteCount) hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) {
        std::memcpy(destination, samples, byteCount);
        const HRESULT unlockResult = buffer->Unlock();
        if (FAILED(unlockResult)) hr = unlockResult;
    } else if (destination) {
        buffer->Unlock();
    }
    if (SUCCEEDED(hr)) hr = buffer->SetCurrentLength(static_cast<DWORD>(byteCount));
    ComPtr<IMFSample> sample;
    if (SUCCEEDED(hr)) hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr)) hr = sample->SetSampleTime(sampleTime);
    if (SUCCEEDED(hr))
        hr = sample->SetSampleDuration(
            static_cast<LONGLONG>(frameCount) * 10000000LL / kSampleRate);
    if (SUCCEEDED(hr)) hr = writer->WriteSample(streamIndex, sample.Get());
    return hr;
}

std::string audioCaptureHresult(const char* operation, HRESULT result) {
    char code[11]{};
    sprintf_s(code, "0x%08lX", static_cast<unsigned long>(result));
    return std::string(operation) + " failed (" + code + ").";
}

struct CaptureDevice {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    UINT32 sampleRate = 0;
    UINT32 channels = 0;
    UINT32 bitsPerSample = 0;
    UINT32 validBitsPerSample = 0;
    UINT32 blockAlign = 0;
    bool floatingPoint = false;
    long double nextSourcePosition = 0;
    std::vector<double> pendingSourceSamples;
};

HRESULT openCaptureDevice(EDataFlow flow, ERole role, bool loopback, CaptureDevice& device) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator));
    ComPtr<IMMDevice> endpoint;
    if (SUCCEEDED(hr))
        hr = enumerator->GetDefaultAudioEndpoint(flow, role, &endpoint);
    if (SUCCEEDED(hr))
        hr = endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
            reinterpret_cast<void**>(device.client.GetAddressOf()));

    WAVEFORMATEX* mixFormat = nullptr;
    if (SUCCEEDED(hr)) hr = device.client->GetMixFormat(&mixFormat);
    if (SUCCEEDED(hr)) {
        const GUID* subFormat = nullptr;
        if (mixFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
            mixFormat->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
            const auto* extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mixFormat);
            subFormat = &extensible->SubFormat;
            device.validBitsPerSample = extensible->Samples.wValidBitsPerSample;
        } else if (mixFormat->wFormatTag == WAVE_FORMAT_PCM) {
            subFormat = &KSDATAFORMAT_SUBTYPE_PCM;
        } else if (mixFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
            subFormat = &KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        }
        if (!subFormat) {
            hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
        } else {
            device.floatingPoint = *subFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
            const bool pcm = *subFormat == KSDATAFORMAT_SUBTYPE_PCM;
            device.sampleRate = mixFormat->nSamplesPerSec;
            device.channels = mixFormat->nChannels;
            device.bitsPerSample = mixFormat->wBitsPerSample;
            if (device.validBitsPerSample == 0)
                device.validBitsPerSample = device.bitsPerSample;
            device.blockAlign = mixFormat->nBlockAlign;
            if ((!pcm && !device.floatingPoint) || device.sampleRate == 0 ||
                device.channels == 0 || device.channels > 8 ||
                (device.bitsPerSample != 8 && device.bitsPerSample != 16 &&
                 device.bitsPerSample != 24 && device.bitsPerSample != 32) ||
                device.validBitsPerSample > device.bitsPerSample ||
                device.blockAlign < device.channels * ((device.bitsPerSample + 7) / 8) ||
                (device.floatingPoint && device.bitsPerSample != 32)) {
                hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
            }
        }
    }
    const DWORD flags = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
    if (SUCCEEDED(hr))
        hr = device.client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags,
            kCaptureBufferDuration, 0, mixFormat, nullptr);
    if (mixFormat) CoTaskMemFree(mixFormat);
    if (SUCCEEDED(hr))
        hr = device.client->GetService(IID_PPV_ARGS(&device.capture));
    return hr;
}

double readPcmSample(const CaptureDevice& device, const BYTE* data,
                     UINT32 frame, UINT32 channel) {
    const std::size_t bytesPerSample = (device.bitsPerSample + 7) / 8;
    const BYTE* sample = data + static_cast<std::size_t>(frame) * device.blockAlign +
        static_cast<std::size_t>(channel) * bytesPerSample;
    if (device.floatingPoint) {
        float value = 0;
        std::memcpy(&value, sample, sizeof(value));
        return std::isfinite(value) ? std::clamp(static_cast<double>(value), -1.0, 1.0) : 0.0;
    }

    std::int64_t value = 0;
    switch (device.bitsPerSample) {
    case 8:
        value = static_cast<std::int64_t>(*sample) - 128;
        break;
    case 16: {
        std::int16_t decoded = 0;
        std::memcpy(&decoded, sample, sizeof(decoded));
        value = decoded;
        break;
    }
    case 24:
        value = static_cast<std::int32_t>(
            (static_cast<std::uint32_t>(sample[0]) |
             (static_cast<std::uint32_t>(sample[1]) << 8) |
             (static_cast<std::uint32_t>(sample[2]) << 16)) << 8) >> 8;
        break;
    case 32: {
        std::int32_t decoded = 0;
        std::memcpy(&decoded, sample, sizeof(decoded));
        value = decoded;
        break;
    }
    default:
        return 0.0;
    }
    const UINT32 paddingBits = device.bitsPerSample - device.validBitsPerSample;
    if (paddingBits > 0) value >>= paddingBits;
    const double scale = std::ldexp(1.0, static_cast<int>(device.validBitsPerSample) - 1);
    return std::clamp(static_cast<double>(value) / scale, -1.0, 1.0);
}

HRESULT readCapturePacket(CaptureDevice& device, std::vector<std::int16_t>& samples) {
    UINT32 packetFrames = 0;
    HRESULT hr = device.capture->GetNextPacketSize(&packetFrames);
    while (SUCCEEDED(hr) && packetFrames > 0) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        hr = device.capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (FAILED(hr)) break;
        const std::size_t pendingFrames =
            device.pendingSourceSamples.size() / kChannels;
        if (frames > (std::numeric_limits<std::size_t>::max() / kChannels) - pendingFrames) {
            device.capture->ReleaseBuffer(frames);
            return E_OUTOFMEMORY;
        }
        if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && !data && frames > 0) {
            hr = E_POINTER;
        } else {
            for (UINT32 frame = 0; frame < frames; ++frame) {
                for (UINT32 channel = 0; channel < kChannels; ++channel) {
                    double value = 0.0;
                    if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                        const UINT32 sourceChannel = device.channels == 1
                            ? 0 : (std::min)(channel, device.channels - 1);
                        value = readPcmSample(device, data, frame, sourceChannel);
                    }
                    device.pendingSourceSamples.push_back(value);
                }
            }
        }
        const HRESULT releaseResult = device.capture->ReleaseBuffer(frames);
        if (FAILED(hr)) return hr;
        if (FAILED(releaseResult)) return releaseResult;

        const std::size_t availableFrames =
            device.pendingSourceSamples.size() / kChannels;
        const long double sourceFramesPerOutputFrame =
            static_cast<long double>(device.sampleRate) / kSampleRate;
        while (device.nextSourcePosition + 1.0L < availableFrames) {
            const auto sourceFrame = static_cast<std::size_t>(
                std::floor(device.nextSourcePosition));
            const double fraction = static_cast<double>(
                device.nextSourcePosition - sourceFrame);
            for (std::size_t channel = 0; channel < kChannels; ++channel) {
                const double first =
                    device.pendingSourceSamples[sourceFrame * kChannels + channel];
                const double next =
                    device.pendingSourceSamples[(sourceFrame + 1) * kChannels + channel];
                const double interpolated = first + (next - first) * fraction;
                const long sampleValue = static_cast<long>(
                    std::lround(interpolated * (interpolated < 0 ? 32768.0 : 32767.0)));
                samples.push_back(static_cast<std::int16_t>(
                    std::clamp(sampleValue, -32768L, 32767L)));
            }
            device.nextSourcePosition += sourceFramesPerOutputFrame;
        }

        const auto discardFrames = (std::min)(
            static_cast<std::size_t>(std::floor(device.nextSourcePosition)),
            availableFrames);
        if (discardFrames > 0) {
            const auto discardSamples = discardFrames * kChannels;
            device.pendingSourceSamples.erase(
                device.pendingSourceSamples.begin(),
                device.pendingSourceSamples.begin() + discardSamples);
            device.nextSourcePosition -= discardFrames;
        }
        hr = device.capture->GetNextPacketSize(&packetFrames);
    }
    return hr;
}
}

struct ClipAudioCapture::Impl {
    CaptureDevice system;
    CaptureDevice microphone;
    bool includeMicrophone = false;
    LONGLONG writtenFrames = 0;
    std::chrono::steady_clock::time_point startedAt{};
    std::vector<std::int16_t> systemSamples;
    std::vector<std::int16_t> microphoneSamples;
};

ClipAudioCapture::ClipAudioCapture() : impl_(std::make_unique<Impl>()) {}
ClipAudioCapture::~ClipAudioCapture() { stop(); }

bool ClipAudioCapture::start(bool includeMicrophone, std::string& error) {
    stop();
    impl_->includeMicrophone = includeMicrophone;
    HRESULT hr = openCaptureDevice(eRender, eMultimedia, true, impl_->system);
    if (FAILED(hr)) {
        error = audioCaptureHresult("Opening system audio loopback capture", hr);
        stop();
        return false;
    }
    if (includeMicrophone) {
        hr = openCaptureDevice(eCapture, eCommunications, false, impl_->microphone);
        if (FAILED(hr)) {
            impl_->microphone = {};
            hr = openCaptureDevice(eCapture, eMultimedia, false, impl_->microphone);
        }
        if (FAILED(hr)) {
            error = audioCaptureHresult("Opening microphone capture", hr);
            stop();
            return false;
        }
    }
    hr = impl_->system.client->Start();
    if (SUCCEEDED(hr) && includeMicrophone) hr = impl_->microphone.client->Start();
    if (FAILED(hr)) {
        error = audioCaptureHresult("Starting audio capture", hr);
        stop();
        return false;
    }
    impl_->writtenFrames = 0;
    impl_->startedAt = std::chrono::steady_clock::now();
    impl_->systemSamples.clear();
    impl_->microphoneSamples.clear();
    error.clear();
    return true;
}

bool ClipAudioCapture::writeAvailable(
    IMFSinkWriter* writer, DWORD streamIndex, std::string& error) {
    HRESULT hr = readCapturePacket(impl_->system, impl_->systemSamples);
    if (SUCCEEDED(hr) && impl_->includeMicrophone)
        hr = readCapturePacket(impl_->microphone, impl_->microphoneSamples);
    if (FAILED(hr)) {
        error = audioCaptureHresult("Reading captured audio", hr);
        return false;
    }

    const std::size_t systemFrames = impl_->systemSamples.size() / kChannels;
    const std::size_t microphoneFrames = impl_->microphoneSamples.size() / kChannels;
    const std::size_t capturedFrames = impl_->includeMicrophone
        ? (std::max)(systemFrames, microphoneFrames) : systemFrames;
    if (capturedFrames > kSampleRate) {
        error = "Audio capture fell behind by more than one second.";
        return false;
    }

    const auto elapsedNanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - impl_->startedAt).count();
    const LONGLONG elapsedFrames =
        static_cast<LONGLONG>(elapsedNanoseconds) * kSampleRate / 1000000000LL;
    if (capturedFrames == 0) {
        const LONGLONG silenceFrames = elapsedFrames - impl_->writtenFrames -
            kAudioTimelineToleranceFrames;
        if (silenceFrames <= 0) {
            error.clear();
            return true;
        }
        const std::size_t frameCount = static_cast<std::size_t>(
            (std::min)(silenceFrames, static_cast<LONGLONG>(kSampleRate)));
        std::vector<std::int16_t> silence(frameCount * kChannels, 0);
        const LONGLONG sampleTime = impl_->writtenFrames * 10000000LL / kSampleRate;
        hr = writePcmSample(writer, streamIndex, silence.data(), frameCount, sampleTime);
        if (FAILED(hr)) {
            error = audioCaptureHresult("Writing captured audio silence", hr);
            return false;
        }
        impl_->writtenFrames += static_cast<LONGLONG>(frameCount);
        error.clear();
        return true;
    }

    const std::size_t frameCount = capturedFrames;
    std::vector<std::int16_t> mixed(frameCount * kChannels, 0);
    for (std::size_t frame = 0; frame < frameCount; ++frame) {
        for (std::size_t channel = 0; channel < kChannels; ++channel) {
            const std::size_t sourceIndex = frame * kChannels + channel;
            const bool hasSystem = sourceIndex < impl_->systemSamples.size();
            const bool hasMicrophone =
                impl_->includeMicrophone && sourceIndex < impl_->microphoneSamples.size();
            if (hasSystem && hasMicrophone) {
                const double systemSample =
                    static_cast<double>(impl_->systemSamples[sourceIndex]) / 32768.0;
                const double microphoneSample =
                    static_cast<double>(impl_->microphoneSamples[sourceIndex]) / 32768.0;
                mixed[sourceIndex] = limitAndConvertSample(
                    systemSample + microphoneSample * kMicrophoneGain);
            } else if (hasSystem) {
                mixed[sourceIndex] = impl_->systemSamples[sourceIndex];
            } else if (hasMicrophone) {
                const double microphoneSample =
                    static_cast<double>(impl_->microphoneSamples[sourceIndex]) / 32768.0;
                mixed[sourceIndex] =
                    limitAndConvertSample(microphoneSample * kMicrophoneGain);
            }
        }
    }
    const LONGLONG sampleTime = impl_->writtenFrames * 10000000LL / kSampleRate;
    if (frameCount > 0)
        hr = writePcmSample(writer, streamIndex, mixed.data(), frameCount, sampleTime);
    if (FAILED(hr)) {
        error = audioCaptureHresult("Writing captured audio", hr);
        return false;
    }

    impl_->systemSamples.clear();
    if (impl_->includeMicrophone) {
        impl_->microphoneSamples.clear();
    }
    impl_->writtenFrames += static_cast<LONGLONG>(frameCount);
    error.clear();
    return true;
}

void ClipAudioCapture::stop() {
    if (!impl_) return;
    if (impl_->microphone.client) impl_->microphone.client->Stop();
    if (impl_->system.client) impl_->system.client->Stop();
    impl_->microphone = {};
    impl_->system = {};
    impl_->systemSamples.clear();
    impl_->microphoneSamples.clear();
}

#else

struct ClipAudioCapture::Impl {};

ClipAudioCapture::ClipAudioCapture() : impl_(std::make_unique<Impl>()) {}
ClipAudioCapture::~ClipAudioCapture() = default;
bool ClipAudioCapture::start(bool, std::string& error) {
    error = "Native audio capture is only available on Windows.";
    return false;
}
bool ClipAudioCapture::writeAvailable(void*, unsigned long, std::string& error) {
    error = "Native audio capture is only available on Windows.";
    return false;
}
void ClipAudioCapture::stop() {}

#endif
