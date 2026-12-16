#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "media/MediaPlayer.hpp"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ksmedia.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mmdevapi.lib")

namespace rorno::native {

    namespace {

        constexpr UINT kSampleRate = 48000;
        constexpr UINT kChannels = 2;
        constexpr UINT kBitsPerSample = 16;
        constexpr UINT kBlockAlign = kChannels * (kBitsPerSample / 8);
        constexpr size_t kRingCapacityBytes = kSampleRate * kBlockAlign * 2; // ~2 сек аудио

        long long SteadyMs() {
            using namespace std::chrono;
            return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        }

        std::wstring FormatHr(HRESULT hr) {
            wchar_t buf[32]{};
            swprintf_s(buf, L"0x%08X", static_cast<unsigned int>(hr));
            return buf;
        }

        struct PcmRingBuffer {
            std::mutex mtx;
            std::condition_variable cv;
            std::vector<BYTE> storage;
            size_t readIdx = 0;
            size_t writeIdx = 0;
            size_t usedBytes = 0;

            PcmRingBuffer() : storage(kRingCapacityBytes, 0) {}

            void Reset() {
                std::lock_guard<std::mutex> lock(mtx);
                readIdx = 0;
                writeIdx = 0;
                usedBytes = 0;
            }

            void Write(const BYTE* src, size_t bytes) {
                if (!src || bytes == 0 || storage.empty()) return;
                std::lock_guard<std::mutex> lock(mtx);

                if (bytes >= storage.size()) {
                    src += (bytes - storage.size());
                    bytes = storage.size();
                    readIdx = 0;
                    writeIdx = 0;
                    usedBytes = 0;
                }

                if (usedBytes + bytes > storage.size()) {
                    const size_t overflow = (usedBytes + bytes) - storage.size();
                    readIdx = (readIdx + overflow) % storage.size();
                    usedBytes -= overflow;
                }

                size_t left = bytes;
                while (left > 0) {
                    const size_t part = (std::min)(left, storage.size() - writeIdx);
                    std::memcpy(storage.data() + writeIdx, src, part);
                    writeIdx = (writeIdx + part) % storage.size();
                    src += part;
                    left -= part;
                }

                usedBytes += bytes;
                cv.notify_all();
            }

            size_t Read(BYTE* dst, size_t bytes) {
                if (!dst || bytes == 0 || storage.empty()) return 0;
                std::lock_guard<std::mutex> lock(mtx);

                const size_t toRead = (std::min)(bytes, usedBytes);
                size_t left = toRead;
                while (left > 0) {
                    const size_t part = (std::min)(left, storage.size() - readIdx);
                    std::memcpy(dst, storage.data() + readIdx, part);
                    readIdx = (readIdx + part) % storage.size();
                    dst += part;
                    left -= part;
                }

                usedBytes -= toRead;
                return toRead;
            }
        };

    } // namespace

    struct MediaPlayer::Impl {
        std::wstring mediaPath;
        std::wstring lastError;

        std::atomic<bool> stopRequested{ false };
        std::atomic<bool> isPlaying{ false };
        std::atomic<bool> isLooping{ false };
        std::atomic<bool> isMuted{ false };
        std::atomic<float> volumeLevel{ 1.0f };
        std::atomic<bool> reachedEnd{ false };
        std::atomic<bool> hasVideoStream{ false };
        std::atomic<bool> hasAudioStream{ false };
        std::atomic<double> totalDurationMs{ 0.0 };
        std::atomic<double> currentPosMs{ 0.0 };
        std::atomic<long long> pendingSeekMs{ -1 };

        std::mutex timeMutex;
        double anchorPosMs = 0.0;
        long long anchorTickMs = 0;

        std::mutex videoMutex;
        std::vector<BYTE> latestBgra;
        UINT frameWidth = 0;
        UINT frameHeight = 0;
        unsigned long long producedFrameId = 0;
        unsigned long long consumedFrameId = 0;

        std::mutex openMutex;
        std::condition_variable openCv;
        bool openCompleted = false;
        bool openSucceeded = false;

