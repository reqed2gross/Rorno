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

        constexpr UINT kAudioSampleRate = 48000;
        constexpr UINT kAudioChannels = 2;
        constexpr UINT kAudioBitsPerSample = 16;
        constexpr UINT kAudioBlockAlign = kAudioChannels * (kAudioBitsPerSample / 8);
        constexpr size_t kAudioRingBytes = kAudioSampleRate * kAudioBlockAlign * 2; // ~2 секунды

        long long NowMs() {
            using namespace std::chrono;
            return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        }

        std::wstring HrToText(HRESULT hr) {
            wchar_t buf[32]{};
            swprintf(buf, 32, L"0x%08X", static_cast<unsigned int>(hr));
            return buf;
        }

        struct AudioRing {
            std::mutex mtx;
            std::condition_variable cv;
            std::vector<BYTE> data;
            size_t readPos = 0;
            size_t writePos = 0;
            size_t size = 0;

            AudioRing() : data(kAudioRingBytes, 0) {}

            void Clear() {
                std::lock_guard<std::mutex> lock(mtx);
                readPos = writePos = size = 0;
            }

            void Push(const BYTE* src, size_t bytes) {
                if (!src || bytes == 0) return;
                std::lock_guard<std::mutex> lock(mtx);
                // Если буфер переполнен — отбрасываем самые старые данные, чтобы не отставать от видео.
                if (bytes >= data.size()) {
                    src += (bytes - data.size());
                    bytes = data.size();
                    readPos = writePos = size = 0;
                }
                if (size + bytes > data.size()) {
                    const size_t drop = size + bytes - data.size();
                    readPos = (readPos + drop) % data.size();
                    size -= drop;
                }
                size_t remaining = bytes;
                while (remaining > 0) {
                    const size_t chunk = (std::min)(remaining, data.size() - writePos);
                    memcpy(data.data() + writePos, src, chunk);
                    writePos = (writePos + chunk) % data.size();
                    src += chunk;
                    remaining -= chunk;
                }
                size += bytes;
                cv.notify_all();
            }

            size_t Pop(BYTE* dst, size_t bytes) {
                std::lock_guard<std::mutex> lock(mtx);
                const size_t take = (std::min)(bytes, size);
                size_t remaining = take;
                while (remaining > 0) {
                    const size_t chunk = (std::min)(remaining, data.size() - readPos);
                    memcpy(dst, data.data() + readPos, chunk);
                    readPos = (readPos + chunk) % data.size();
                    dst += chunk;
                    remaining -= chunk;
                }
                size -= take;
                return take;
            }
        };

    } // namespace

    struct MediaPlayer::Impl {
        std::wstring path;
        std::wstring error;

        std::atomic<bool> stopFlag{ false };
        std::atomic<bool> playing{ false };
        std::atomic<bool> loop{ false };
        std::atomic<bool> muted{ false };
        std::atomic<float> volume{ 1.0f };
        std::atomic<bool> ended{ false };
        std::atomic<bool> hasVideo{ false };
        std::atomic<bool> hasAudio{ false };
        std::atomic<double> durationMs{ 0.0 };
        std::atomic<double> positionMs{ 0.0 };
        std::atomic<long long> seekRequestMs{ -1 };

        std::mutex clockMtx;
        double basePositionMs = 0.0;
        long long playStartTick = 0;

        std::mutex frameMtx;
        std::vector<BYTE> frameBgra;
        UINT frameW = 0;
        UINT frameH = 0;
        unsigned long long frameSerial = 0;
        unsigned long long frameTakenSerial = 0;

        std::mutex initMtx;
        std::condition_variable initCv;
        bool initDone = false;
        bool initOk = false;

        AudioRing ring;
        std::thread decodeThread;
        std::thread audioThread;

        double CurrentPositionMs() const {
            if (!playing.load()) return basePositionMs;
            const long long now = NowMs();
            const double pos = basePositionMs + static_cast<double>(now - playStartTick);
            const double dur = durationMs.load();
            if (dur > 0.0 && pos > dur) return dur;
            return pos;
        }

        void SetPositionBase(double ms) {
            std::lock_guard<std::mutex> lock(clockMtx);
            basePositionMs = (std::max)(0.0, ms);
            playStartTick = NowMs();
            positionMs.store(basePositionMs);
        }

        void DecodeLoop();
        void AudioLoop();
        void ShutdownThreads();
    };

    void MediaPlayer::Impl::ShutdownThreads() {
        stopFlag.store(true);
        ring.cv.notify_all();
        if (decodeThread.joinable()) decodeThread.join();
        if (audioThread.joinable()) audioThread.join();
    }

    void MediaPlayer::Impl::AudioLoop() {
        const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInit = SUCCEEDED(comHr);

        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* audioClient = nullptr;
        IAudioRenderClient* renderClient = nullptr;
        WAVEFORMATEX* mixFormat = nullptr;
        UINT bufferFrames = 0;

        auto cleanup = [&]() {
            if (renderClient) { renderClient->Release(); renderClient = nullptr; }
            if (audioClient) { audioClient->Stop(); audioClient->Release(); audioClient = nullptr; }
            if (mixFormat) { CoTaskMemFree(mixFormat); mixFormat = nullptr; }
            if (device) { device->Release(); device = nullptr; }
            if (enumerator) { enumerator->Release(); enumerator = nullptr; }
            if (comInit) CoUninitialize();
            };

        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) || !enumerator) {
            cleanup();
            return;
        }
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
            cleanup();
            return;
        }
        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
            reinterpret_cast<void**>(&audioClient))) || !audioClient) {
            cleanup();
            return;
        }

        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = static_cast<WORD>(kAudioChannels);
        fmt.nSamplesPerSec = kAudioSampleRate;
        fmt.wBitsPerSample = static_cast<WORD>(kAudioBitsPerSample);
        fmt.nBlockAlign = static_cast<WORD>(kAudioBlockAlign);
        fmt.nAvgBytesPerSec = kAudioSampleRate * kAudioBlockAlign;
        fmt.cbSize = 0;

        if (FAILED(audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, &fmt, nullptr))) {
            cleanup();
            return;
        }
        if (FAILED(audioClient->GetBufferSize(&bufferFrames))) {
            cleanup();
            return;
        }
        if (FAILED(audioClient->GetService(__uuidof(IAudioRenderClient),
            reinterpret_cast<void**>(&renderClient))) || !renderClient) {
            cleanup();
            return;
        }
        if (FAILED(audioClient->Start())) {
            cleanup();
            return;
        }

        std::vector<BYTE> temp;
        while (!stopFlag.load()) {
            if (!playing.load()) {
                Sleep(10);
                continue;
            }
            UINT padding = 0;
            if (FAILED(audioClient->GetCurrentPadding(&padding))) break;
            const UINT avail = (bufferFrames > padding) ? (bufferFrames - padding) : 0;
            if (avail == 0) {
                Sleep(5);
                continue;
            }
            BYTE* buffer = nullptr;
            if (FAILED(renderClient->GetBuffer(avail, &buffer)) || !buffer) {
                Sleep(5);
                continue;
            }
            const size_t bytes = static_cast<size_t>(avail) * kAudioBlockAlign;
            temp.assign(bytes, 0);
            const size_t got = ring.Pop(temp.data(), bytes);
            if (got < bytes) {
                memset(temp.data() + got, 0, bytes - got);
            }
            const float vol = muted.load() ? 0.0f : std::clamp(volume.load(), 0.0f, 1.0f);
            if (vol < 0.999f) {
                auto* samples = reinterpret_cast<short*>(temp.data());
                const size_t count = bytes / sizeof(short);
                for (size_t i = 0; i < count; ++i) {
                    samples[i] = static_cast<short>(static_cast<float>(samples[i]) * vol);
                }
            }
            memcpy(buffer, temp.data(), bytes);
            renderClient->ReleaseBuffer(avail, 0);
        }

        cleanup();
    }

    void MediaPlayer::Impl::DecodeLoop() {
        const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInit = SUCCEEDED(comHr);

        IMFSourceReader* reader = nullptr;
        IMFMediaType* videoType = nullptr;
        IMFMediaType* audioType = nullptr;

        auto failInit = [&](const std::wstring& msg) {
            error = msg;
            if (videoType) { videoType->Release(); videoType = nullptr; }
            if (audioType) { audioType->Release(); audioType = nullptr; }
            if (reader) { reader->Release(); reader = nullptr; }
            if (comInit) CoUninitialize();
            {
                std::lock_guard<std::mutex> lock(initMtx);
                initDone = true;
                initOk = false;
            }
            initCv.notify_all();
            };

        HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
        if (FAILED(hr) || !reader) {
            failInit(L"Media Foundation не смог открыть файл (" + HrToText(hr) + L")");
            return;
        }

        // Отключаем неиспользуемые потоки.
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);

        // Длительность.
        PROPVARIANT varDuration{};
        PropVariantInit(&varDuration);
        if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &varDuration))) {
            if (varDuration.vt == VT_UI8) {
                durationMs.store(static_cast<double>(varDuration.uhVal.QuadPart) / 10000.0);
            }
            else if (varDuration.vt == VT_I8) {
                durationMs.store(static_cast<double>(varDuration.hVal.QuadPart) / 10000.0);
            }
        }
        PropVariantClear(&varDuration);

        // Видеопоток.
        IMFMediaType* nativeVideo = nullptr;
        if (SUCCEEDED(reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &nativeVideo)) && nativeVideo) {
            UINT32 vw = 0, vh = 0;
            if (SUCCEEDED(MFGetAttributeSize(nativeVideo, MF_MT_FRAME_SIZE, &vw, &vh)) && vw > 0 && vh > 0) {
                if (SUCCEEDED(MFCreateMediaType(&videoType)) && videoType) {
                    videoType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                    videoType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
                    MFSetAttributeSize(videoType, MF_MT_FRAME_SIZE, vw, vh);
                    if (SUCCEEDED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, videoType))) {
                        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
                        hasVideo.store(true);
                    }
                }
            }
            nativeVideo->Release();
        }

        // Аудиопоток.
        IMFMediaType* nativeAudio = nullptr;
        if (SUCCEEDED(reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &nativeAudio)) && nativeAudio) {
            if (SUCCEEDED(MFCreateMediaType(&audioType)) && audioType) {
                audioType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                audioType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                audioType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kAudioChannels);
                audioType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kAudioSampleRate);
                audioType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, kAudioBitsPerSample);
                audioType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, kAudioBlockAlign);
                audioType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kAudioSampleRate * kAudioBlockAlign);
                if (SUCCEEDED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, audioType))) {
                    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
                    hasAudio.store(true);
                }
            }
            nativeAudio->Release();
        }

        if (!hasVideo.load() && !hasAudio.load()) {
            failInit(L"В файле не найдено поддерживаемых видео- или аудиодорожек");
            return;
        }

        {
            std::lock_guard<std::mutex> lock(initMtx);
            initDone = true;
            initOk = true;
        }
        initCv.notify_all();

        if (hasAudio.load()) {
            audioThread = std::thread([this]() { AudioLoop(); });
        }

        std::vector<BYTE> rowScratch;
        while (!stopFlag.load()) {
            // Обработка перемотки.
            const long long seekTo = seekRequestMs.exchange(-1);
            if (seekTo >= 0) {
                PROPVARIANT varSeek{};
                varSeek.vt = VT_I8;
                varSeek.hVal.QuadPart = static_cast<LONGLONG>(seekTo) * 10000LL;
                reader->SetCurrentPosition(GUID_NULL, varSeek);
                ring.Clear();
                SetPositionBase(static_cast<double>(seekTo));
                ended.store(false);
            }

            if (!playing.load()) {
                Sleep(5);
                continue;
            }

            const double pos = CurrentPositionMs();
            positionMs.store(pos);

            DWORD streamIndex = 0;
            DWORD flags = 0;
            LONGLONG timestamp = 0;
            IMFSample* sample = nullptr;
            hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &streamIndex, &flags, &timestamp, &sample);

            if (FAILED(hr)) {
                error = L"Ошибка чтения медиапотока (" + HrToText(hr) + L")";
                break;
            }

            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (sample) sample->Release();
                if (loop.load()) {
                    PROPVARIANT varSeek{};
                    varSeek.vt = VT_I8;
                    varSeek.hVal.QuadPart = 0;
                    reader->SetCurrentPosition(GUID_NULL, varSeek);
                    ring.Clear();
                    SetPositionBase(0.0);
                    continue;
                }
                ended.store(true);
                playing.store(false);
                positionMs.store(durationMs.load());
                break;
            }

            if (!sample) continue;

            const double sampleMs = static_cast<double>(timestamp) / 10000.0;

            // Синхронизация видео с часами воспроизведения.
            if (streamIndex == static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM)) {
                if (sampleMs > pos + 30.0) {
                    sample->Release();
                    Sleep(4);
                    continue;
                }
                if (sampleMs < pos - 400.0) {
                    sample->Release();
                    continue;
                }
            }

            IMFMediaBuffer* buffer = nullptr;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && buffer) {
                BYTE* data = nullptr;
                DWORD length = 0;
                if (SUCCEEDED(buffer->Lock(&data, nullptr, &length)) && data) {
                    if (streamIndex == static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM) && hasVideo.load()) {
                        IMFMediaType* curType = nullptr;
                        UINT32 vw = 0, vh = 0;
                        LONG stride = 0;
                        if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &curType)) && curType) {
                            MFGetAttributeSize(curType, MF_MT_FRAME_SIZE, &vw, &vh);
                            if (FAILED(curType->GetUINT32(MF_MT_DEFAULT_STRIDE, reinterpret_cast<UINT32*>(&stride)))) {
                                stride = static_cast<LONG>(vw * 4);
                            }
                            curType->Release();
                        }
                        if (vw > 0 && vh > 0) {
                            const size_t rowBytes = static_cast<size_t>(vw) * 4;
                            const size_t absStride = static_cast<size_t>(stride < 0 ? -stride : stride);
                            if (absStride >= rowBytes && length >= absStride * vh) {
                                std::vector<BYTE> bgra(rowBytes * vh);
                                for (UINT32 y = 0; y < vh; ++y) {
                                    const UINT32 srcRow = (stride < 0) ? (vh - 1 - y) : y;
                                    const BYTE* src = data + static_cast<size_t>(srcRow) * absStride;
                                    BYTE* dst = bgra.data() + static_cast<size_t>(y) * rowBytes;
                                    memcpy(dst, src, rowBytes);
                                    // RGB32 от MF — это BGRX; выставляем непрозрачную альфу.
                                    for (UINT32 x = 0; x < vw; ++x) {
                                        dst[x * 4 + 3] = 0xFF;
                                    }
                                }
                                {
                                    std::lock_guard<std::mutex> lock(frameMtx);
                                    frameBgra.swap(bgra);
                                    frameW = vw;
                                    frameH = vh;
                                    ++frameSerial;
                                }
                            }
                        }
                    }
                    else if (streamIndex == static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM) && hasAudio.load()) {
                        ring.Push(data, length);
                    }
                    buffer->Unlock();
                }
                buffer->Release();
            }
            sample->Release();
        }

        if (videoType) videoType->Release();
        if (audioType) audioType->Release();
        if (reader) reader->Release();
        if (comInit) CoUninitialize();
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
            outError = L"Не удалось инициализировать Media Foundation (" + HrToText(mfHr) + L")";
            return false;
        }

        m_impl->path = localPath;
        m_impl->error.clear();
        m_impl->stopFlag.store(false);
        m_impl->playing.store(false);
        m_impl->ended.store(false);
        m_impl->hasVideo.store(false);
        m_impl->hasAudio.store(false);
        m_impl->durationMs.store(0.0);
        m_impl->positionMs.store(0.0);
        m_impl->seekRequestMs.store(-1);
        m_impl->basePositionMs = 0.0;
        m_impl->playStartTick = NowMs();
        m_impl->frameBgra.clear();
        m_impl->frameW = 0;
        m_impl->frameH = 0;
        m_impl->frameSerial = 0;
        m_impl->frameTakenSerial = 0;
        m_impl->ring.Clear();
        {
            std::lock_guard<std::mutex> lock(m_impl->initMtx);
            m_impl->initDone = false;
            m_impl->initOk = false;
        }

        m_impl->decodeThread = std::thread([this]() { m_impl->DecodeLoop(); });

        {
            std::unique_lock<std::mutex> lock(m_impl->initMtx);
            m_impl->initCv.wait_for(lock, std::chrono::seconds(15), [this]() { return m_impl->initDone; });
            if (!m_impl->initDone) {
                m_impl->stopFlag.store(true);
                lock.unlock();
                if (m_impl->decodeThread.joinable()) m_impl->decodeThread.join();
                MFShutdown();
                outError = L"Таймаут открытия медиафайла";
                return false;
            }
            if (!m_impl->initOk) {
                lock.unlock();
                if (m_impl->decodeThread.joinable()) m_impl->decodeThread.join();
                MFShutdown();
                outError = m_impl->error.empty() ? L"Не удалось открыть медиафайл" : m_impl->error;
                return false;
            }
        }

        m_impl->playing.store(true);
        m_impl->playStartTick = NowMs();
        return true;
    }

    void MediaPlayer::Close() {
        if (!m_impl) return;
        const bool wasOpen = m_impl->decodeThread.joinable() || m_impl->audioThread.joinable();
        m_impl->playing.store(false);
        m_impl->ShutdownThreads();
        if (wasOpen) {
            MFShutdown();
        }
        m_impl->frameBgra.clear();
        m_impl->frameW = 0;
        m_impl->frameH = 0;
        m_impl->ring.Clear();
        m_impl->hasVideo.store(false);
        m_impl->hasAudio.store(false);
        m_impl->durationMs.store(0.0);
        m_impl->positionMs.store(0.0);
        m_impl->ended.store(false);
    }

    void MediaPlayer::Play() {
        if (!m_impl) return;
        if (m_impl->ended.load()) {
            m_impl->seekRequestMs.store(0);
            m_impl->ended.store(false);
        }
        if (!m_impl->playing.load()) {
            m_impl->playStartTick = NowMs();
            m_impl->playing.store(true);
        }
    }

    void MediaPlayer::Pause() {
        if (!m_impl) return;
        if (m_impl->playing.load()) {
            m_impl->basePositionMs = m_impl->CurrentPositionMs();
            m_impl->playing.store(false);
        }
    }

    void MediaPlayer::TogglePlay() {
        if (!m_impl) return;
        if (m_impl->playing.load()) Pause();
        else Play();
    }

    void MediaPlayer::Seek(double ms) {
        if (!m_impl) return;
        const double dur = m_impl->durationMs.load();
        double target = (std::max)(0.0, ms);
        if (dur > 0.0) target = (std::min)(target, dur);
        m_impl->SetPositionBase(target);
        m_impl->seekRequestMs.store(static_cast<long long>(target));
        m_impl->ended.store(false);
    }

    void MediaPlayer::SetVolume(float volume01) {
        if (!m_impl) return;
        m_impl->volume.store(std::clamp(volume01, 0.0f, 1.0f));
    }

    void MediaPlayer::SetMuted(bool muted) {
        if (!m_impl) return;
        m_impl->muted.store(muted);
    }

    void MediaPlayer::SetLoop(bool loop) {
        if (!m_impl) return;
        m_impl->loop.store(loop);
    }

    bool MediaPlayer::IsPlaying() const { return m_impl && m_impl->playing.load(); }
    bool MediaPlayer::IsLoop() const { return m_impl && m_impl->loop.load(); }
    bool MediaPlayer::IsMuted() const { return m_impl && m_impl->muted.load(); }
    float MediaPlayer::Volume() const { return m_impl ? m_impl->volume.load() : 1.0f; }
    bool MediaPlayer::HasVideo() const { return m_impl && m_impl->hasVideo.load(); }
    bool MediaPlayer::HasAudio() const { return m_impl && m_impl->hasAudio.load(); }
    double MediaPlayer::DurationMs() const { return m_impl ? m_impl->durationMs.load() : 0.0; }
    double MediaPlayer::PositionMs() const { return m_impl ? m_impl->CurrentPositionMs() : 0.0; }
    bool MediaPlayer::IsEnded() const { return m_impl && m_impl->ended.load(); }
    std::wstring MediaPlayer::LastError() const { return m_impl ? m_impl->error : std::wstring(); }

    bool MediaPlayer::TakeFrame(std::vector<BYTE>& outBgra, UINT& outWidth, UINT& outHeight, unsigned long long& outSerial) {
        if (!m_impl) return false;
        std::lock_guard<std::mutex> lock(m_impl->frameMtx);
        if (m_impl->frameSerial == m_impl->frameTakenSerial || m_impl->frameBgra.empty()) return false;
        outBgra = m_impl->frameBgra;
        outWidth = m_impl->frameW;
        outHeight = m_impl->frameH;
        outSerial = m_impl->frameSerial;
        m_impl->frameTakenSerial = m_impl->frameSerial;
        return true;
    }

} // namespace rorno::native