// ============================================================================
// UiverseMediaPlayerWin32.cpp
// Нативный C++ (MSVC), Win32 + Direct2D + DirectWrite + WIC + Media Foundation + WASAPI
//
// Использованные дизайн-концепты UI с Uiverse.io (лицензия MIT):
//  - Переключатель темы: Uiverse by JaydipPrajapati1910 (splendid-panda-57, MIT)
//  - Поле поиска с кнопкой сброса: Uiverse by satyamchaudharydev (plastic-bobcat-37, MIT)
//  - Оверлей загрузчика (12 лучей): Uiverse by david-mohseni (yellow-cat-24, MIT)
//  - Слайдер громкости и значок динамика: Uiverse by Galahhad (happy-dodo-17, MIT)
//  - Радио-навигация из 4 иконок: Uiverse by asgardOP (great-badger-21, MIT)
//  - Меню настроек (Public profile, Account, Appearance, Notifications): Uiverse by reglobby (red-mayfly-78, MIT)
//  - Кнопка скачивания/экспорта: Uiverse by vinodjangid07 (clever-bird-35, MIT)
//  - Кнопка-сердце: Uiverse by LilaRest (lazy-lionfish-12, MIT)
//  - Кнопка «Like»: Uiverse by LilaRest (loud-walrus-26, MIT)
//  - Переключатели Expand/Compress, SVG (#ffeb49) и Mute/Voice (keyframes-fill): Uiverse MIT
// ============================================================================

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <objbase.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shlwapi.lib")

namespace {

    constexpr UINT_PTR kAnimTimerId = 1;
    constexpr UINT_PTR kMediaTimerId = 2;
    constexpr float kPi = 3.14159265358979323846f;

    template <typename T>
    void SafeRelease(T*& ptr) {
        if (ptr != nullptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }

    template <typename T>
    class ComPtr {
    public:
        ComPtr() noexcept = default;
        explicit ComPtr(T* p) noexcept : ptr_(p) {}
        ComPtr(const ComPtr& other) noexcept : ptr_(other.ptr_) {
            if (ptr_) ptr_->AddRef();
        }
        ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) {
            other.ptr_ = nullptr;
        }
        ~ComPtr() { reset(); }

        ComPtr& operator=(const ComPtr& other) noexcept {
            if (this != &other) {
                reset();
                ptr_ = other.ptr_;
                if (ptr_) ptr_->AddRef();
            }
            return *this;
        }
        ComPtr& operator=(ComPtr&& other) noexcept {
            if (this != &other) {
                reset();
                ptr_ = other.ptr_;
                other.ptr_ = nullptr;
            }
            return *this;
        }

        void reset(T* p = nullptr) noexcept {
            if (ptr_) {
                ptr_->Release();
                ptr_ = nullptr;
            }
            ptr_ = p;
        }

        T* get() const noexcept { return ptr_; }
        T* operator->() const noexcept { return ptr_; }
        T** put() noexcept { reset(); return &ptr_; }
        T* detach() noexcept { T* tmp = ptr_; ptr_ = nullptr; return tmp; }
        explicit operator bool() const noexcept { return ptr_ != nullptr; }

    private:
        T* ptr_ = nullptr;
    };

