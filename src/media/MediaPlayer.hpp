#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace rorno::native {

    // Полноценный медиаплеер для локальных файлов (видео и аудио) на Windows Media Foundation
    // с выводом звука через WASAPI. Кадры видео декодируются в фоновом потоке в BGRA
    // (premultiplied, alpha = 255), а создание ID2D1Bitmap выполняется в UI-потоке.
    class MediaPlayer {
    public:
        MediaPlayer();
        ~MediaPlayer();

        MediaPlayer(const MediaPlayer&) = delete;
        MediaPlayer& operator=(const MediaPlayer&) = delete;

        // Открывает локальный медиафайл и запускает потоки декодирования/вывода звука.
        bool Open(const std::wstring& localPath, std::wstring& outError);
        void Close();

        void Play();
        void Pause();
        void TogglePlay();
        void Seek(double ms);
        void SetVolume(float volume01);
        void SetMuted(bool muted);
        void SetLoop(bool loop);

        bool IsPlaying() const;
        bool IsLoop() const;
        bool IsMuted() const;
        float Volume() const;
        bool HasVideo() const;
        bool HasAudio() const;
        double DurationMs() const;
        double PositionMs() const;
        bool IsEnded() const;
        std::wstring LastError() const;

        // Вызывается только из UI-потока. Возвращает true, если с прошлого вызова
        // появился новый декодированный кадр.
        bool TakeFrame(std::vector<BYTE>& outBgra, UINT& outWidth, UINT& outHeight, unsigned long long& outSerial);

    private:
        struct Impl;
        Impl* m_impl = nullptr;
    };

} // namespace rorno::native