        PcmRingBuffer pcmQueue;
        std::thread decoderThread;
        std::thread rendererThread;

        double ComputeClockMs() const {
            if (!isPlaying.load()) return anchorPosMs;
            const long long now = SteadyMs();
            const double elapsed = static_cast<double>((std::max)(0LL, now - anchorTickMs));
            const double pos = anchorPosMs + elapsed;
            const double dur = totalDurationMs.load();
            if (dur > 0.0 && pos > dur) return dur;
            return pos;
        }

        void SetClockMs(double ms) {
            std::lock_guard<std::mutex> lock(timeMutex);
            anchorPosMs = (std::max)(0.0, ms);
            anchorTickMs = SteadyMs();
            currentPosMs.store(anchorPosMs);
        }

        void StopWorkers() {
            stopRequested.store(true);
            pcmQueue.cv.notify_all();
            if (decoderThread.joinable()) decoderThread.join();
            if (rendererThread.joinable()) rendererThread.join();
        }

        void AudioWorker();
        void VideoAndDemuxWorker();
    };

    void MediaPlayer::Impl::AudioWorker() {
        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool coInitialized = SUCCEEDED(coHr);

        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* endpoint = nullptr;
        IAudioClient* client = nullptr;
        IAudioRenderClient* render = nullptr;
        UINT32 bufferFrameCount = 0;

        auto releaseAll = [&]() {
            if (render) { render->Release(); render = nullptr; }
            if (client) { client->Stop(); client->Release(); client = nullptr; }
            if (endpoint) { endpoint->Release(); endpoint = nullptr; }
            if (enumerator) { enumerator->Release(); enumerator = nullptr; }
            if (coInitialized) CoUninitialize();
            };

        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) || !enumerator) {
            releaseAll();
            return;
        }
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &endpoint)) || !endpoint) {
            releaseAll();
            return;
        }
        if (FAILED(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
            reinterpret_cast<void**>(&client))) || !client) {
            releaseAll();
            return;
        }

        WAVEFORMATEX pcmFormat{};
        pcmFormat.wFormatTag = WAVE_FORMAT_PCM;
        pcmFormat.nChannels = static_cast<WORD>(kChannels);
        pcmFormat.nSamplesPerSec = kSampleRate;
        pcmFormat.wBitsPerSample = static_cast<WORD>(kBitsPerSample);
        pcmFormat.nBlockAlign = static_cast<WORD>(kBlockAlign);
        pcmFormat.nAvgBytesPerSec = kSampleRate * kBlockAlign;
        pcmFormat.cbSize = 0;

        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, &pcmFormat, nullptr))) {
            releaseAll();
            return;
        }
        if (FAILED(client->GetBufferSize(&bufferFrameCount))) {
            releaseAll();
            return;
        }
        if (FAILED(client->GetService(__uuidof(IAudioRenderClient),
            reinterpret_cast<void**>(&render))) || !render) {
            releaseAll();
            return;
        }
        if (FAILED(client->Start())) {
            releaseAll();
            return;
        }

        std::vector<BYTE> workBuf;
        while (!stopRequested.load()) {
            if (!isPlaying.load()) {
                Sleep(10);
                continue;
            }

            UINT32 paddingFrames = 0;
            if (FAILED(client->GetCurrentPadding(&paddingFrames))) break;

            const UINT32 freeFrames = (bufferFrameCount > paddingFrames) ? (bufferFrameCount - paddingFrames) : 0;
            if (freeFrames == 0) {
                Sleep(5);
                continue;
            }

            BYTE* outData = nullptr;
            if (FAILED(render->GetBuffer(freeFrames, &outData)) || !outData) {
                Sleep(5);
                continue;
            }

            const size_t needBytes = static_cast<size_t>(freeFrames) * kBlockAlign;
            workBuf.assign(needBytes, 0);
            const size_t gotBytes = pcmQueue.Read(workBuf.data(), needBytes);
            if (gotBytes < needBytes) {
                std::memset(workBuf.data() + gotBytes, 0, needBytes - gotBytes);
            }

            const float gain = isMuted.load() ? 0.0f : std::clamp(volumeLevel.load(), 0.0f, 1.0f);
            if (gain < 0.999f) {
                auto* pcm16 = reinterpret_cast<short*>(workBuf.data());
                const size_t sampleCount = needBytes / sizeof(short);
                for (size_t i = 0; i < sampleCount; ++i) {
                    pcm16[i] = static_cast<short>(static_cast<float>(pcm16[i]) * gain);
                }
            }

            std::memcpy(outData, workBuf.data(), needBytes);
            render->ReleaseBuffer(freeFrames, 0);
        }

        releaseAll();
    }

    void MediaPlayer::Impl::VideoAndDemuxWorker() {
        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool coInitialized = SUCCEEDED(coHr);

        IMFSourceReader* sourceReader = nullptr;
        IMFMediaType* outVideoType = nullptr;
        IMFMediaType* outAudioType = nullptr;

        auto finishWithError = [&](const std::wstring& msg) {
            lastError = msg;
            if (outVideoType) { outVideoType->Release(); outVideoType = nullptr; }
            if (outAudioType) { outAudioType->Release(); outAudioType = nullptr; }
            if (sourceReader) { sourceReader->Release(); sourceReader = nullptr; }
            if (coInitialized) CoUninitialize();
            {
                std::lock_guard<std::mutex> lock(openMutex);
                openCompleted = true;
                openSucceeded = false;
            }
            openCv.notify_all();
            };

        HRESULT hr = MFCreateSourceReaderFromURL(mediaPath.c_str(), nullptr, &sourceReader);
        if (FAILED(hr) || !sourceReader) {
            finishWithError(L"Media Foundation не смог открыть файл (" + FormatHr(hr) + L")");
            return;
        }

        sourceReader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);

        PROPVARIANT durationProp{};
        PropVariantInit(&durationProp);
        if (SUCCEEDED(sourceReader->GetPresentationAttribute(
            static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &durationProp))) {
            if (durationProp.vt == VT_UI8) {
                totalDurationMs.store(static_cast<double>(durationProp.uhVal.QuadPart) / 10000.0);
            }
            else if (durationProp.vt == VT_I8) {
                totalDurationMs.store(static_cast<double>(durationProp.hVal.QuadPart) / 10000.0);
            }
        }
        PropVariantClear(&durationProp);

        IMFMediaType* nativeVideo = nullptr;
        if (SUCCEEDED(sourceReader->GetNativeMediaType(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &nativeVideo)) && nativeVideo) {
            UINT32 w = 0, h = 0;
            if (SUCCEEDED(MFGetAttributeSize(nativeVideo, MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
                if (SUCCEEDED(MFCreateMediaType(&outVideoType)) && outVideoType) {
                    outVideoType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                    outVideoType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
                    MFSetAttributeSize(outVideoType, MF_MT_FRAME_SIZE, w, h);
                    if (SUCCEEDED(sourceReader->SetCurrentMediaType(
                        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outVideoType))) {
                        sourceReader->SetStreamSelection(
                            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
                        hasVideoStream.store(true);
                    }
                }
            }
            nativeVideo->Release();
        }

        IMFMediaType* nativeAudio = nullptr;
        if (SUCCEEDED(sourceReader->GetNativeMediaType(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &nativeAudio)) && nativeAudio) {
            if (SUCCEEDED(MFCreateMediaType(&outAudioType)) && outAudioType) {
                outAudioType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                outAudioType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                outAudioType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
                outAudioType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kSampleRate);
                outAudioType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, kBitsPerSample);
                outAudioType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, kBlockAlign);
                outAudioType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kSampleRate * kBlockAlign);
                if (SUCCEEDED(sourceReader->SetCurrentMediaType(
                    static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, outAudioType))) {
                    sourceReader->SetStreamSelection(
                        static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
                    hasAudioStream.store(true);
                }
            }
            nativeAudio->Release();
        }

        if (!hasVideoStream.load() && !hasAudioStream.load()) {
            finishWithError(L"В файле не найдено поддерживаемых видео- или аудиодорожек");
            return;
        }

        {
            std::lock_guard<std::mutex> lock(openMutex);
            openCompleted = true;
            openSucceeded = true;
        }
        openCv.notify_all();

        if (hasAudioStream.load()) {
            rendererThread = std::thread([this]() { AudioWorker(); });
        }

        while (!stopRequested.load()) {
            const long long seekTarget = pendingSeekMs.exchange(-1);
            if (seekTarget >= 0) {
                PROPVARIANT seekProp{};
                seekProp.vt = VT_I8;
                seekProp.hVal.QuadPart = static_cast<LONGLONG>(seekTarget) * 10000LL;
                sourceReader->SetCurrentPosition(GUID_NULL, seekProp);
                pcmQueue.Reset();
                SetClockMs(static_cast<double>(seekTarget));
                reachedEnd.store(false);
            }

            if (!isPlaying.load()) {
                Sleep(5);
                continue;
            }

            const double clockMs = ComputeClockMs();
            currentPosMs.store(clockMs);

            DWORD streamIdx = 0;
            DWORD streamFlags = 0;
            LONGLONG pts100Ns = 0;
            IMFSample* sample = nullptr;
            hr = sourceReader->ReadSample(
                static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &streamIdx, &streamFlags, &pts100Ns, &sample);

            if (FAILED(hr)) {
                lastError = L"Ошибка чтения медиапотока (" + FormatHr(hr) + L")";
                break;
            }

            if (streamFlags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (sample) sample->Release();
                if (isLooping.load()) {
                    PROPVARIANT rewindProp{};
                    rewindProp.vt = VT_I8;
                    rewindProp.hVal.QuadPart = 0;
                    sourceReader->SetCurrentPosition(GUID_NULL, rewindProp);
                    pcmQueue.Reset();
                    SetClockMs(0.0);
                    continue;
                }
                reachedEnd.store(true);
                isPlaying.store(false);
                currentPosMs.store(totalDurationMs.load());
                break;
            }

            if (!sample) continue;

            const double sampleMs = static_cast<double>(pts100Ns) / 10000.0;

            if (streamIdx == static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM)) {
                if (sampleMs > clockMs + 30.0) {
                    sample->Release();
                    Sleep(4);
                    continue;
                }
                if (sampleMs < clockMs - 400.0) {
                    sample->Release();
                    continue;
                }
            }

            IMFMediaBuffer* mediaBuf = nullptr;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&mediaBuf)) && mediaBuf) {
                BYTE* rawPtr = nullptr;
                DWORD rawLen = 0;
                if (SUCCEEDED(mediaBuf->Lock(&rawPtr, nullptr, &rawLen)) && rawPtr) {
                    if (streamIdx == static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM) && hasVideoStream.load()) {
                        IMFMediaType* activeType = nullptr;
                        UINT32 w = 0, h = 0;
                        LONG stride = 0;
                        if (SUCCEEDED(sourceReader->GetCurrentMediaType(
                            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &activeType)) && activeType) {
                            MFGetAttributeSize(activeType, MF_MT_FRAME_SIZE, &w, &h);
                            if (FAILED(activeType->GetUINT32(MF_MT_DEFAULT_STRIDE, reinterpret_cast<UINT32*>(&stride)))) {
                                stride = static_cast<LONG>(w * 4);
                            }
                            activeType->Release();
                        }

                        if (w > 0 && h > 0) {
                            const size_t rowBytes = static_cast<size_t>(w) * 4;
                            const size_t absStride = static_cast<size_t>(stride < 0 ? -stride : stride);
                            if (absStride >= rowBytes && rawLen >= absStride * h) {
                                std::vector<BYTE> bgraOut(rowBytes * h);
                                for (UINT32 y = 0; y < h; ++y) {
                                    const UINT32 srcY = (stride < 0) ? (h - 1 - y) : y;
                                    const BYTE* srcRow = rawPtr + static_cast<size_t>(srcY) * absStride;
                                    BYTE* dstRow = bgraOut.data() + static_cast<size_t>(y) * rowBytes;
                                    std::memcpy(dstRow, srcRow, rowBytes);
                                    for (UINT32 x = 0; x < w; ++x) {
                                        dstRow[x * 4 + 3] = 0xFF;
                                    }
                                }
                                {
                                    std::lock_guard<std::mutex> lock(videoMutex);
                                    latestBgra.swap(bgraOut);
                                    frameWidth = w;
                                    frameHeight = h;
                                    ++producedFrameId;
                                }
                            }
                        }
                    }
                    else if (streamIdx == static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM) && hasAudioStream.load()) {
                        pcmQueue.Write(rawPtr, rawLen);
                    }
                    mediaBuf->Unlock();
                }
                mediaBuf->Release();
            }
            sample->Release();
        }

        if (outVideoType) outVideoType->Release();
        if (outAudioType) outAudioType->Release();
        if (sourceReader) sourceReader->Release();
        if (coInitialized) CoUninitialize();
    }

    MediaPlayer::MediaPlayer() : m_impl(new Impl()) {}

    MediaPlayer::~MediaPlayer() {
        Close();
        delete m_impl;
        m_impl = nullptr;
    }

    bool MediaPlayer::Open(const std::wstring& localPath, std::wstring& outError) {
        Close();
        if (localPath.empty()) {
            outError = L"Пустой путь к медиафайлу";
            return false;
        }
        if (GetFileAttributesW(localPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
            outError = L"Файл не найден: " + localPath;
            return false;
        }

        const HRESULT mfHr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
        if (FAILED(mfHr)) {
            outError = L"Не удалось инициализировать Media Foundation (" + FormatHr(mfHr) + L")";
            return false;
        }

        m_impl->mediaPath = localPath;
        m_impl->lastError.clear();
        m_impl->stopRequested.store(false);
        m_impl->isPlaying.store(false);
        m_impl->reachedEnd.store(false);
        m_impl->hasVideoStream.store(false);
        m_impl->hasAudioStream.store(false);
        m_impl->totalDurationMs.store(0.0);
        m_impl->currentPosMs.store(0.0);
        m_impl->pendingSeekMs.store(-1);
        m_impl->anchorPosMs = 0.0;
        m_impl->anchorTickMs = SteadyMs();

        {
            std::lock_guard<std::mutex> lock(m_impl->videoMutex);
            m_impl->latestBgra.clear();
            m_impl->frameWidth = 0;
            m_impl->frameHeight = 0;
            m_impl->producedFrameId = 0;
            m_impl->consumedFrameId = 0;
        }

        m_impl->pcmQueue.Reset();

        {
            std::lock_guard<std::mutex> lock(m_impl->openMutex);
            m_impl->openCompleted = false;
            m_impl->openSucceeded = false;
        }

        m_impl->decoderThread = std::thread([this]() { m_impl->VideoAndDemuxWorker(); });

        {
            std::unique_lock<std::mutex> lock(m_impl->openMutex);
            m_impl->openCv.wait_for(lock, std::chrono::seconds(15), [this]() { return m_impl->openCompleted; });
            if (!m_impl->openCompleted) {
                m_impl->stopRequested.store(true);
                lock.unlock();
                if (m_impl->decoderThread.joinable()) m_impl->decoderThread.join();
                MFShutdown();
                outError = L"Таймаут открытия медиафайла";
                return false;
            }
            if (!m_impl->openSucceeded) {
                lock.unlock();
                if (m_impl->decoderThread.joinable()) m_impl->decoderThread.join();
                MFShutdown();
                outError = m_impl->lastError.empty() ? L"Не удалось открыть медиафайл" : m_impl->lastError;
                return false;
            }
        }

        m_impl->isPlaying.store(true);
        m_impl->anchorTickMs = SteadyMs();
        return true;
    }

    void MediaPlayer::Close() {
        if (!m_impl) return;
        const bool hadThreads = m_impl->decoderThread.joinable() || m_impl->rendererThread.joinable();
        m_impl->isPlaying.store(false);
        m_impl->StopWorkers();
        if (hadThreads) {
            MFShutdown();
        }
        {
            std::lock_guard<std::mutex> lock(m_impl->videoMutex);
            m_impl->latestBgra.clear();
            m_impl->frameWidth = 0;
            m_impl->frameHeight = 0;
        }
        m_impl->pcmQueue.Reset();
        m_impl->hasVideoStream.store(false);
        m_impl->hasAudioStream.store(false);
        m_impl->totalDurationMs.store(0.0);
        m_impl->currentPosMs.store(0.0);
        m_impl->reachedEnd.store(false);
    }

    void MediaPlayer::Play() {
        if (!m_impl) return;
        if (m_impl->reachedEnd.load()) {
            m_impl->pendingSeekMs.store(0);
            m_impl->reachedEnd.store(false);
        }
        if (!m_impl->isPlaying.load()) {
            m_impl->anchorTickMs = SteadyMs();
            m_impl->isPlaying.store(true);
        }
    }

    void MediaPlayer::Pause() {
        if (!m_impl) return;
        if (m_impl->isPlaying.load()) {
            m_impl->anchorPosMs = m_impl->ComputeClockMs();
            m_impl->isPlaying.store(false);
        }
    }

    void MediaPlayer::TogglePlay() {
        if (!m_impl) return;
        if (m_impl->isPlaying.load()) Pause();
        else Play();
    }

    void MediaPlayer::Seek(double ms) {
        if (!m_impl) return;
        const double dur = m_impl->totalDurationMs.load();
        double target = (std::max)(0.0, ms);
        if (dur > 0.0) target = (std::min)(target, dur);
        m_impl->SetClockMs(target);
        m_impl->pendingSeekMs.store(static_cast<long long>(target));
        m_impl->reachedEnd.store(false);
    }

    void MediaPlayer::SetVolume(float volume01) {
        if (!m_impl) return;
        m_impl->volumeLevel.store(std::clamp(volume01, 0.0f, 1.0f));
    }

    void MediaPlayer::SetMuted(bool muted) {
        if (!m_impl) return;
        m_impl->isMuted.store(muted);
    }

    void MediaPlayer::SetLoop(bool loop) {
        if (!m_impl) return;
        m_impl->isLooping.store(loop);
    }

    bool MediaPlayer::IsPlaying() const { return m_impl && m_impl->isPlaying.load(); }
    bool MediaPlayer::IsLoop() const { return m_impl && m_impl->isLooping.load(); }
    bool MediaPlayer::IsMuted() const { return m_impl && m_impl->isMuted.load(); }
    float MediaPlayer::Volume() const { return m_impl ? m_impl->volumeLevel.load() : 1.0f; }
    bool MediaPlayer::HasVideo() const { return m_impl && m_impl->hasVideoStream.load(); }
    bool MediaPlayer::HasAudio() const { return m_impl && m_impl->hasAudioStream.load(); }
    double MediaPlayer::DurationMs() const { return m_impl ? m_impl->totalDurationMs.load() : 0.0; }
    double MediaPlayer::PositionMs() const { return m_impl ? m_impl->ComputeClockMs() : 0.0; }
    bool MediaPlayer::IsEnded() const { return m_impl && m_impl->reachedEnd.load(); }
    std::wstring MediaPlayer::LastError() const { return m_impl ? m_impl->lastError : std::wstring(); }

    bool MediaPlayer::TakeFrame(std::vector<BYTE>& outBgra, UINT& outWidth, UINT& outHeight, unsigned long long& outSerial) {
        if (!m_impl) return false;
        std::lock_guard<std::mutex> lock(m_impl->videoMutex);
        if (m_impl->producedFrameId == m_impl->consumedFrameId || m_impl->latestBgra.empty()) return false;
        outBgra = m_impl->latestBgra;
        outWidth = m_impl->frameWidth;
        outHeight = m_impl->frameHeight;
        outSerial = m_impl->producedFrameId;
        m_impl->consumedFrameId = m_impl->producedFrameId;
        return true;
    }

} // namespace rorno::native