    void FillRoundRectPtr(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float rx, float ry, ID2D1Brush* brush) {
        if (!rt || !brush) return;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, rx, ry);
        rt->FillRoundedRectangle(&rr, brush);
    }

    void DrawRoundRectPtr(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, float rx, float ry, ID2D1Brush* brush, float strokeW) {
        if (!rt || !brush) return;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, rx, ry);
        rt->DrawRoundedRectangle(&rr, brush, strokeW);
    }

    // Эмуляция CSS keyframes-fill (0% -> scale(0), 50% -> scale(1.2), 100% -> scale(1.0))
    float EvalScaleKeyframesFill(float progress01) {
        const float t = std::clamp(progress01, 0.0f, 1.0f);
        if (t <= 0.0f) return 1.0f;
        if (t < 0.5f) {
            const float u = t / 0.5f;
            return 1.2f * u;
        }
        const float u = (t - 0.5f) / 0.5f;
        return 1.2f - 0.2f * u;
    }

    // Эмуляция CSS keyframes-fill с поворотом (-10deg на 50%)
    float EvalRotateDegKeyframesFill(float progress01) {
        const float t = std::clamp(progress01, 0.0f, 1.0f);
        if (t <= 0.0f) return 0.0f;
        if (t < 0.5f) {
            const float u = t / 0.5f;
            return -10.0f * u;
        }
        const float u = (t - 0.5f) / 0.5f;
        return -10.0f * (1.0f - u);
    }

    // ============================================================================
    // Перечисления состояний плеера и UI
    // ============================================================================

    enum class PlayerState : int {
        Idle = 0,
        Waiting = 1,
        CanPlay = 2,
        Playing = 3,
        Paused = 4,
        Ended = 5,
        Error = 6
    };

    enum class NavTab : int {
        Home = 0,
        Explore = 1,
        Library = 2,
        Settings = 3
    };

    enum class SettingsSection : int {
        PublicProfile = 0,
        Account = 1,
        Appearance = 2,
        Notifications = 3
    };

    enum class ActiveInput : int {
        None = 0,
        Search = 1
    };

    struct ThemeColors {
        bool dark = true;
        D2D1_COLOR_F windowBg;
        D2D1_COLOR_F shellBg;
        D2D1_COLOR_F panelBg;
        D2D1_COLOR_F cardBg;
        D2D1_COLOR_F inputBg;
        D2D1_COLOR_F hoverBg;
        D2D1_COLOR_F activeBg;
        D2D1_COLOR_F border;
        D2D1_COLOR_F accent;
        D2D1_COLOR_F accentSoft;
        D2D1_COLOR_F textPrimary;
        D2D1_COLOR_F textSecondary;
        D2D1_COLOR_F mutedIcon;
        D2D1_COLOR_F danger;
        D2D1_COLOR_F success;
    };

    ThemeColors MakeTheme(bool dark) {
        if (dark) {
            return ThemeColors{
                true,
                D2D1::ColorF(0.067f, 0.075f, 0.102f, 1.0f),
                D2D1::ColorF(0.098f, 0.110f, 0.149f, 1.0f),
                D2D1::ColorF(0.129f, 0.145f, 0.196f, 1.0f),
                D2D1::ColorF(0.157f, 0.176f, 0.235f, 1.0f),
                D2D1::ColorF(0.086f, 0.098f, 0.133f, 1.0f),
                D2D1::ColorF(0.204f, 0.231f, 0.306f, 1.0f),
                D2D1::ColorF(0.247f, 0.282f, 0.376f, 1.0f),
                D2D1::ColorF(0.259f, 0.294f, 0.388f, 1.0f),
                D2D1::ColorF(0.388f, 0.490f, 0.980f, 1.0f),
                D2D1::ColorF(0.388f, 0.490f, 0.980f, 0.22f),
                D2D1::ColorF(0.949f, 0.961f, 0.984f, 1.0f),
                D2D1::ColorF(0.647f, 0.686f, 0.765f, 1.0f),
                D2D1::ColorF(0.647f, 0.647f, 0.690f, 1.0f), // #a5a5b0
                D2D1::ColorF(0.941f, 0.325f, 0.388f, 1.0f),
                D2D1::ColorF(0.180f, 0.780f, 0.541f, 1.0f)
            };
        }
        return ThemeColors{
            false,
            D2D1::ColorF(0.945f, 0.957f, 0.976f, 1.0f),
            D2D1::ColorF(0.988f, 0.992f, 1.000f, 1.0f),
            D2D1::ColorF(0.965f, 0.973f, 0.988f, 1.0f),
            D2D1::ColorF(1.000f, 1.000f, 1.000f, 1.0f),
            D2D1::ColorF(0.922f, 0.937f, 0.961f, 1.0f),
            D2D1::ColorF(0.886f, 0.906f, 0.941f, 1.0f),
            D2D1::ColorF(0.831f, 0.871f, 0.941f, 1.0f),
            D2D1::ColorF(0.784f, 0.816f, 0.871f, 1.0f),
            D2D1::ColorF(0.220f, 0.400f, 0.929f, 1.0f),
            D2D1::ColorF(0.220f, 0.400f, 0.929f, 0.16f),
            D2D1::ColorF(0.086f, 0.110f, 0.169f, 1.0f),
            D2D1::ColorF(0.365f, 0.412f, 0.498f, 1.0f),
            D2D1::ColorF(0.647f, 0.647f, 0.690f, 1.0f), // #a5a5b0
            D2D1::ColorF(0.839f, 0.204f, 0.278f, 1.0f),
            D2D1::ColorF(0.063f, 0.620f, 0.408f, 1.0f)
        };
    }

    std::wstring FormatTimeMs(double ms) {
        if (ms < 0.0) ms = 0.0;
        const long long totalSec = static_cast<long long>(ms / 1000.0);
        const long long minutes = totalSec / 60;
        const long long seconds = totalSec % 60;
        wchar_t buf[32]{};
        swprintf_s(buf, L"%lld:%02lld", minutes, seconds);
        return buf;
    }

    std::wstring GetExeDirectory() {
        wchar_t path[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) return L".";
        PathRemoveFileSpecW(path);
        return std::wstring(path);
    }

    // ============================================================================
    // WASAPI аудиовыход с регулировкой громкости и mute
    // ============================================================================

    class WasapiAudioOutput {
    public:
        WasapiAudioOutput() = default;
        ~WasapiAudioOutput() { Shutdown(); }

        WasapiAudioOutput(const WasapiAudioOutput&) = delete;
        WasapiAudioOutput& operator=(const WasapiAudioOutput&) = delete;

        bool Initialize() {
            Shutdown();
            ComPtr<IMMDeviceEnumerator> enumerator;
            HRESULT hr = CoCreateInstance(
                __uuidof(MMDeviceEnumerator),
                nullptr,
                CLSCTX_ALL,
                __uuidof(IMMDeviceEnumerator),
                reinterpret_cast<void**>(enumerator.put()));
            if (FAILED(hr) || !enumerator) return false;

            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device_.put());
            if (FAILED(hr) || !device_) return false;

            hr = device_->Activate(
                __uuidof(IAudioClient),
                CLSCTX_ALL,
                nullptr,
                reinterpret_cast<void**>(audioClient_.put()));
            if (FAILED(hr) || !audioClient_) return false;

            WAVEFORMATEX* mixFmt = nullptr;
            hr = audioClient_->GetMixFormat(&mixFmt);
            if (FAILED(hr) || !mixFmt) return false;

            mixFormat_.resize(sizeof(WAVEFORMATEX) + mixFmt->cbSize);
            memcpy(mixFormat_.data(), mixFmt, mixFormat_.size());
            CoTaskMemFree(mixFmt);

            const REFERENCE_TIME bufferDuration = 1000000;
            hr = audioClient_->Initialize(
                AUDCLNT_SHAREMODE_SHARED,
                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                bufferDuration,
                0,
                reinterpret_cast<const WAVEFORMATEX*>(mixFormat_.data()),
                nullptr);
            if (FAILED(hr)) {
                Shutdown();
                return false;
            }

            hr = audioClient_->GetService(
                __uuidof(IAudioRenderClient),
                reinterpret_cast<void**>(renderClient_.put()));
            if (FAILED(hr) || !renderClient_) {
                Shutdown();
                return false;
            }

            audioClient_->GetService(
                __uuidof(ISimpleAudioVolume),
                reinterpret_cast<void**>(simpleVolume_.put()));

            hr = audioClient_->Start();
            if (FAILED(hr)) {
                Shutdown();
                return false;
            }

            initialized_ = true;
            ApplyVolumeAndMute();
            return true;
        }

        void Shutdown() {
            if (audioClient_ && initialized_) {
                audioClient_->Stop();
            }
            simpleVolume_.reset();
            renderClient_.reset();
            audioClient_.reset();
            device_.reset();
            mixFormat_.clear();
            initialized_ = false;
        }

        void SetVolume(float vol) {
            volume_ = std::clamp(vol, 0.0f, 1.0f);
            ApplyVolumeAndMute();
        }

        float GetVolume() const noexcept { return volume_; }

        void SetMuted(bool muted) {
            muted_ = muted;
            ApplyVolumeAndMute();
        }

        bool IsMuted() const noexcept { return muted_; }

        UINT32 SampleRate() const noexcept {
            if (mixFormat_.size() < sizeof(WAVEFORMATEX)) return 48000;
            return reinterpret_cast<const WAVEFORMATEX*>(mixFormat_.data())->nSamplesPerSec;
        }

        WORD Channels() const noexcept {
            if (mixFormat_.size() < sizeof(WAVEFORMATEX)) return 2;
            return reinterpret_cast<const WAVEFORMATEX*>(mixFormat_.data())->nChannels;
        }

        WORD BitsPerSample() const noexcept {
            if (mixFormat_.size() < sizeof(WAVEFORMATEX)) return 32;
            return reinterpret_cast<const WAVEFORMATEX*>(mixFormat_.data())->wBitsPerSample;
        }

        bool IsFloatFormat() const noexcept {
            if (mixFormat_.size() < sizeof(WAVEFORMATEX)) return true;
            const auto* wf = reinterpret_cast<const WAVEFORMATEX*>(mixFormat_.data());
            if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
            if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFormat_.size() >= sizeof(WAVEFORMATEXTENSIBLE)) {
                const auto* wfe = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mixFormat_.data());
                return wfe->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
            }
            return false;
        }

        void PushPcmSamples(const uint8_t* data, size_t byteCount) {
            if (!initialized_ || !audioClient_ || !renderClient_ || data == nullptr || byteCount == 0) return;
            const auto* wf = reinterpret_cast<const WAVEFORMATEX*>(mixFormat_.data());
            const UINT32 frameSize = std::max<UINT32>(1, wf->nBlockAlign);
            const UINT32 totalFrames = static_cast<UINT32>(byteCount / frameSize);
            if (totalFrames == 0) return;

            UINT32 bufferFrames = 0;
            UINT32 paddingFrames = 0;
            if (FAILED(audioClient_->GetBufferSize(&bufferFrames)) || FAILED(audioClient_->GetCurrentPadding(&paddingFrames))) {
                return;
            }

            const UINT32 availFrames = (bufferFrames > paddingFrames) ? (bufferFrames - paddingFrames) : 0;
            const UINT32 toWrite = std::min(totalFrames, availFrames);
            if (toWrite == 0) return;

            BYTE* dst = nullptr;
            if (SUCCEEDED(renderClient_->GetBuffer(toWrite, &dst)) && dst != nullptr) {
                memcpy(dst, data, static_cast<size_t>(toWrite) * frameSize);
                renderClient_->ReleaseBuffer(toWrite, 0);
            }
        }

        void RenderToneStep(double& phase, double freqHz, double dtSeconds) {
            if (!initialized_ || !audioClient_ || !renderClient_ || dtSeconds <= 0.0) return;
            const auto* wf = reinterpret_cast<const WAVEFORMATEX*>(mixFormat_.data());
            const UINT32 sr = std::max<UINT32>(8000, wf->nSamplesPerSec);
            const WORD ch = std::max<WORD>(1, wf->nChannels);
            const UINT32 neededFrames = static_cast<UINT32>(std::clamp(dtSeconds * static_cast<double>(sr), 1.0, static_cast<double>(sr / 4)));

            UINT32 bufferFrames = 0;
            UINT32 paddingFrames = 0;
            if (FAILED(audioClient_->GetBufferSize(&bufferFrames)) || FAILED(audioClient_->GetCurrentPadding(&paddingFrames))) {
                return;
            }
            const UINT32 availFrames = (bufferFrames > paddingFrames) ? (bufferFrames - paddingFrames) : 0;
            const UINT32 toWrite = std::min(neededFrames, availFrames);
            if (toWrite == 0) return;

            BYTE* dst = nullptr;
            if (FAILED(renderClient_->GetBuffer(toWrite, &dst)) || dst == nullptr) return;

            const double twoPi = 6.28318530717958647692;
            const double step = (twoPi * freqHz) / static_cast<double>(sr);
            const float amp = muted_ ? 0.0f : (0.06f * volume_);

            if (IsFloatFormat() && wf->wBitsPerSample == 32) {
                auto* out = reinterpret_cast<float*>(dst);
                for (UINT32 i = 0; i < toWrite; ++i) {
                    const float sample = static_cast<float>(std::sin(phase)) * amp;
                    phase += step;
                    if (phase >= twoPi) phase -= twoPi;
                    for (WORD c = 0; c < ch; ++c) {
                        out[static_cast<size_t>(i) * ch + c] = sample;
                    }
                }
            }
            else if (wf->wBitsPerSample == 16) {
                auto* out = reinterpret_cast<int16_t*>(dst);
                for (UINT32 i = 0; i < toWrite; ++i) {
                    const int16_t sample = static_cast<int16_t>(std::sin(phase) * amp * 32767.0f);
                    phase += step;
                    if (phase >= twoPi) phase -= twoPi;
                    for (WORD c = 0; c < ch; ++c) {
                        out[static_cast<size_t>(i) * ch + c] = sample;
                    }
                }
            }
            else {
                memset(dst, 0, static_cast<size_t>(toWrite) * wf->nBlockAlign);
            }

            renderClient_->ReleaseBuffer(toWrite, 0);
        }

    private:
        void ApplyVolumeAndMute() {
            if (simpleVolume_) {
                simpleVolume_->SetMasterVolume(volume_, nullptr);
                simpleVolume_->SetMute(muted_ ? TRUE : FALSE, nullptr);
            }
        }

        ComPtr<IMMDevice> device_;
        ComPtr<IAudioClient> audioClient_;
        ComPtr<IAudioRenderClient> renderClient_;
        ComPtr<ISimpleAudioVolume> simpleVolume_;
        std::vector<BYTE> mixFormat_;
        bool initialized_ = false;
        float volume_ = 0.75f;
        bool muted_ = false;
    };

    // ============================================================================
    // Media Foundation декодер (видеокадры BGRA32 + аудиопоток + встроенный демо-поток)
    // ============================================================================

    class MediaFoundationEngine {
    public:
        MediaFoundationEngine() = default;
        ~MediaFoundationEngine() { Close(); }

        MediaFoundationEngine(const MediaFoundationEngine&) = delete;
        MediaFoundationEngine& operator=(const MediaFoundationEngine&) = delete;

        bool OpenFile(const std::wstring& filePath, WasapiAudioOutput* audioOut, std::wstring& outError) {
            Close();
            audioOut_ = audioOut;
            state_ = PlayerState::Waiting;
            sourcePath_ = filePath;

            if (filePath.empty() || GetFileAttributesW(filePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                useSyntheticDemo_ = true;
                durationMs_ = 60000.0;
                positionMs_ = 0.0;
                videoWidth_ = 960;
                videoHeight_ = 540;
                frameBuffer_.resize(static_cast<size_t>(videoWidth_) * videoHeight_ * 4, 0);
                RenderSyntheticFrame(0.0);
                state_ = PlayerState::CanPlay;
                return true;
            }

            useSyntheticDemo_ = false;
            ComPtr<IMFAttributes> attrs;
            HRESULT hr = MFCreateAttributes(attrs.put(), 2);
            if (SUCCEEDED(hr) && attrs) {
                attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
                attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
            }

            hr = MFCreateSourceReaderFromURL(filePath.c_str(), attrs.get(), reader_.put());
            if (FAILED(hr) || !reader_) {
                state_ = PlayerState::Error;
                outError = L"Media Foundation не смог открыть файл (HRESULT 0x" + Hex32(static_cast<uint32_t>(hr)) + L")";
                return false;
            }

            ConfigureVideoStream();
            ConfigureAudioStream();
            QueryDuration();

            double firstPtsMs = 0.0;
            std::vector<BYTE> firstFrame;
            UINT32 fw = 0, fh = 0;
            if (ReadNextVideoFrameInternal(firstFrame, fw, fh, firstPtsMs)) {
                std::lock_guard<std::mutex> lock(frameMutex_);
                frameBuffer_ = std::move(firstFrame);
                videoWidth_ = fw;
                videoHeight_ = fh;
                positionMs_ = firstPtsMs;
                ++frameSerial_;
                hasNewFrame_ = true;
            }

            state_ = PlayerState::CanPlay;
            return true;
        }

        void Close() {
            state_ = PlayerState::Idle;
            useSyntheticDemo_ = false;
            reader_.reset();
            videoStreamIndex_ = static_cast<DWORD>(MF_SOURCE_READER_INVALID_STREAM_INDEX);
            audioStreamIndex_ = static_cast<DWORD>(MF_SOURCE_READER_INVALID_STREAM_INDEX);
            durationMs_ = 0.0;
            positionMs_ = 0.0;
            tonePhase_ = 0.0;
            std::lock_guard<std::mutex> lock(frameMutex_);
            frameBuffer_.clear();
            videoWidth_ = 0;
            videoHeight_ = 0;
            hasNewFrame_ = false;
        }

        void Play() {
            if (state_ == PlayerState::Ended) {
                SeekMs(0.0);
            }
            if (state_ == PlayerState::CanPlay || state_ == PlayerState::Paused || state_ == PlayerState::Ended || state_ == PlayerState::Waiting) {
                state_ = PlayerState::Playing;
                lastTickMs_ = static_cast<double>(GetTickCount64());
            }
        }

        void Pause() {
            if (state_ == PlayerState::Playing) {
                state_ = PlayerState::Paused;
            }
        }

        void TogglePlayPause() {
            if (state_ == PlayerState::Playing) {
                Pause();
            }
            else {
                Play();
            }
        }

        void SeekMs(double targetMs) {
            if (state_ == PlayerState::Idle || state_ == PlayerState::Error) return;
            const double clamped = std::max(0.0, (durationMs_ > 0.0) ? std::min(targetMs, durationMs_) : targetMs);
            positionMs_ = clamped;

            if (useSyntheticDemo_) {
                RenderSyntheticFrame(positionMs_);
                if (state_ == PlayerState::Ended && positionMs_ < durationMs_) {
                    state_ = PlayerState::Paused;
                }
                return;
            }

            if (reader_) {
                PROPVARIANT var{};
                var.vt = VT_I8;
                var.hVal.QuadPart = static_cast<LONGLONG>(clamped * 10000.0);
                reader_->SetCurrentPosition(GUID_NULL, var);
                PropVariantClear(&var);

                double ptsMs = clamped;
                std::vector<BYTE> f;
                UINT32 fw = 0, fh = 0;
                if (ReadNextVideoFrameInternal(f, fw, fh, ptsMs)) {
                    std::lock_guard<std::mutex> lock(frameMutex_);
                    frameBuffer_ = std::move(f);
                    videoWidth_ = fw;
                    videoHeight_ = fh;
                    ++frameSerial_;
                    hasNewFrame_ = true;
                }
                if (state_ == PlayerState::Ended && clamped < durationMs_) {
                    state_ = PlayerState::Paused;
                }
            }
        }

        void StepTick() {
            const double nowMs = static_cast<double>(GetTickCount64());
            if (lastTickMs_ <= 0.0) lastTickMs_ = nowMs;
            const double dtMs = std::clamp(nowMs - lastTickMs_, 0.0, 250.0);
            lastTickMs_ = nowMs;

            if (state_ != PlayerState::Playing) return;

            positionMs_ += dtMs;
            if (durationMs_ > 0.0 && positionMs_ >= durationMs_) {
                positionMs_ = durationMs_;
                if (useSyntheticDemo_) {
                    RenderSyntheticFrame(positionMs_);
                }
                state_ = PlayerState::Ended;
                return;
            }

            if (useSyntheticDemo_) {
                RenderSyntheticFrame(positionMs_);
                if (audioOut_) {
                    const double freq = 220.0 + 180.0 * (0.5 + 0.5 * std::sin(positionMs_ * 0.002));
                    audioOut_->RenderToneStep(tonePhase_, freq, dtMs / 1000.0);
                }
                return;
            }

            if (!reader_) return;

            bool reachedEos = false;
            int safetySteps = 0;
            while (safetySteps++ < 16) {
                DWORD streamIdx = 0;
                DWORD flags = 0;
                LONGLONG timestamp100Ns = 0;
                ComPtr<IMFSample> sample;

                HRESULT hr = reader_->ReadSample(
                    MF_SOURCE_READER_ANY_STREAM,
                    0,
                    &streamIdx,
                    &flags,
                    &timestamp100Ns,
                    sample.put());

                if (FAILED(hr)) {
                    state_ = PlayerState::Error;
                    return;
                }
                if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                    reachedEos = true;
                    break;
                }
                if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0) {
                    ConfigureVideoStream();
                    continue;
                }
                if (!sample) {
                    state_ = PlayerState::Waiting;
                    break;
                }

                state_ = PlayerState::Playing;
                const double sampleMs = static_cast<double>(timestamp100Ns) / 10000.0;

                if (streamIdx == videoStreamIndex_) {
                    std::vector<BYTE> bgra;
                    UINT32 fw = 0, fh = 0;
                    if (ExtractBgraFromSample(sample.get(), bgra, fw, fh)) {
                        std::lock_guard<std::mutex> lock(frameMutex_);
                        frameBuffer_ = std::move(bgra);
                        videoWidth_ = fw;
                        videoHeight_ = fh;
                        ++frameSerial_;
                        hasNewFrame_ = true;
                    }
                    if (sampleMs >= positionMs_) break;
                }
                else if (streamIdx == audioStreamIndex_ && audioOut_) {
                    ComPtr<IMFMediaBuffer> buf;
                    if (SUCCEEDED(sample->ConvertToContiguousBuffer(buf.put())) && buf) {
                        BYTE* raw = nullptr;
                        DWORD cbMax = 0, cbCur = 0;
                        if (SUCCEEDED(buf->Lock(&raw, &cbMax, &cbCur)) && raw && cbCur > 0) {
                            audioOut_->PushPcmSamples(raw, cbCur);
                            buf->Unlock();
                        }
                    }
                }
            }

            if (reachedEos) {
                if (durationMs_ > 0.0) positionMs_ = durationMs_;
                state_ = PlayerState::Ended;
            }
        }

        bool AcquireFrameIfUpdated(std::vector<BYTE>& outBgra, UINT32& outW, UINT32& outH, uint64_t& outSerial) {
            std::lock_guard<std::mutex> lock(frameMutex_);
            if (!hasNewFrame_ || frameBuffer_.empty() || videoWidth_ == 0 || videoHeight_ == 0) {
                return false;
            }
            outBgra = frameBuffer_;
            outW = videoWidth_;
            outH = videoHeight_;
            outSerial = frameSerial_;
            hasNewFrame_ = false;
            return true;
        }

        PlayerState State() const noexcept { return state_; }
        double PositionMs() const noexcept { return positionMs_; }
        double DurationMs() const noexcept { return durationMs_; }
        const std::wstring& SourcePath() const noexcept { return sourcePath_; }
        bool IsUsingSyntheticDemo() const noexcept { return useSyntheticDemo_; }

    private:
        static std::wstring Hex32(uint32_t v) {
            wchar_t buf[16]{};
            swprintf_s(buf, L"%08X", v);
            return buf;
        }

        void ConfigureVideoStream() {
            if (!reader_) return;
            ComPtr<IMFMediaType> mediaType;
            if (SUCCEEDED(MFCreateMediaType(mediaType.put())) && mediaType) {
                mediaType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                mediaType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_ARGB32);
                if (SUCCEEDED(reader_->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, mediaType.get()))) {
                    videoStreamIndex_ = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
                }
            }
        }

        void ConfigureAudioStream() {
            if (!reader_ || !audioOut_) return;
            ComPtr<IMFMediaType> mediaType;
            if (SUCCEEDED(MFCreateMediaType(mediaType.put())) && mediaType) {
                mediaType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                mediaType->SetGUID(MF_MT_SUBTYPE, audioOut_->IsFloatFormat() ? MFAudioFormat_Float : MFAudioFormat_PCM);
                mediaType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, audioOut_->SampleRate());
                mediaType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, audioOut_->Channels());
                mediaType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, audioOut_->BitsPerSample());
                if (SUCCEEDED(reader_->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, mediaType.get()))) {
                    audioStreamIndex_ = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
                }
            }
        }

        void QueryDuration() {
            durationMs_ = 0.0;
            if (!reader_) return;
            PROPVARIANT var{};
            if (SUCCEEDED(reader_->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var))) {
                if (var.vt == VT_UI8 && var.uhVal.QuadPart > 0) {
                    durationMs_ = static_cast<double>(var.uhVal.QuadPart) / 10000.0;
                }
                PropVariantClear(&var);
            }
        }

        bool ExtractBgraFromSample(IMFSample* sample, std::vector<BYTE>& outBgra, UINT32& outW, UINT32& outH) {
            if (!sample || !reader_) return false;
            ComPtr<IMFMediaType> curType;
            if (FAILED(reader_->GetCurrentMediaType(videoStreamIndex_, curType.put())) || !curType) return false;

            UINT32 w = 0, h = 0;
            if (FAILED(MFGetAttributeSize(curType.get(), MF_MT_FRAME_SIZE, &w, &h)) || w == 0 || h == 0) {
                return false;
            }

            const UINT32 rawStride = MFGetAttributeUINT32(curType.get(), MF_MT_DEFAULT_STRIDE, 0);
            const INT32 strideSigned = static_cast<INT32>(rawStride);
            const UINT32 stride = (strideSigned != 0) ? static_cast<UINT32>(std::abs(strideSigned)) : (w * 4);

            ComPtr<IMFMediaBuffer> buf;
            if (FAILED(sample->ConvertToContiguousBuffer(buf.put())) || !buf) return false;

            BYTE* src = nullptr;
            DWORD maxLen = 0, curLen = 0;
            if (FAILED(buf->Lock(&src, &maxLen, &curLen)) || !src) return false;

            outW = w;
            outH = h;
            outBgra.resize(static_cast<size_t>(w) * h * 4);
            for (UINT32 y = 0; y < h; ++y) {
                const BYTE* rowSrc = src + static_cast<size_t>(y) * stride;
                BYTE* rowDst = outBgra.data() + static_cast<size_t>(y) * w * 4;
                memcpy(rowDst, rowSrc, static_cast<size_t>(w) * 4);
            }

            buf->Unlock();
            return true;
        }

        bool ReadNextVideoFrameInternal(std::vector<BYTE>& outBgra, UINT32& outW, UINT32& outH, double& outPtsMs) {
            if (!reader_ || videoStreamIndex_ == static_cast<DWORD>(MF_SOURCE_READER_INVALID_STREAM_INDEX)) return false;
            for (int i = 0; i < 12; ++i) {
                DWORD streamIdx = 0, flags = 0;
                LONGLONG ts = 0;
                ComPtr<IMFSample> s;
                if (FAILED(reader_->ReadSample(videoStreamIndex_, 0, &streamIdx, &flags, &ts, s.put()))) return false;
                if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) return false;
                if (s && ExtractBgraFromSample(s.get(), outBgra, outW, outH)) {
                    outPtsMs = static_cast<double>(ts) / 10000.0;
                    return true;
                }
            }
            return false;
        }

        void RenderSyntheticFrame(double timeMs) {
            const UINT32 w = 960;
            const UINT32 h = 540;
            std::vector<BYTE> pixels(static_cast<size_t>(w) * h * 4);
            const double t = timeMs * 0.001;

            for (UINT32 y = 0; y < h; ++y) {
                const float ny = static_cast<float>(y) / static_cast<float>(h);
                for (UINT32 x = 0; x < w; ++x) {
                    const float nx = static_cast<float>(x) / static_cast<float>(w);
                    const float wave = 0.5f + 0.5f * std::sin(nx * 8.0f + static_cast<float>(t) * 2.2f + ny * 3.0f);
                    const float r = std::clamp(0.10f + 0.35f * wave + 0.20f * nx, 0.0f, 1.0f);
                    const float g = std::clamp(0.14f + 0.45f * (1.0f - wave) + 0.20f * ny, 0.0f, 1.0f);
                    const float b = std::clamp(0.28f + 0.55f * wave, 0.0f, 1.0f);

                    const size_t idx = (static_cast<size_t>(y) * w + x) * 4;
                    pixels[idx + 0] = static_cast<BYTE>(b * 255.0f);
                    pixels[idx + 1] = static_cast<BYTE>(g * 255.0f);
                    pixels[idx + 2] = static_cast<BYTE>(r * 255.0f);
                    pixels[idx + 3] = 255;
                }
            }

            const int boxW = 140;
            const int boxH = 80;
            const double cycle = std::fmod(t * 0.25, 1.0);
            const int bx = static_cast<int>((w - boxW) * cycle);
            const int by = static_cast<int>((h - boxH) * (0.5 + 0.35 * std::sin(t * 1.7)));
            for (int y = by; y < by + boxH && y < static_cast<int>(h); ++y) {
                for (int x = bx; x < bx + boxW && x < static_cast<int>(w); ++x) {
                    if (x < 0 || y < 0) continue;
                    const size_t idx = (static_cast<size_t>(y) * w + static_cast<size_t>(x)) * 4;
                    pixels[idx + 0] = 60;
                    pixels[idx + 1] = 175;
                    pixels[idx + 2] = 250;
                    pixels[idx + 3] = 255;
                }
            }

            std::lock_guard<std::mutex> lock(frameMutex_);
            frameBuffer_ = std::move(pixels);
            videoWidth_ = w;
            videoHeight_ = h;
            ++frameSerial_;
            hasNewFrame_ = true;
        }

        WasapiAudioOutput* audioOut_ = nullptr;
        ComPtr<IMFSourceReader> reader_;
        DWORD videoStreamIndex_ = static_cast<DWORD>(MF_SOURCE_READER_INVALID_STREAM_INDEX);
        DWORD audioStreamIndex_ = static_cast<DWORD>(MF_SOURCE_READER_INVALID_STREAM_INDEX);

        std::wstring sourcePath_;
        bool useSyntheticDemo_ = false;
        PlayerState state_ = PlayerState::Idle;
        double durationMs_ = 0.0;
        double positionMs_ = 0.0;
        double lastTickMs_ = 0.0;
        double tonePhase_ = 0.0;

        std::mutex frameMutex_;
        std::vector<BYTE> frameBuffer_;
        UINT32 videoWidth_ = 0;
        UINT32 videoHeight_ = 0;
        uint64_t frameSerial_ = 0;
        bool hasNewFrame_ = false;
    };

    // ============================================================================
    // Геометрия интерфейса
    // ============================================================================

    struct UiLayout {
        D2D1_RECT_F shellRect{};
        D2D1_RECT_F topBarRect{};
        D2D1_RECT_F titleRect{};
        D2D1_RECT_F searchBoxRect{};
        D2D1_RECT_F searchClearBtnRect{};
        D2D1_RECT_F themeSwitchRect{};

        D2D1_RECT_F videoAreaRect{};
        D2D1_RECT_F expandBtnRect{};      // Expand / Compress переключатель
        D2D1_RECT_F seekBarRect{};
        D2D1_RECT_F controlsRowRect{};
        D2D1_RECT_F playPauseBtnRect{};
        D2D1_RECT_F timeLabelRect{};
        D2D1_RECT_F speakerBtnRect{};     // Mute / Voice переключатель
        D2D1_RECT_F volumeTrackRect{};

        D2D1_RECT_F bottomSectionRect{};
        D2D1_RECT_F navTabRects[4]{};
        D2D1_RECT_F settingsMenuRect{};
        D2D1_RECT_F settingsItemRects[4]{};
        D2D1_RECT_F detailPanelRect{};
        D2D1_RECT_F starSvgBtnRect{};     // SVG переключатель (#ffeb49 при checked, scale(1.1) при hover)
        D2D1_RECT_F downloadBtnRect{};
        D2D1_RECT_F heartBtnRect{};
        D2D1_RECT_F likeBtnRect{};
    };

    UiLayout ComputeLayout(float w, float h, float scrollY, bool expanded) {
        UiLayout l{};
        const float pad = expanded ? 8.0f : 16.0f;
        l.shellRect = D2D1::RectF(pad, pad, std::max(pad + 200.0f, w - pad), std::max(pad + 200.0f, h - pad));

        const float innerLeft = l.shellRect.left + 16.0f;
        const float innerRight = l.shellRect.right - 16.0f;
        const float innerW = std::max(240.0f, innerRight - innerLeft);

        float y = l.shellRect.top + 14.0f - scrollY;
        const float topBarH = 44.0f;
        l.topBarRect = D2D1::RectF(innerLeft, y, innerRight, y + topBarH);

        const float switchW = 64.0f;
        const float switchH = 32.0f;
        l.themeSwitchRect = D2D1::RectF(innerRight - switchW, y + (topBarH - switchH) * 0.5f, innerRight, y + (topBarH + switchH) * 0.5f);

        const float titleW = std::min(190.0f, innerW * 0.24f);
        l.titleRect = D2D1::RectF(innerLeft, y + 6.0f, innerLeft + titleW, y + topBarH - 4.0f);

        const float searchLeft = l.titleRect.right + 12.0f;
        const float searchRight = l.themeSwitchRect.left - 14.0f;
        if (searchRight > searchLeft + 80.0f) {
            l.searchBoxRect = D2D1::RectF(searchLeft, y + 4.0f, searchRight, y + topBarH - 4.0f);
            const float clearSz = 22.0f;
            l.searchClearBtnRect = D2D1::RectF(
                l.searchBoxRect.right - clearSz - 7.0f,
                (l.searchBoxRect.top + l.searchBoxRect.bottom - clearSz) * 0.5f,
                l.searchBoxRect.right - 7.0f,
                (l.searchBoxRect.top + l.searchBoxRect.bottom + clearSz) * 0.5f);
        }

        y += topBarH + 14.0f;
        const float availH = std::max(260.0f, l.shellRect.bottom - l.shellRect.top);
        const float videoH = expanded
            ? std::clamp(availH * 0.62f, 280.0f, 560.0f)
            : std::clamp(availH * 0.42f, 220.0f, 420.0f);
        l.videoAreaRect = D2D1::RectF(innerLeft, y, innerRight, y + videoH);

        const float expSz = 36.0f;
        l.expandBtnRect = D2D1::RectF(
            l.videoAreaRect.right - expSz - 10.0f,
            l.videoAreaRect.bottom - expSz - 10.0f,
            l.videoAreaRect.right - 10.0f,
            l.videoAreaRect.bottom - 10.0f);

        y += videoH + 12.0f;
        const float seekH = 22.0f;
        l.seekBarRect = D2D1::RectF(innerLeft, y, innerRight, y + seekH);

        y += seekH + 10.0f;
        const float ctrlH = 38.0f;
        l.controlsRowRect = D2D1::RectF(innerLeft, y, innerRight, y + ctrlH);

        const float playBtnW = 98.0f;
        l.playPauseBtnRect = D2D1::RectF(innerLeft, y + 2.0f, innerLeft + playBtnW, y + ctrlH - 2.0f);

        const float timeW = 104.0f;
        l.timeLabelRect = D2D1::RectF(l.playPauseBtnRect.right + 12.0f, y + 8.0f, l.playPauseBtnRect.right + 12.0f + timeW, y + ctrlH - 4.0f);

        const float volTrackW = std::min(150.0f, std::max(76.0f, innerW * 0.16f));
        const float volTrackH = 18.0f;
        l.volumeTrackRect = D2D1::RectF(
            innerRight - volTrackW,
            y + (ctrlH - volTrackH) * 0.5f,
            innerRight,
            y + (ctrlH + volTrackH) * 0.5f);

        const float spkW = 34.0f;
        l.speakerBtnRect = D2D1::RectF(
            l.volumeTrackRect.left - 8.0f - spkW,
            y + 2.0f,
            l.volumeTrackRect.left - 8.0f,
            y + ctrlH - 2.0f);

        y += ctrlH + 16.0f;
        const float bottomH = 236.0f;
        l.bottomSectionRect = D2D1::RectF(innerLeft, y, innerRight, y + bottomH);

        const float navW = std::min(236.0f, std::max(168.0f, innerW * 0.24f));
        const float navH = 44.0f;
        const float tabW = navW / 4.0f;
        for (int i = 0; i < 4; ++i) {
            l.navTabRects[i] = D2D1::RectF(
                innerLeft + static_cast<float>(i) * tabW,
                y,
                innerLeft + static_cast<float>(i + 1) * tabW,
                y + navH);
        }

        const float menuTop = y + navH + 10.0f;
        const float itemH = 38.0f;
        const float itemGap = 4.0f;
        l.settingsMenuRect = D2D1::RectF(innerLeft, menuTop, innerLeft + navW, menuTop + itemH * 4.0f + itemGap * 3.0f);
        for (int i = 0; i < 4; ++i) {
            const float iy = menuTop + static_cast<float>(i) * (itemH + itemGap);
            l.settingsItemRects[i] = D2D1::RectF(innerLeft, iy, innerLeft + navW, iy + itemH);
        }

        const float detailLeft = innerLeft + navW + 14.0f;
        if (innerRight > detailLeft + 180.0f) {
            l.detailPanelRect = D2D1::RectF(detailLeft, y, innerRight, y + bottomH);

            const float svgSz = 42.0f;
            l.starSvgBtnRect = D2D1::RectF(
                innerRight - 14.0f - svgSz,
                l.detailPanelRect.top + 14.0f,
                innerRight - 14.0f,
                l.detailPanelRect.top + 14.0f + svgSz);

            const float btnH = 40.0f;
            const float btnY = l.detailPanelRect.bottom - btnH - 14.0f;
            const float likeW = 94.0f;
            const float heartW = 46.0f;
            const float dlW = 116.0f;
            const float btnGap = 10.0f;

            l.likeBtnRect = D2D1::RectF(innerRight - 14.0f - likeW, btnY, innerRight - 14.0f, btnY + btnH);
            l.heartBtnRect = D2D1::RectF(l.likeBtnRect.left - btnGap - heartW, btnY, l.likeBtnRect.left - btnGap, btnY + btnH);
            l.downloadBtnRect = D2D1::RectF(l.heartBtnRect.left - btnGap - dlW, btnY, l.heartBtnRect.left - btnGap, btnY + btnH);
        }

        return l;
    }

    bool PointInRect(float x, float y, const D2D1_RECT_F& r) {
        return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    }

    // ============================================================================
    // Состояние приложения
    // ============================================================================

    struct AppState {
        HWND hwnd = nullptr;
        HINSTANCE hInstance = nullptr;

        std::atomic<bool> shuttingDown{ false };
        bool mfInitialized = false;
        bool comInitialized = false;

        WasapiAudioOutput audioOut{};
        MediaFoundationEngine mediaEngine{};

        ID2D1Factory* d2dFactory = nullptr;
        ID2D1HwndRenderTarget* renderTarget = nullptr;
        IDWriteFactory* dwriteFactory = nullptr;
        IDWriteTextFormat* titleFormat = nullptr;
        IDWriteTextFormat* bodyFormat = nullptr;
        IDWriteTextFormat* smallFormat = nullptr;
        IDWriteTextFormat* monoFormat = nullptr;

        bool darkTheme = true;
        float themeAnim = 1.0f;
        float spinnerAngle = 0.0f;
        float navHoverAnim[4]{};
        float menuHoverAnim[4]{};
        float speakerClickAnim = 0.0f;
        float speakerAnimProgress = 0.0f; // 0..1 для keyframes-fill (-10deg + scale)
        float expandAnimProgress = 0.0f;  // 0..1 для keyframes-fill (expand / compress)
        float starHoverAnim = 0.0f;     // 0..1 для hover scale(1.1) на SVG
        float downloadPulseAnim = 0.0f;
        float heartPulseAnim = 0.0f;
        float likePulseAnim = 0.0f;

        float scrollY = 0.0f;
        float targetScrollY = 0.0f;

        bool expandedView = false;      // input:checked для .expand / .compress
        bool starChecked = false;       // input:checked для SVG (#ffeb49)

        std::wstring searchQuery = L"";
        ActiveInput activeInput = ActiveInput::None;
        int caretPos = 0;
        bool searchFocused = false;
        NavTab activeTab = NavTab::Home;
        SettingsSection activeSection = SettingsSection::PublicProfile;

        bool liked = false;
        int likeCount = 128;
        bool hearted = false;
        std::wstring actionStatus = L"Готово";

        bool draggingSeek = false;
        bool draggingVolume = false;
        float savedVolumeBeforeMute = 0.75f;

        bool settingPublicProfileVisible = true;
        bool settingTwoFactorEnabled = true;
        bool settingHighContrastPreview = false;
        bool settingNotifyOnEnd = true;

        ID2D1Bitmap* videoBitmap = nullptr;
        UINT32 videoBmpW = 0;
        UINT32 videoBmpH = 0;
        uint64_t lastFrameSerial = 0;

        int hoveredNavTab = -1;
        int hoveredSettingsItem = -1;
        bool hoveredSearchClear = false;
        bool hoveredThemeSwitch = false;
        bool hoveredExpandBtn = false;
        bool hoveredPlayPause = false;
        bool hoveredSpeaker = false;
        bool hoveredStarSvg = false;
        bool hoveredDownload = false;
        bool hoveredHeart = false;
        bool hoveredLike = false;
        bool trackingMouse = false;
    };

    void ReleaseDeviceResources(AppState* state) {
        if (!state) return;
        SafeRelease(state->videoBitmap);
        state->videoBmpW = 0;
        state->videoBmpH = 0;
        SafeRelease(state->renderTarget);
    }

    void ReleaseAllResources(AppState* state) {
        if (!state) return;
        ReleaseDeviceResources(state);
        SafeRelease(state->monoFormat);
        SafeRelease(state->smallFormat);
        SafeRelease(state->bodyFormat);
        SafeRelease(state->titleFormat);
        SafeRelease(state->dwriteFactory);
        SafeRelease(state->d2dFactory);
    }

    HRESULT EnsureDeviceResources(HWND hwnd, AppState* state) {
        if (!state || !state->d2dFactory) return E_FAIL;
        if (state->renderTarget) return S_OK;

        RECT rc{};
        GetClientRect(hwnd, &rc);
        const UINT32 w = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
        const UINT32 h = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));

        D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);

        D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
            hwnd,
            D2D1::SizeU(w, h),
            D2D1_PRESENT_OPTIONS_NONE);

        HRESULT hr = state->d2dFactory->CreateHwndRenderTarget(rtProps, hwndProps, &state->renderTarget);
        if (FAILED(hr) || !state->renderTarget) {
            ReleaseDeviceResources(state);
            return hr;
        }

        SafeRelease(state->videoBitmap);
        state->videoBmpW = 0;
        state->videoBmpH = 0;
        state->lastFrameSerial = 0;
        return S_OK;
    }

    void UpdateVideoBitmapFromEngine(AppState* state) {
        if (!state || !state->renderTarget) return;
        std::vector<BYTE> bgra;
        UINT32 fw = 0, fh = 0;
        uint64_t serial = 0;
        if (!state->mediaEngine.AcquireFrameIfUpdated(bgra, fw, fh, serial)) return;
        if (bgra.empty() || fw == 0 || fh == 0) return;

        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);

        if (state->videoBitmap && state->videoBmpW == fw && state->videoBmpH == fh) {
            const HRESULT hr = state->videoBitmap->CopyFromMemory(nullptr, bgra.data(), fw * 4);
            if (SUCCEEDED(hr)) {
                state->lastFrameSerial = serial;
                return;
            }
            SafeRelease(state->videoBitmap);
        }

        SafeRelease(state->videoBitmap);
        ID2D1Bitmap* newBmp = nullptr;
        if (SUCCEEDED(state->renderTarget->CreateBitmap(D2D1::SizeU(fw, fh), bgra.data(), fw * 4, &props, &newBmp)) && newBmp) {
            state->videoBitmap = newBmp;
            state->videoBmpW = fw;
            state->videoBmpH = fh;
            state->lastFrameSerial = serial;
        }
    }

    // ============================================================================
    // Отрисовка компонентов интерфейса (Direct2D + DirectWrite)
    // ============================================================================

    void DrawTextBox(ID2D1HwndRenderTarget* rt, IDWriteTextFormat* fmt, const std::wstring& text,
        const D2D1_RECT_F& rect, ID2D1SolidColorBrush* brush,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (!rt || !fmt || !brush || text.empty()) return;
        const DWRITE_TEXT_ALIGNMENT prevAlign = fmt->GetTextAlignment();
        fmt->SetTextAlignment(align);
        rt->DrawText(
            text.c_str(),
            static_cast<UINT32>(text.size()),
            fmt,
            rect,
            brush,
            D2D1_DRAW_TEXT_OPTIONS_CLIP,
            DWRITE_MEASURING_MODE_NATURAL);
        fmt->SetTextAlignment(prevAlign);
    }

    // Переключатель Expand / Compress (keyframes-fill)
    void DrawExpandCompressButton(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush,
        const D2D1_RECT_F& rect, bool expanded, float animProgress, bool hovered) {
        brush->SetColor(hovered ? D2D1::ColorF(0.18f, 0.22f, 0.34f, 0.88f) : D2D1::ColorF(0.08f, 0.10f, 0.16f, 0.72f));
        FillRoundRectPtr(rt, rect, 8.0f, 8.0f, brush);

        const D2D1_COLOR_F iconCol = D2D1::ColorF(0.647f, 0.647f, 0.690f, 1.0f); // #a5a5b0
        brush->SetColor(iconCol);
        DrawRoundRectPtr(rt, rect, 8.0f, 8.0f, brush, 1.1f);

        const float cx = (rect.left + rect.right) * 0.5f;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        const float scale = (animProgress > 0.0f) ? EvalScaleKeyframesFill(animProgress) : 1.0f;

        D2D1::Matrix3x2F prev;
        rt->GetTransform(&prev);
        rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(cx, cy)));

        if (!expanded) {
            // .expand: углы наружу
            rt->DrawLine(D2D1::Point2F(cx - 8.0f, cy - 3.0f), D2D1::Point2F(cx - 8.0f, cy - 8.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx - 8.0f, cy - 8.0f), D2D1::Point2F(cx - 3.0f, cy - 8.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx + 3.0f, cy - 8.0f), D2D1::Point2F(cx + 8.0f, cy - 8.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx + 8.0f, cy - 8.0f), D2D1::Point2F(cx + 8.0f, cy - 3.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx - 8.0f, cy + 3.0f), D2D1::Point2F(cx - 8.0f, cy + 8.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx - 8.0f, cy + 8.0f), D2D1::Point2F(cx - 3.0f, cy + 8.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx + 3.0f, cy + 8.0f), D2D1::Point2F(cx + 8.0f, cy + 8.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx + 8.0f, cy + 8.0f), D2D1::Point2F(cx + 8.0f, cy + 3.0f), brush, 1.8f);
        }
        else {
            // .compress: углы внутрь
            rt->DrawLine(D2D1::Point2F(cx - 8.0f, cy - 4.0f), D2D1::Point2F(cx - 4.0f, cy - 4.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx - 4.0f, cy - 4.0f), D2D1::Point2F(cx - 4.0f, cy - 8.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx + 4.0f, cy - 8.0f), D2D1::Point2F(cx + 4.0f, cy - 4.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx + 4.0f, cy - 4.0f), D2D1::Point2F(cx + 8.0f, cy - 4.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx - 8.0f, cy + 4.0f), D2D1::Point2F(cx - 4.0f, cy + 4.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx - 4.0f, cy + 4.0f), D2D1::Point2F(cx - 4.0f, cy + 8.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx + 4.0f, cy + 8.0f), D2D1::Point2F(cx + 4.0f, cy + 4.0f), brush, 1.8f);
            rt->DrawLine(D2D1::Point2F(cx + 4.0f, cy + 4.0f), D2D1::Point2F(cx + 8.0f, cy + 4.0f), brush, 1.8f);
        }

        rt->SetTransform(prev);
    }

    // SVG переключатель (#666 / #ffeb49 при checked, scale(1.1) при hover)
    void DrawSvgStarToggle(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, const ThemeColors& th,
        const D2D1_RECT_F& rect, bool checked, float hoverAnim, bool hovered) {
        if (hovered) {
            brush->SetColor(th.hoverBg);
            FillRoundRectPtr(rt, rect, 10.0f, 10.0f, brush);
        }
        brush->SetColor(checked ? D2D1::ColorF(1.0f, 0.922f, 0.286f, 0.18f) : th.cardBg);
        FillRoundRectPtr(rt, rect, 10.0f, 10.0f, brush);
        brush->SetColor(checked ? D2D1::ColorF(1.0f, 0.922f, 0.286f, 1.0f) : th.border);
        DrawRoundRectPtr(rt, rect, 10.0f, 10.0f, brush, 1.1f);

        const float cx = (rect.left + rect.right) * 0.5f;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        const float s = 1.0f + 0.10f * std::clamp(hoverAnim, 0.0f, 1.0f);

        D2D1::Matrix3x2F prev;
        rt->GetTransform(&prev);
        rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cx, cy)));

        // fill: #ffeb49 при checked, иначе #666
        const D2D1_COLOR_F fillCol = checked
            ? D2D1::ColorF(1.0f, 0.922f, 0.286f, 1.0f)
            : D2D1::ColorF(0.400f, 0.400f, 0.400f, 1.0f);
        brush->SetColor(fillCol);

        const float outerR = 13.0f;
        const float innerR = 5.5f;
        for (int i = 0; i < 5; ++i) {
            const float a1 = -kPi * 0.5f + static_cast<float>(i) * (2.0f * kPi / 5.0f);
            const float a2 = a1 + (kPi / 5.0f);
            const float a3 = a1 + (2.0f * kPi / 5.0f);
            const D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a1) * outerR, cy + std::sin(a1) * outerR);
            const D2D1_POINT_2F p2 = D2D1::Point2F(cx + std::cos(a2) * innerR, cy + std::sin(a2) * innerR);
            const D2D1_POINT_2F p3 = D2D1::Point2F(cx + std::cos(a3) * outerR, cy + std::sin(a3) * outerR);
            rt->DrawLine(p1, p2, brush, 2.2f);
            rt->DrawLine(p2, p3, brush, 2.2f);
        }
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), innerR * 0.85f, innerR * 0.85f), brush);

        rt->SetTransform(prev);
    }

    // 1. Переключатель темы (Uiverse by JaydipPrajapati1910, splendid-panda-57, MIT)
    void DrawThemeSwitch(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, const ThemeColors& th,
        const D2D1_RECT_F& rect, float darkMix, bool hovered) {
        const float h = rect.bottom - rect.top;
        const float r = h * 0.5f;

        D2D1_COLOR_F trackCol = th.dark
            ? D2D1::ColorF(0.18f, 0.22f, 0.34f, 1.0f)
            : D2D1::ColorF(0.96f, 0.78f, 0.36f, 1.0f);
        if (hovered) {
            trackCol.r = std::min(1.0f, trackCol.r + 0.05f);
            trackCol.g = std::min(1.0f, trackCol.g + 0.05f);
            trackCol.b = std::min(1.0f, trackCol.b + 0.05f);
        }

        brush->SetColor(trackCol);
        FillRoundRectPtr(rt, rect, r, r, brush);
        brush->SetColor(th.border);
        DrawRoundRectPtr(rt, rect, r, r, brush, 1.2f);

        const float knobR = r - 4.0f;
        const float minCx = rect.left + r;
        const float maxCx = rect.right - r;
        const float cx = minCx + (maxCx - minCx) * std::clamp(darkMix, 0.0f, 1.0f);
        const float cy = (rect.top + rect.bottom) * 0.5f;

        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), knobR, knobR), brush);

        brush->SetColor(th.dark ? D2D1::ColorF(0.12f, 0.16f, 0.28f, 1.0f) : D2D1::ColorF(0.88f, 0.52f, 0.05f, 1.0f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), knobR * 0.45f, knobR * 0.45f), brush);
    }

    // 2. Поле поиска с кнопкой сброса (Uiverse by satyamchaudharydev, plastic-bobcat-37, MIT)
    void DrawSearchField(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, IDWriteTextFormat* fmt,
        const ThemeColors& th, const D2D1_RECT_F& boxRect, const D2D1_RECT_F& clearRect,
        const std::wstring& query, bool focused, int caretPos, bool clearHovered) {
        brush->SetColor(th.inputBg);
        FillRoundRectPtr(rt, boxRect, 10.0f, 10.0f, brush);

        brush->SetColor(focused ? th.accent : th.border);
        DrawRoundRectPtr(rt, boxRect, 10.0f, 10.0f, brush, focused ? 1.5f : 1.0f);

        const float lineW = focused ? (boxRect.right - boxRect.left - 16.0f) : ((boxRect.right - boxRect.left - 16.0f) * 0.25f);
        const float lineCx = (boxRect.left + boxRect.right) * 0.5f;
        brush->SetColor(focused ? th.accent : th.mutedIcon);
        rt->FillRectangle(D2D1::RectF(lineCx - lineW * 0.5f, boxRect.bottom - 2.5f, lineCx + lineW * 0.5f, boxRect.bottom - 1.0f), brush);

        const float iconCx = boxRect.left + 18.0f;
        const float iconCy = (boxRect.top + boxRect.bottom) * 0.5f;
        brush->SetColor(focused ? th.accent : th.textSecondary);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(iconCx, iconCy), 5.5f, 5.5f), brush, 1.5f);
        rt->DrawLine(D2D1::Point2F(iconCx + 4.0f, iconCy + 4.0f), D2D1::Point2F(iconCx + 8.0f, iconCy + 8.0f), brush, 1.6f);

        const float textLeft = boxRect.left + 34.0f;
        const float textRight = query.empty() ? (boxRect.right - 12.0f) : (clearRect.left - 8.0f);
        const D2D1_RECT_F textRect = D2D1::RectF(textLeft, boxRect.top + 5.0f, textRight, boxRect.bottom - 4.0f);

        if (query.empty()) {
            brush->SetColor(th.textSecondary);
            DrawTextBox(rt, fmt, L"Поиск по медиа или тегам...", textRect, brush);
        }
        else {
            brush->SetColor(th.textPrimary);
            DrawTextBox(rt, fmt, query, textRect, brush);
        }

        if (focused) {
            const int clampedCaret = std::clamp(caretPos, 0, static_cast<int>(query.size()));
            const float caretX = textLeft + static_cast<float>(clampedCaret) * 7.5f;
            if (caretX < textRight) {
                brush->SetColor(th.accent);
                rt->FillRectangle(D2D1::RectF(caretX, boxRect.top + 8.0f, caretX + 1.5f, boxRect.bottom - 8.0f), brush);
            }
        }

        if (!query.empty()) {
            brush->SetColor(clearHovered ? th.danger : th.hoverBg);
            rt->FillEllipse(D2D1::Ellipse(
                D2D1::Point2F((clearRect.left + clearRect.right) * 0.5f, (clearRect.top + clearRect.bottom) * 0.5f),
                (clearRect.right - clearRect.left) * 0.5f,
                (clearRect.bottom - clearRect.top) * 0.5f), brush);

            brush->SetColor(clearHovered ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) : th.textPrimary);
            const float pad = 6.0f;
            rt->DrawLine(D2D1::Point2F(clearRect.left + pad, clearRect.top + pad), D2D1::Point2F(clearRect.right - pad, clearRect.bottom - pad), brush, 1.6f);
            rt->DrawLine(D2D1::Point2F(clearRect.right - pad, clearRect.top + pad), D2D1::Point2F(clearRect.left + pad, clearRect.bottom - pad), brush, 1.6f);
        }
    }

    // 3. Оверлей загрузчика (Uiverse by david-mohseni, yellow-cat-24, MIT, 12 лучей с затуханием)
    void DrawSpinner12Rays(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, const D2D1_RECT_F& area, float rotationAngle) {
        const float cx = (area.left + area.right) * 0.5f;
        const float cy = (area.top + area.bottom) * 0.5f;
        const float outerR = 24.0f;
        const float innerR = 11.0f;
        const float twoPi = 6.28318530717958647692f;

        for (int i = 0; i < 12; ++i) {
            const float fi = static_cast<float>(i);
            const float angle = rotationAngle + (fi / 12.0f) * twoPi;
            const float alpha = 0.16f + 0.84f * (1.0f - (fi / 12.0f));
            brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha));

            const float x1 = cx + std::cos(angle) * innerR;
            const float y1 = cy + std::sin(angle) * innerR;
            const float x2 = cx + std::cos(angle) * outerR;
            const float y2 = cy + std::sin(angle) * outerR;
            rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush, 3.2f);
        }
    }

    // 4. Полоса перемотки (seek-bar)
    void DrawSeekBar(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, const ThemeColors& th,
        const D2D1_RECT_F& rect, double posMs, double durMs, bool dragging) {
        const float cy = (rect.top + rect.bottom) * 0.5f;
        const float trackH = dragging ? 7.0f : 5.0f;
        const D2D1_RECT_F track = D2D1::RectF(rect.left, cy - trackH * 0.5f, rect.right, cy + trackH * 0.5f);

        brush->SetColor(th.inputBg);
        FillRoundRectPtr(rt, track, trackH * 0.5f, trackH * 0.5f, brush);
        brush->SetColor(th.border);
        DrawRoundRectPtr(rt, track, trackH * 0.5f, trackH * 0.5f, brush, 1.0f);

        const double ratio = (durMs > 0.0) ? std::clamp(posMs / durMs, 0.0, 1.0) : 0.0;
        const float fillRight = rect.left + static_cast<float>(ratio) * (rect.right - rect.left);

        if (fillRight > rect.left) {
            brush->SetColor(th.accent);
            FillRoundRectPtr(
                rt,
                D2D1::RectF(rect.left, cy - trackH * 0.5f, fillRight, cy + trackH * 0.5f),
                trackH * 0.5f, trackH * 0.5f, brush);
        }

        const float thumbR = dragging ? 8.5f : 7.0f;
        brush->SetColor(th.textPrimary);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fillRight, cy), thumbR, thumbR), brush);
        brush->SetColor(th.accent);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(fillRight, cy), thumbR, thumbR), brush, 2.0f);
    }

    // 5. Слайдер громкости и динамик (.mute / .voice + keyframes-fill + #a5a5b0)
    void DrawSpeakerAndVolume(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, const ThemeColors& th,
        const D2D1_RECT_F& spkRect, const D2D1_RECT_F& volRect,
        float volume, bool muted, float clickAnim, float kfProgress, bool spkHovered, bool draggingVol) {
        const float clickPulse = 1.0f + 0.14f * std::sin(std::clamp(clickAnim, 0.0f, 1.0f) * kPi);
        const float kfScale = (kfProgress > 0.0f) ? EvalScaleKeyframesFill(kfProgress) : 1.0f;
        const float scale = (kfProgress > 0.0f) ? kfScale : clickPulse;
        const float rotDeg = (kfProgress > 0.0f) ? EvalRotateDegKeyframesFill(kfProgress) : 0.0f;

        const float scx = (spkRect.left + spkRect.right) * 0.5f;
        const float scy = (spkRect.top + spkRect.bottom) * 0.5f;

        D2D1::Matrix3x2F prevTransform;
        rt->GetTransform(&prevTransform);
        rt->SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(scx, scy)) *
            D2D1::Matrix3x2F::Rotation(rotDeg, D2D1::Point2F(scx, scy)));

        if (spkHovered) {
            brush->SetColor(th.hoverBg);
            FillRoundRectPtr(rt, spkRect, 7.0f, 7.0f, brush);
        }

        brush->SetColor(muted ? th.mutedIcon : th.textPrimary);
        rt->FillRectangle(D2D1::RectF(scx - 10.0f, scy - 4.0f, scx - 4.0f, scy + 4.0f), brush);
        rt->DrawLine(D2D1::Point2F(scx - 4.0f, scy - 4.0f), D2D1::Point2F(scx + 3.0f, scy - 9.0f), brush, 1.8f);
        rt->DrawLine(D2D1::Point2F(scx - 4.0f, scy + 4.0f), D2D1::Point2F(scx + 3.0f, scy + 9.0f), brush, 1.8f);
        rt->DrawLine(D2D1::Point2F(scx + 3.0f, scy - 9.0f), D2D1::Point2F(scx + 3.0f, scy + 9.0f), brush, 1.8f);

        if (muted) {
            // .mute состояние + перечёркивающий крестик (×)
            brush->SetColor(th.danger);
            rt->DrawLine(D2D1::Point2F(scx + 6.0f, scy - 5.0f), D2D1::Point2F(scx + 13.0f, scy + 5.0f), brush, 2.0f);
            rt->DrawLine(D2D1::Point2F(scx + 13.0f, scy - 5.0f), D2D1::Point2F(scx + 6.0f, scy + 5.0f), brush, 2.0f);
        }
        else {
            // .voice состояние (активный звук)
            brush->SetColor(th.accent);
            rt->DrawLine(D2D1::Point2F(scx + 7.0f, scy - 4.0f), D2D1::Point2F(scx + 7.0f, scy + 4.0f), brush, 1.6f);
            if (volume > 0.35f) {
                rt->DrawLine(D2D1::Point2F(scx + 11.0f, scy - 7.0f), D2D1::Point2F(scx + 11.0f, scy + 7.0f), brush, 1.6f);
            }
        }
        rt->SetTransform(prevTransform);

        const float cy = (volRect.top + volRect.bottom) * 0.5f;
        const float trackH = 5.0f;
        const D2D1_RECT_F track = D2D1::RectF(volRect.left, cy - trackH * 0.5f, volRect.right, cy + trackH * 0.5f);
        brush->SetColor(th.inputBg);
        FillRoundRectPtr(rt, track, 2.5f, 2.5f, brush);
        brush->SetColor(th.border);
        DrawRoundRectPtr(rt, track, 2.5f, 2.5f, brush, 1.0f);

        const float effVol = muted ? 0.0f : std::clamp(volume, 0.0f, 1.0f);
        const float fillX = volRect.left + effVol * (volRect.right - volRect.left);
        if (fillX > volRect.left) {
            brush->SetColor(muted ? th.mutedIcon : th.accent);
            FillRoundRectPtr(
                rt,
                D2D1::RectF(volRect.left, cy - trackH * 0.5f, fillX, cy + trackH * 0.5f),
                2.5f, 2.5f, brush);
        }

        const float thumbR = draggingVol ? 7.5f : 6.0f;
        brush->SetColor(th.textPrimary);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fillX, cy), thumbR, thumbR), brush);
    }

    // 6. Радио-навигация из 4 иконок (Uiverse by asgardOP, great-badger-21, MIT)
    void DrawRadioNav4(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, const ThemeColors& th,
        const D2D1_RECT_F tabRects[4], NavTab activeTab, const float hoverAnim[4]) {
        const D2D1_RECT_F group = D2D1::RectF(
            tabRects[0].left, tabRects[0].top, tabRects[3].right, tabRects[3].bottom);
        brush->SetColor(th.panelBg);
        FillRoundRectPtr(rt, group, 11.0f, 11.0f, brush);
        brush->SetColor(th.border);
        DrawRoundRectPtr(rt, group, 11.0f, 11.0f, brush, 1.0f);

        for (int i = 0; i < 4; ++i) {
            const bool isActive = (static_cast<int>(activeTab) == i);
            const float lift = -3.0f * std::clamp(hoverAnim[i], 0.0f, 1.0f);
            const D2D1_RECT_F r = D2D1::RectF(
                tabRects[i].left + 3.0f,
                tabRects[i].top + 3.0f + lift,
                tabRects[i].right - 3.0f,
                tabRects[i].bottom - 3.0f + lift);

            if (isActive || hoverAnim[i] > 0.02f) {
                brush->SetColor(isActive ? th.accentSoft : th.hoverBg);
                FillRoundRectPtr(rt, r, 8.0f, 8.0f, brush);
            }

            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            brush->SetColor(isActive ? th.accent : th.textSecondary);

            switch (i) {
            case 0:
                rt->DrawLine(D2D1::Point2F(cx - 7.0f, cy), D2D1::Point2F(cx, cy - 7.0f), brush, 1.7f);
                rt->DrawLine(D2D1::Point2F(cx, cy - 7.0f), D2D1::Point2F(cx + 7.0f, cy), brush, 1.7f);
                rt->DrawRectangle(D2D1::RectF(cx - 5.0f, cy, cx + 5.0f, cy + 7.0f), brush, 1.6f);
                break;
            case 1:
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 7.5f, 7.5f), brush, 1.7f);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.5f, 2.5f), brush);
                break;
            case 2:
                rt->DrawLine(D2D1::Point2F(cx - 7.0f, cy - 5.0f), D2D1::Point2F(cx + 7.0f, cy - 5.0f), brush, 1.7f);
                rt->DrawLine(D2D1::Point2F(cx - 7.0f, cy), D2D1::Point2F(cx + 7.0f, cy), brush, 1.7f);
                rt->DrawLine(D2D1::Point2F(cx - 7.0f, cy + 5.0f), D2D1::Point2F(cx + 4.0f, cy + 5.0f), brush, 1.7f);
                break;
            case 3:
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 7.0f, 7.0f), brush, 2.2f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.5f, 2.5f), brush, 1.4f);
                break;
            }

            if (isActive) {
                brush->SetColor(th.accent);
                FillRoundRectPtr(rt, D2D1::RectF(r.left + 10.0f, r.bottom - 3.0f, r.right - 10.0f, r.bottom), 1.5f, 1.5f, brush);
            }
        }
    }

    // 7. Меню настроек (Uiverse by reglobby, red-mayfly-78, MIT)
    void DrawSettingsMenu(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, IDWriteTextFormat* fmt,
        const ThemeColors& th, const D2D1_RECT_F& menuRect, const D2D1_RECT_F itemRects[4],
        SettingsSection activeSection, const float hoverAnim[4]) {
        static const wchar_t* const kLabels[4] = {
            L"Public profile",
            L"Account",
            L"Appearance",
            L"Notifications"
        };

        brush->SetColor(th.panelBg);
        FillRoundRectPtr(rt, menuRect, 11.0f, 11.0f, brush);
        brush->SetColor(th.border);
        DrawRoundRectPtr(rt, menuRect, 11.0f, 11.0f, brush, 1.0f);

        for (int i = 0; i < 4; ++i) {
            const bool selected = (static_cast<int>(activeSection) == i);
            const float shiftX = 3.0f * std::clamp(hoverAnim[i], 0.0f, 1.0f);
            const D2D1_RECT_F r = D2D1::RectF(
                itemRects[i].left + 4.0f + shiftX,
                itemRects[i].top + 2.0f,
                itemRects[i].right - 4.0f,
                itemRects[i].bottom - 2.0f);

            if (selected || hoverAnim[i] > 0.02f) {
                brush->SetColor(selected ? th.accentSoft : th.hoverBg);
                FillRoundRectPtr(rt, r, 8.0f, 8.0f, brush);
            }

            if (selected) {
                brush->SetColor(th.accent);
                FillRoundRectPtr(rt, D2D1::RectF(r.left, r.top + 6.0f, r.left + 3.5f, r.bottom - 6.0f), 1.5f, 1.5f, brush);
            }

            brush->SetColor(selected ? th.textPrimary : th.textSecondary);
            DrawTextBox(rt, fmt, kLabels[i], D2D1::RectF(r.left + 12.0f, r.top + 8.0f, r.right - 8.0f, r.bottom - 4.0f), brush);
        }
    }

    // 8. Кнопки действий: Download (vinodjangid07), Heart (LilaRest), Like (LilaRest)
    void DrawActionButtons(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush, IDWriteTextFormat* fmt,
        const ThemeColors& th, const D2D1_RECT_F& dlRect, const D2D1_RECT_F& heartRect, const D2D1_RECT_F& likeRect,
        bool hearted, bool liked, int likeCount,
        float dlPulse, float heartPulse, float likePulse,
        bool dlHover, bool heartHover, bool likeHover) {
            {
                const float s = 1.0f + 0.08f * std::sin(std::clamp(dlPulse, 0.0f, 1.0f) * kPi);
                const float cx = (dlRect.left + dlRect.right) * 0.5f;
                const float cy = (dlRect.top + dlRect.bottom) * 0.5f;
                D2D1::Matrix3x2F prev;
                rt->GetTransform(&prev);
                rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cx, cy)));

                brush->SetColor(dlHover ? th.accent : th.cardBg);
                FillRoundRectPtr(rt, dlRect, 10.0f, 10.0f, brush);
                brush->SetColor(dlHover ? th.accent : th.border);
                DrawRoundRectPtr(rt, dlRect, 10.0f, 10.0f, brush, 1.2f);

                const float ax = dlRect.left + 18.0f;
                brush->SetColor(dlHover ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) : th.textPrimary);
                rt->DrawLine(D2D1::Point2F(ax, cy - 6.0f), D2D1::Point2F(ax, cy + 5.0f), brush, 1.8f);
                rt->DrawLine(D2D1::Point2F(ax - 4.5f, cy + 1.0f), D2D1::Point2F(ax, cy + 6.0f), brush, 1.8f);
                rt->DrawLine(D2D1::Point2F(ax + 4.5f, cy + 1.0f), D2D1::Point2F(ax, cy + 6.0f), brush, 1.8f);

                DrawTextBox(rt, fmt, L"Export", D2D1::RectF(dlRect.left + 30.0f, dlRect.top + 10.0f, dlRect.right - 8.0f, dlRect.bottom - 6.0f), brush);
                rt->SetTransform(prev);
            }

            {
                const float s = 1.0f + 0.18f * std::sin(std::clamp(heartPulse, 0.0f, 1.0f) * kPi);
                const float cx = (heartRect.left + heartRect.right) * 0.5f;
                const float cy = (heartRect.top + heartRect.bottom) * 0.5f;
                D2D1::Matrix3x2F prev;
                rt->GetTransform(&prev);
                rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cx, cy)));

                brush->SetColor(hearted ? D2D1::ColorF(0.94f, 0.24f, 0.38f, 0.20f) : (heartHover ? th.hoverBg : th.cardBg));
                FillRoundRectPtr(rt, heartRect, 10.0f, 10.0f, brush);
                brush->SetColor(hearted ? th.danger : th.border);
                DrawRoundRectPtr(rt, heartRect, 10.0f, 10.0f, brush, 1.2f);

                brush->SetColor(hearted ? th.danger : th.textPrimary);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 4.2f, cy - 2.0f), 4.8f, 4.8f), brush);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 4.2f, cy - 2.0f), 4.8f, 4.8f), brush);
                rt->DrawLine(D2D1::Point2F(cx - 9.0f, cy - 1.0f), D2D1::Point2F(cx, cy + 9.0f), brush, 2.2f);
                rt->DrawLine(D2D1::Point2F(cx + 9.0f, cy - 1.0f), D2D1::Point2F(cx, cy + 9.0f), brush, 2.2f);
                rt->SetTransform(prev);
            }

            {
                const float s = 1.0f + 0.14f * std::sin(std::clamp(likePulse, 0.0f, 1.0f) * kPi);
                const float cx = (likeRect.left + likeRect.right) * 0.5f;
                const float cy = (likeRect.top + likeRect.bottom) * 0.5f;
                D2D1::Matrix3x2F prev;
                rt->GetTransform(&prev);
                rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cx, cy)));

                brush->SetColor(liked ? th.accent : (likeHover ? th.hoverBg : th.cardBg));
                FillRoundRectPtr(rt, likeRect, 10.0f, 10.0f, brush);
                brush->SetColor(liked ? th.accent : th.border);
                DrawRoundRectPtr(rt, likeRect, 10.0f, 10.0f, brush, 1.2f);

                brush->SetColor(liked ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) : th.textPrimary);
                const std::wstring label = (liked ? L"Liked " : L"Like ") + std::to_wstring(likeCount);
                DrawTextBox(rt, fmt, label, D2D1::RectF(likeRect.left + 8.0f, likeRect.top + 10.0f, likeRect.right - 8.0f, likeRect.bottom - 6.0f),
                    brush, DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->SetTransform(prev);
            }
    }

    void OnPaint(HWND hwnd, AppState* state) {
        if (!state || state->shuttingDown.load()) return;
        if (FAILED(EnsureDeviceResources(hwnd, state)) || !state->renderTarget) {
            ValidateRect(hwnd, nullptr);
            return;
        }

        UpdateVideoBitmapFromEngine(state);

        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
        const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
        const ThemeColors th = MakeTheme(state->darkTheme);
        const UiLayout l = ComputeLayout(w, h, state->scrollY, state->expandedView);

        ID2D1HwndRenderTarget* rt = state->renderTarget;
        ID2D1SolidColorBrush* brush = nullptr;
        if (FAILED(rt->CreateSolidColorBrush(th.windowBg, &brush)) || !brush) {
            ValidateRect(hwnd, nullptr);
            return;
        }

        rt->BeginDraw();
        rt->Clear(th.windowBg);

        brush->SetColor(th.shellBg);
        FillRoundRectPtr(rt, l.shellRect, 16.0f, 16.0f, brush);
        brush->SetColor(th.border);
        DrawRoundRectPtr(rt, l.shellRect, 16.0f, 16.0f, brush, 1.2f);

        rt->PushAxisAlignedClip(l.shellRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        brush->SetColor(th.textPrimary);
        DrawTextBox(rt, state->titleFormat, L"Uiverse Media Studio", l.titleRect, brush);

        if (l.searchBoxRect.right > l.searchBoxRect.left) {
            DrawSearchField(
                rt, brush, state->smallFormat, th,
                l.searchBoxRect, l.searchClearBtnRect,
                state->searchQuery, state->activeInput == ActiveInput::Search,
                state->caretPos, state->hoveredSearchClear);
        }

        DrawThemeSwitch(rt, brush, th, l.themeSwitchRect, state->themeAnim, state->hoveredThemeSwitch);

        brush->SetColor(D2D1::ColorF(0.03f, 0.04f, 0.06f, 1.0f));
        FillRoundRectPtr(rt, l.videoAreaRect, 12.0f, 12.0f, brush);
        brush->SetColor(th.border);
        DrawRoundRectPtr(rt, l.videoAreaRect, 12.0f, 12.0f, brush, 1.2f);

        const D2D1_RECT_F videoClip = D2D1::RectF(
            l.videoAreaRect.left + 2.0f,
            l.videoAreaRect.top + 2.0f,
            l.videoAreaRect.right - 2.0f,
            l.videoAreaRect.bottom - 2.0f);

        rt->PushAxisAlignedClip(videoClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (state->videoBitmap) {
            const D2D1_SIZE_F bmpSz = state->videoBitmap->GetSize();
            const float boxW = std::max(1.0f, videoClip.right - videoClip.left);
            const float boxH = std::max(1.0f, videoClip.bottom - videoClip.top);
            const float scale = std::min(boxW / std::max(1.0f, bmpSz.width), boxH / std::max(1.0f, bmpSz.height));
            const float drawW = bmpSz.width * scale;
            const float drawH = bmpSz.height * scale;
            const float dx = videoClip.left + (boxW - drawW) * 0.5f;
            const float dy = videoClip.top + (boxH - drawH) * 0.5f;
            rt->DrawBitmap(state->videoBitmap, D2D1::RectF(dx, dy, dx + drawW, dy + drawH));
        }
        else {
            brush->SetColor(th.textSecondary);
            DrawTextBox(
                rt, state->bodyFormat,
                L"Перетащите медиафайл сюда или нажмите Play для демо-потока",
                D2D1::RectF(videoClip.left + 16.0f, (videoClip.top + videoClip.bottom) * 0.5f - 12.0f, videoClip.right - 16.0f, (videoClip.top + videoClip.bottom) * 0.5f + 16.0f),
                brush, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        const PlayerState pState = state->mediaEngine.State();
        if (pState == PlayerState::Waiting) {
            brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.52f));
            rt->FillRectangle(videoClip, brush);
            DrawSpinner12Rays(rt, brush, videoClip, state->spinnerAngle);
        }

        DrawExpandCompressButton(rt, brush, l.expandBtnRect, state->expandedView, state->expandAnimProgress, state->hoveredExpandBtn);
        rt->PopAxisAlignedClip();

        DrawSeekBar(rt, brush, th, l.seekBarRect,
            state->mediaEngine.PositionMs(), state->mediaEngine.DurationMs(), state->draggingSeek);

        const bool isPlaying = (pState == PlayerState::Playing);
        brush->SetColor(isPlaying ? th.accent : (state->hoveredPlayPause ? th.hoverBg : th.cardBg));
        FillRoundRectPtr(rt, l.playPauseBtnRect, 9.0f, 9.0f, brush);
        brush->SetColor(isPlaying ? th.accent : th.border);
        DrawRoundRectPtr(rt, l.playPauseBtnRect, 9.0f, 9.0f, brush, 1.2f);
        brush->SetColor(isPlaying ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f) : th.textPrimary);
        DrawTextBox(
            rt, state->smallFormat,
            isPlaying ? L"❚❚ Pause" : L"▶ Play",
            D2D1::RectF(l.playPauseBtnRect.left + 8.0f, l.playPauseBtnRect.top + 7.0f, l.playPauseBtnRect.right - 8.0f, l.playPauseBtnRect.bottom - 4.0f),
            brush, DWRITE_TEXT_ALIGNMENT_CENTER);

        const std::wstring timeStr = FormatTimeMs(state->mediaEngine.PositionMs()) + L" / " + FormatTimeMs(state->mediaEngine.DurationMs());
        brush->SetColor(th.textPrimary);
        DrawTextBox(rt, state->monoFormat, timeStr, l.timeLabelRect, brush);

        DrawSpeakerAndVolume(
            rt, brush, th,
            l.speakerBtnRect, l.volumeTrackRect,
            state->audioOut.GetVolume(), state->audioOut.IsMuted(),
            state->speakerClickAnim, state->speakerAnimProgress,
            state->hoveredSpeaker, state->draggingVolume);

        DrawRadioNav4(rt, brush, th, l.navTabRects, state->activeTab, state->navHoverAnim);
        DrawSettingsMenu(rt, brush, state->smallFormat, th, l.settingsMenuRect, l.settingsItemRects, state->activeSection, state->menuHoverAnim);

        if (l.detailPanelRect.right > l.detailPanelRect.left) {
            brush->SetColor(th.panelBg);
            FillRoundRectPtr(rt, l.detailPanelRect, 12.0f, 12.0f, brush);
            brush->SetColor(th.border);
            DrawRoundRectPtr(rt, l.detailPanelRect, 12.0f, 12.0f, brush, 1.0f);

            DrawSvgStarToggle(
                rt, brush, th, l.starSvgBtnRect,
                state->starChecked, state->starHoverAnim, state->hoveredStarSvg);

            const wchar_t* secTitle = L"Public profile";
            const wchar_t* secDesc = L"Настройки публичного профиля и отображения метаданных медиа.";
            switch (state->activeSection) {
            case SettingsSection::PublicProfile:
                secTitle = L"Public profile";
                secDesc = state->settingPublicProfileVisible
                    ? L"Профиль открыт: отображаются аватар, активность и избранные треки."
                    : L"Профиль скрыт из публичного каталога.";
                break;
            case SettingsSection::Account:
                secTitle = L"Account";
                secDesc = state->settingTwoFactorEnabled
                    ? L"Аккаунт защищён: двухфакторная проверка и WASAPI-аудио активны."
                    : L"Базовый режим аккаунта без дополнительной проверки.";
                break;
            case SettingsSection::Appearance:
                secTitle = L"Appearance";
                secDesc = state->darkTheme
                    ? L"Активна тёмная тема оформления (Uiverse theme switch)."
                    : L"Активна светлая тема оформления (Uiverse theme switch).";
                break;
            case SettingsSection::Notifications:
                secTitle = L"Notifications";
                secDesc = state->settingNotifyOnEnd
                    ? L"Уведомления о завершении воспроизведения и экспорте включены."
                    : L"Уведомления приглушены.";
                break;
            }

            const float dLeft = l.detailPanelRect.left + 16.0f;
            const float dRight = l.starSvgBtnRect.left - 12.0f;
            brush->SetColor(th.textPrimary);
            DrawTextBox(rt, state->titleFormat, secTitle, D2D1::RectF(dLeft, l.detailPanelRect.top + 14.0f, dRight, l.detailPanelRect.top + 42.0f), brush);

            brush->SetColor(th.textSecondary);
            DrawTextBox(rt, state->bodyFormat, secDesc, D2D1::RectF(dLeft, l.detailPanelRect.top + 46.0f, l.detailPanelRect.right - 16.0f, l.detailPanelRect.top + 96.0f), brush);

            std::wstring statusLine = L"Статус: " + state->actionStatus;
            if (!state->searchQuery.empty()) {
                statusLine += L"  |  Фильтр: " + state->searchQuery;
            }
            brush->SetColor(th.accent);
            DrawTextBox(rt, state->smallFormat, statusLine, D2D1::RectF(dLeft, l.detailPanelRect.top + 104.0f, l.detailPanelRect.right - 16.0f, l.detailPanelRect.top + 130.0f), brush);

            DrawActionButtons(
                rt, brush, state->smallFormat, th,
                l.downloadBtnRect, l.heartBtnRect, l.likeBtnRect,
                state->hearted, state->liked, state->likeCount,
                state->downloadPulseAnim, state->heartPulseAnim, state->likePulseAnim,
                state->hoveredDownload, state->hoveredHeart, state->hoveredLike);
        }

        rt->PopAxisAlignedClip();

        const HRESULT endHr = rt->EndDraw();
        brush->Release();
        if (endHr == D2DERR_RECREATE_TARGET) {
            ReleaseDeviceResources(state);
        }
        ValidateRect(hwnd, nullptr);
    }

    // ============================================================================
    // Обработчики событий Win32
    // ============================================================================

    void HandleSeekAtX(HWND hwnd, AppState* state, const D2D1_RECT_F& seekRect, float x) {
        if (!state) return;
        const double dur = state->mediaEngine.DurationMs();
        if (dur <= 0.0) return;
        const float w = std::max(1.0f, seekRect.right - seekRect.left);
        const double ratio = std::clamp(static_cast<double>((x - seekRect.left) / w), 0.0, 1.0);
        state->mediaEngine.SeekMs(ratio * dur);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void HandleVolumeAtX(HWND hwnd, AppState* state, const D2D1_RECT_F& volRect, float x) {
        if (!state) return;
        const float w = std::max(1.0f, volRect.right - volRect.left);
        const float vol = std::clamp((x - volRect.left) / w, 0.0f, 1.0f);
        if (state->audioOut.IsMuted() && vol > 0.0f) {
            state->audioOut.SetMuted(false);
        }
        state->audioOut.SetVolume(vol);
        state->savedVolumeBeforeMute = vol > 0.0f ? vol : state->savedVolumeBeforeMute;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void ToggleMuteWithClickAnim(HWND hwnd, AppState* state) {
        if (!state) return;
        const bool nextMuted = !state->audioOut.IsMuted();
        if (nextMuted) {
            const float cur = state->audioOut.GetVolume();
            if (cur > 0.01f) state->savedVolumeBeforeMute = cur;
            state->audioOut.SetMuted(true);
            state->actionStatus = L"Звук выключен (Mute)";
        }
        else {
            const float restore = (state->savedVolumeBeforeMute > 0.01f) ? state->savedVolumeBeforeMute : 0.75f;
            state->audioOut.SetVolume(restore);
            state->audioOut.SetMuted(false);
            state->actionStatus = L"Звук включён (Voice)";
        }
        state->speakerClickAnim = 1.0f;
        state->speakerAnimProgress = 0.02f;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void ToggleExpandCompress(HWND hwnd, AppState* state) {
        if (!state) return;
        state->expandedView = !state->expandedView;
        state->expandAnimProgress = 0.02f;
        state->actionStatus = state->expandedView ? L"Режим Compress (развёрнуто)" : L"Режим Expand (компактно)";
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void ExportCurrentMediaSnapshot(HWND hwnd, AppState* state) {
        if (!state) return;
        state->downloadPulseAnim = 1.0f;

        const std::wstring outDir = GetExeDirectory() + L"\\exports";
        CreateDirectoryW(outDir.c_str(), nullptr);
        const std::wstring outPath = outDir + L"\\media_snapshot.txt";

        std::ofstream ofs(std::filesystem::path(outPath), std::ios::binary | std::ios::trunc);
        if (ofs.is_open()) {
            const std::string posStr = std::to_string(static_cast<long long>(state->mediaEngine.PositionMs()));
            const std::string durStr = std::to_string(static_cast<long long>(state->mediaEngine.DurationMs()));
            ofs << "Rorno Native Media Snapshot\n";
            ofs << "PositionMs=" << posStr << "\n";
            ofs << "DurationMs=" << durStr << "\n";
            ofs << "Liked=" << (state->liked ? "1" : "0") << "\n";
            ofs << "Likes=" << state->likeCount << "\n";
            ofs << "Starred=" << (state->starChecked ? "1" : "0") << "\n";
            ofs << "Expanded=" << (state->expandedView ? "1" : "0") << "\n";
            state->actionStatus = L"Экспортировано в exports\\media_snapshot.txt";
        }
        else {
            state->actionStatus = L"Не удалось записать файл экспорта";
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            auto* created = static_cast<AppState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
            created->hwnd = hwnd;
            DragAcceptFiles(hwnd, TRUE);

            SetTimer(hwnd, kAnimTimerId, 16, nullptr);
            SetTimer(hwnd, kMediaTimerId, 20, nullptr);
            return 0;
        }

        case WM_SIZE: {
            if (state && state->renderTarget) {
                const UINT32 w = std::max<UINT32>(1, LOWORD(lParam));
                const UINT32 h = std::max<UINT32>(1, HIWORD(lParam));
                state->renderTarget->Resize(D2D1::SizeU(w, h));
            }
            if (state) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (!state || state->shuttingDown.load()) return 0;
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
            const float totalContentH = 820.0f;
            const float maxScroll = std::max(0.0f, totalContentH - h);
            state->targetScrollY = std::clamp(state->targetScrollY - static_cast<float>(delta) * 0.45f, 0.0f, maxScroll);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_DROPFILES: {
            if (!state || state->shuttingDown.load()) return 0;
            HDROP hDrop = reinterpret_cast<HDROP>(wParam);
            wchar_t filePath[MAX_PATH]{};
            if (DragQueryFileW(hDrop, 0, filePath, MAX_PATH) > 0) {
                std::wstring err;
                if (state->mediaEngine.OpenFile(filePath, &state->audioOut, err)) {
                    state->mediaEngine.Play();
                    state->actionStatus = L"Открыт файл: " + std::wstring(PathFindFileNameW(filePath));
                }
                else {
                    state->actionStatus = err.empty() ? L"Ошибка открытия файла" : err;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            DragFinish(hDrop);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!state || state->shuttingDown.load()) return 0;
            if (!state->trackingMouse) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                state->trackingMouse = true;
            }

            const float x = static_cast<float>(static_cast<short>(LOWORD(lParam)));
            const float y = static_cast<float>(static_cast<short>(HIWORD(lParam)));
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
            const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
            const UiLayout l = ComputeLayout(w, h, state->scrollY, state->expandedView);

            if (state->draggingSeek) {
                HandleSeekAtX(hwnd, state, l.seekBarRect, x);
                return 0;
            }
            if (state->draggingVolume) {
                HandleVolumeAtX(hwnd, state, l.volumeTrackRect, x);
                return 0;
            }

            state->hoveredThemeSwitch = PointInRect(x, y, l.themeSwitchRect);
            state->hoveredSearchClear = !state->searchQuery.empty() && PointInRect(x, y, l.searchClearBtnRect);
            state->hoveredExpandBtn = PointInRect(x, y, l.expandBtnRect);
            state->hoveredPlayPause = PointInRect(x, y, l.playPauseBtnRect);
            state->hoveredSpeaker = PointInRect(x, y, l.speakerBtnRect);
            state->hoveredStarSvg = l.detailPanelRect.right > l.detailPanelRect.left && PointInRect(x, y, l.starSvgBtnRect);
            state->hoveredDownload = l.detailPanelRect.right > l.detailPanelRect.left && PointInRect(x, y, l.downloadBtnRect);
            state->hoveredHeart = l.detailPanelRect.right > l.detailPanelRect.left && PointInRect(x, y, l.heartBtnRect);
            state->hoveredLike = l.detailPanelRect.right > l.detailPanelRect.left && PointInRect(x, y, l.likeBtnRect);

            state->hoveredNavTab = -1;
            for (int i = 0; i < 4; ++i) {
                if (PointInRect(x, y, l.navTabRects[i])) {
                    state->hoveredNavTab = i;
                    break;
                }
            }

            state->hoveredSettingsItem = -1;
            for (int i = 0; i < 4; ++i) {
                if (PointInRect(x, y, l.settingsItemRects[i])) {
                    state->hoveredSettingsItem = i;
                    break;
                }
            }

            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_MOUSELEAVE: {
            if (!state) return 0;
            state->trackingMouse = false;
            state->hoveredNavTab = -1;
            state->hoveredSettingsItem = -1;
            state->hoveredSearchClear = false;
            state->hoveredThemeSwitch = false;
            state->hoveredExpandBtn = false;
            state->hoveredPlayPause = false;
            state->hoveredSpeaker = false;
            state->hoveredStarSvg = false;
            state->hoveredDownload = false;
            state->hoveredHeart = false;
            state->hoveredLike = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            if (!state || state->shuttingDown.load()) return 0;
            SetFocus(hwnd);

            const float x = static_cast<float>(static_cast<short>(LOWORD(lParam)));
            const float y = static_cast<float>(static_cast<short>(HIWORD(lParam)));
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
            const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
            const UiLayout l = ComputeLayout(w, h, state->scrollY, state->expandedView);

            if (PointInRect(x, y, l.themeSwitchRect)) {
                state->darkTheme = !state->darkTheme;
                state->activeSection = SettingsSection::Appearance;
                state->actionStatus = state->darkTheme ? L"Включена тёмная тема" : L"Включена светлая тема";
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            if (!state->searchQuery.empty() && PointInRect(x, y, l.searchClearBtnRect)) {
                state->searchQuery.clear();
                state->caretPos = 0;
                state->activeInput = ActiveInput::Search;
                state->searchFocused = true;
                state->actionStatus = L"Поле поиска очищено";
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (l.searchBoxRect.right > l.searchBoxRect.left && PointInRect(x, y, l.searchBoxRect)) {
                state->activeInput = ActiveInput::Search;
                state->searchFocused = true;
                state->caretPos = static_cast<int>(state->searchQuery.size());
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            state->activeInput = ActiveInput::None;
            state->searchFocused = false;

            if (PointInRect(x, y, l.expandBtnRect)) {
                ToggleExpandCompress(hwnd, state);
                return 0;
            }

            if (PointInRect(x, y, l.seekBarRect)) {
                state->draggingSeek = true;
                SetCapture(hwnd);
                HandleSeekAtX(hwnd, state, l.seekBarRect, x);
                return 0;
            }

            if (PointInRect(x, y, l.playPauseBtnRect)) {
                state->mediaEngine.TogglePlayPause();
                state->actionStatus = (state->mediaEngine.State() == PlayerState::Playing) ? L"Воспроизведение" : L"Пауза";
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            if (PointInRect(x, y, l.speakerBtnRect)) {
                ToggleMuteWithClickAnim(hwnd, state);
                return 0;
            }
            if (PointInRect(x, y, l.volumeTrackRect)) {
                state->draggingVolume = true;
                SetCapture(hwnd);
                HandleVolumeAtX(hwnd, state, l.volumeTrackRect, x);
                return 0;
            }

            for (int i = 0; i < 4; ++i) {
                if (PointInRect(x, y, l.navTabRects[i])) {
                    state->activeTab = static_cast<NavTab>(i);
                    if (i == 3) state->activeSection = SettingsSection::Appearance;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }

            for (int i = 0; i < 4; ++i) {
                if (PointInRect(x, y, l.settingsItemRects[i])) {
                    state->activeSection = static_cast<SettingsSection>(i);
                    switch (state->activeSection) {
                    case SettingsSection::PublicProfile:
                        state->settingPublicProfileVisible = !state->settingPublicProfileVisible;
                        break;
                    case SettingsSection::Account:
                        state->settingTwoFactorEnabled = !state->settingTwoFactorEnabled;
                        break;
                    case SettingsSection::Appearance:
                        state->darkTheme = !state->darkTheme;
                        break;
                    case SettingsSection::Notifications:
                        state->settingNotifyOnEnd = !state->settingNotifyOnEnd;
                        break;
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }

            if (l.detailPanelRect.right > l.detailPanelRect.left) {
                if (PointInRect(x, y, l.starSvgBtnRect)) {
                    state->starChecked = !state->starChecked;
                    state->actionStatus = state->starChecked ? L"Отмечено звездой (#ffeb49)" : L"Снята отметка звезды";
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(x, y, l.downloadBtnRect)) {
                    ExportCurrentMediaSnapshot(hwnd, state);
                    return 0;
                }
                if (PointInRect(x, y, l.heartBtnRect)) {
                    state->hearted = !state->hearted;
                    state->heartPulseAnim = 1.0f;
                    state->actionStatus = state->hearted ? L"Добавлено в избранное (Heart)" : L"Убрано из избранного (Heart)";
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(x, y, l.likeBtnRect)) {
                    state->liked = !state->liked;
                    state->likeCount += state->liked ? 1 : -1;
                    state->likePulseAnim = 1.0f;
                    state->actionStatus = state->liked ? L"Лайк поставлен" : L"Лайк снят";
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }

            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_LBUTTONUP: {
            if (!state) return 0;
            if (state->draggingSeek || state->draggingVolume) {
                state->draggingSeek = false;
                state->draggingVolume = false;
                ReleaseCapture();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_CHAR: {
            if (!state || state->shuttingDown.load()) return 0;
            if (state->activeInput != ActiveInput::Search) return 0;
            const wchar_t ch = static_cast<wchar_t>(wParam);
            if (ch == L'\b') {
                if (!state->searchQuery.empty() && state->caretPos > 0) {
                    const int idx = std::clamp(state->caretPos - 1, 0, static_cast<int>(state->searchQuery.size()) - 1);
                    state->searchQuery.erase(static_cast<size_t>(idx), 1);
                    state->caretPos = idx;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (ch == L'\r' || ch == L'\n') {
                state->actionStatus = state->searchQuery.empty() ? L"Сброс фильтра поиска" : (L"Поиск: " + state->searchQuery);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (ch >= 32) {
                const int idx = std::clamp(state->caretPos, 0, static_cast<int>(state->searchQuery.size()));
                state->searchQuery.insert(static_cast<size_t>(idx), 1, ch);
                state->caretPos = idx + 1;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            return 0;
        }

        case WM_KEYDOWN: {
            if (!state || state->shuttingDown.load()) return 0;
            if (state->activeInput == ActiveInput::Search) {
                if (wParam == VK_LEFT) {
                    state->caretPos = std::max(0, state->caretPos - 1);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wParam == VK_RIGHT) {
                    state->caretPos = std::min(static_cast<int>(state->searchQuery.size()), state->caretPos + 1);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wParam == VK_ESCAPE) {
                    state->activeInput = ActiveInput::None;
                    state->searchFocused = false;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            else if (wParam == VK_SPACE) {
                state->mediaEngine.TogglePlayPause();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            else if (wParam == 'M') {
                ToggleMuteWithClickAnim(hwnd, state);
                return 0;
            }
            else if (wParam == 'F') {
                ToggleExpandCompress(hwnd, state);
                return 0;
            }
            return 0;
        }

        case WM_TIMER: {
            if (!state || state->shuttingDown.load()) return 0;
            if (wParam == kMediaTimerId) {
                state->mediaEngine.StepTick();
                if (state->mediaEngine.State() == PlayerState::Playing || state->mediaEngine.State() == PlayerState::Waiting) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            else if (wParam == kAnimTimerId) {
                bool dirty = false;
                const float targetTheme = state->darkTheme ? 1.0f : 0.0f;
                if (std::fabs(state->themeAnim - targetTheme) > 0.005f) {
                    state->themeAnim += (targetTheme - state->themeAnim) * 0.22f;
                    dirty = true;
                }
                else if (state->themeAnim != targetTheme) {
                    state->themeAnim = targetTheme;
                    dirty = true;
                }

                const float targetStarHover = state->hoveredStarSvg ? 1.0f : 0.0f;
                if (std::fabs(state->starHoverAnim - targetStarHover) > 0.02f) {
                    state->starHoverAnim += (targetStarHover - state->starHoverAnim) * 0.25f;
                    dirty = true;
                }

                const float scrollDiff = state->targetScrollY - state->scrollY;
                if (std::fabs(scrollDiff) > 0.4f) {
                    state->scrollY += scrollDiff * 0.25f;
                    dirty = true;
                }
                else if (state->scrollY != state->targetScrollY) {
                    state->scrollY = state->targetScrollY;
                    dirty = true;
                }

                if (state->mediaEngine.State() == PlayerState::Waiting) {
                    state->spinnerAngle += 0.14f;
                    if (state->spinnerAngle > 6.28318530717958647692f) state->spinnerAngle -= 6.28318530717958647692f;
                    dirty = true;
                }

                for (int i = 0; i < 4; ++i) {
                    const float nh = (state->hoveredNavTab == i) ? 1.0f : 0.0f;
                    if (std::fabs(state->navHoverAnim[i] - nh) > 0.02f) {
                        state->navHoverAnim[i] += (nh - state->navHoverAnim[i]) * 0.28f;
                        dirty = true;
                    }
                    const float mh = (state->hoveredSettingsItem == i) ? 1.0f : 0.0f;
                    if (std::fabs(state->menuHoverAnim[i] - mh) > 0.02f) {
                        state->menuHoverAnim[i] += (mh - state->menuHoverAnim[i]) * 0.28f;
                        dirty = true;
                    }
                }

                auto advanceKeyframes = [&](float& p) {
                    if (p > 0.0f) {
                        p += 0.06f; // ~0.5s на 30 кадров
                        if (p >= 1.0f) p = 0.0f;
                        dirty = true;
                    }
                    };
                advanceKeyframes(state->speakerAnimProgress);
                advanceKeyframes(state->expandAnimProgress);

                auto decayPulse = [&](float& v) {
                    if (v > 0.01f) {
                        v = std::max(0.0f, v - 0.07f);
                        dirty = true;
                    }
                    else {
                        v = 0.0f;
                    }
                    };
                decayPulse(state->speakerClickAnim);
                decayPulse(state->downloadPulseAnim);
                decayPulse(state->heartPulseAnim);
                decayPulse(state->likePulseAnim);

                if (dirty) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        case WM_PAINT: {
            OnPaint(hwnd, state);
            return 0;
        }

        case WM_DESTROY: {
            if (state) {
                state->shuttingDown.store(true);
                KillTimer(hwnd, kAnimTimerId);
                KillTimer(hwnd, kMediaTimerId);
                state->mediaEngine.Close();
                state->audioOut.Shutdown();
            }
            PostQuitMessage(0);
            return 0;
        }

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    std::wstring ParseFirstArgPath(PWSTR cmdLine) {
        if (!cmdLine || *cmdLine == L'\0') return L"";
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(cmdLine, &argc);
        std::wstring result;
        if (argv && argc > 0 && argv[0] && argv[0][0] != L'\0') {
            result = argv[0];
        }
        if (argv) LocalFree(argv);
        return result;
    }

} // namespace

int WINAPI wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ PWSTR pCmdLine,
    _In_ int nCmdShow) {
    UNREFERENCED_PARAMETER(hPrevInstance);

    AppState state{};
    state.hInstance = hInstance;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    state.comInitialized = SUCCEEDED(hr);
    if (!state.comInitialized) {
        return 1;
    }

    hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    state.mfInitialized = SUCCEEDED(hr);
    if (!state.mfInitialized) {
        CoUninitialize();
        return 1;
    }

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &state.d2dFactory);
    if (FAILED(hr) || !state.d2dFactory) {
        ReleaseAllResources(&state);
        MFShutdown();
        CoUninitialize();
        return 1;
    }

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&state.dwriteFactory));
    if (FAILED(hr) || !state.dwriteFactory) {
        ReleaseAllResources(&state);
        MFShutdown();
        CoUninitialize();
        return 1;
    }

    state.dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 18.0f, L"ru-ru", &state.titleFormat);
    state.dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"ru-ru", &state.bodyFormat);
    state.dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"ru-ru", &state.smallFormat);
    state.dwriteFactory->CreateTextFormat(
        L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"en-us", &state.monoFormat);

    state.audioOut.Initialize();
    state.audioOut.SetVolume(0.75f);
    state.savedVolumeBeforeMute = 0.75f;

    const std::wstring initialMediaPath = ParseFirstArgPath(pCmdLine);
    std::wstring openErr;
    state.mediaEngine.OpenFile(initialMediaPath, &state.audioOut, openErr);

    const wchar_t* kWindowClass = L"UiverseMediaPlayerWin32Class";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hIcon = LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
    wc.hIconSm = LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
    wc.lpszClassName = kWindowClass;

    if (!RegisterClassExW(&wc)) {
        state.mediaEngine.Close();
        state.audioOut.Shutdown();
        ReleaseAllResources(&state);
        MFShutdown();
        CoUninitialize();
        return 1;
    }

    HWND hwnd = CreateWindowExW(
        0,
        kWindowClass,
        L"Uiverse Media Player — Direct2D / Media Foundation / WASAPI",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        1040,
        740,
        nullptr,
        nullptr,
        hInstance,
        &state);

    if (!hwnd) {
        state.mediaEngine.Close();
        state.audioOut.Shutdown();
        ReleaseAllResources(&state);
        MFShutdown();
        CoUninitialize();
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    state.shuttingDown.store(true);
    state.mediaEngine.Close();
    state.audioOut.Shutdown();
    ReleaseAllResources(&state);
    MFShutdown();
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}