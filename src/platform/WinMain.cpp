#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <winhttp.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <objbase.h>

#include "AppController.hpp"
#include "AppSettings.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

    // ============================================================================
    // RAII обёртки
    // ============================================================================

    template <typename T>
    class ComPtr {
    public:
        ComPtr() = default;
        ~ComPtr() { reset(); }

        ComPtr(const ComPtr&) = delete;
        ComPtr& operator=(const ComPtr&) = delete;

        ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
        ComPtr& operator=(ComPtr&& other) noexcept {
            if (this != &other) {
                reset();
                ptr_ = other.ptr_;
                other.ptr_ = nullptr;
            }
            return *this;
        }

        void reset() {
            if (ptr_) {
                ptr_->Release();
                ptr_ = nullptr;
            }
        }

        T* get() const { return ptr_; }
        T* operator->() const { return ptr_; }
        T** put() { reset(); return &ptr_; }
        void attach(T* p) { reset(); ptr_ = p; }
        T* detach() { T* p = ptr_; ptr_ = nullptr; return p; }
        explicit operator bool() const { return ptr_ != nullptr; }

    private:
        T* ptr_ = nullptr;
    };

    class WinHttpHandle {
    public:
        WinHttpHandle() = default;
        explicit WinHttpHandle(HINTERNET h) : h_(h) {}
        ~WinHttpHandle() { reset(); }

        WinHttpHandle(const WinHttpHandle&) = delete;
        WinHttpHandle& operator=(const WinHttpHandle&) = delete;

        WinHttpHandle(WinHttpHandle&& other) noexcept : h_(other.h_) { other.h_ = nullptr; }
        WinHttpHandle& operator=(WinHttpHandle&& other) noexcept {
            if (this != &other) {
                reset();
                h_ = other.h_;
                other.h_ = nullptr;
            }
            return *this;
        }

        void reset(HINTERNET newHandle = nullptr) {
            if (h_ && h_ != newHandle) {
                WinHttpCloseHandle(h_);
            }
            h_ = newHandle;
        }

        HINTERNET get() const { return h_; }
        HINTERNET* put() { reset(); return &h_; }
        explicit operator bool() const { return h_ != nullptr; }

    private:
        HINTERNET h_ = nullptr;
    };

    // ============================================================================
    // Пул воркеров (ограниченный, с приоритетом)
    // ============================================================================

    class NetworkWorkerPool {
    public:
        using Task = std::function<void()>;

        explicit NetworkWorkerPool(size_t numThreads) {
            for (size_t i = 0; i < numThreads; ++i) {
                threads_.emplace_back([this]() { workerLoop(); });
            }
        }

        ~NetworkWorkerPool() {
            stop();
        }

        void enqueue(Task task, bool urgent = false) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (stop_) return;
                if (urgent) queue_.push_front(std::move(task));
                else queue_.push_back(std::move(task));
            }
            cv_.notify_one();
        }

        void stop() {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (stop_) return;
                stop_ = true;
            }
            cv_.notify_all();
            for (auto& t : threads_) {
                if (t.joinable()) t.join();
            }
            threads_.clear();
        }

    private:
        void workerLoop() {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool comInit = SUCCEEDED(hr);

            for (;;) {
                Task task;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    cv_.wait(lock, [this]() { return stop_ || !queue_.empty(); });
                    if (stop_) break;
                    task = std::move(queue_.front());
                    queue_.pop_front();
                }
                if (task) {
                    try {
                        task();
                    }
                    catch (...) {
                        // не даём исключению убить поток
                    }
                }
            }

            if (comInit) {
                CoUninitialize();
            }
        }

        std::vector<std::thread> threads_;
        std::deque<Task> queue_;
        std::mutex mutex_;
        std::condition_variable cv_;
        bool stop_ = false;
    };

    // ============================================================================
    // Кэши на поток: WinHTTP сессия и WIC фабрика
    // ============================================================================

    HINTERNET GetThreadWinHttpSession() {
        thread_local WinHttpHandle session;
        if (!session) {
            session.reset(WinHttpOpen(
                L"Rorno/2.4 (Windows)",
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0));
        }
        return session.get();
    }

    IWICImagingFactory* GetThreadWicFactory() {
        thread_local ComPtr<IWICImagingFactory> factory;
        if (!factory) {
            CoCreateInstance(
                CLSID_WICImagingFactory,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(factory.put()));
        }
        return factory.get();
    }

    // ============================================================================
    // Перечисления и структуры
    // ============================================================================

    enum ControlId : int {
        IDC_REFRESH_BTN = 1001,
        IDC_PREV_PAGE_BTN = 1002,
        IDC_NEXT_PAGE_BTN = 1003,
        IDC_SETTINGS_BTN = 1004
    };

    enum ActiveField : int {
        FIELD_NONE = 0,
        FIELD_QUERY = 1,
        FIELD_API_KEY = 2,
        FIELD_USER_ID = 3,
        FIELD_SET_API_KEY = 4,
        FIELD_SET_USER_ID = 5,
        FIELD_SET_QUERY = 6,
        FIELD_SET_TIMEOUT = 7,
        FIELD_SET_WIDTH = 8,
        FIELD_SET_HEIGHT = 9
    };

    enum AppMessage : UINT {
        WM_APP_SEARCH_DONE = WM_APP + 1,
        WM_APP_PREVIEW_READY = WM_APP + 2,
        WM_APP_FULLSCREEN_READY = WM_APP + 3
    };

    struct DecodedImage {
        UINT width = 0;
        UINT height = 0;
        std::vector<BYTE> bgraPremultiplied;
    };

    struct CardItem {
        size_t index = 0;
        std::wstring title;
        std::wstring subtitle;
        std::wstring previewUrl;
        std::wstring fullUrl;
        D2D1_RECT_F lastCardRect{};
        bool previewRequested = false;
        bool previewFailed = false;
        ComPtr<ID2D1Bitmap> d2dBitmap;
    };

    struct SearchResultPayload {
        bool ok = false;
        int page = 0;
        std::wstring query;
        std::wstring errorText;
        std::vector<CardItem> cards;
    };

    struct PreviewResultPayload {
        size_t cardIndex = 0;
        std::wstring previewUrl;
        bool ok = false;
        DecodedImage decoded;
    };

    struct FullscreenResultPayload {
        int generation = 0;
        size_t cardIndex = 0;
        std::wstring fullUrl;
        bool ok = false;
        DecodedImage decoded;
    };

    struct ParsedUrl {
        bool https = true;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        std::wstring host;
        std::wstring path;
    };

    struct SettingsModalRects {
        D2D1_RECT_F modalBox;
        D2D1_RECT_F apiKeyBox;
        D2D1_RECT_F userIdBox;
        D2D1_RECT_F queryBox;
        D2D1_RECT_F timeoutBox;
        D2D1_RECT_F widthBox;
        D2D1_RECT_F heightBox;
        D2D1_RECT_F maximizedBox;
        D2D1_RECT_F saveBtn;
        D2D1_RECT_F cancelBtn;
    };

    struct TopBarRects {
        D2D1_RECT_F queryBox;
        D2D1_RECT_F apiKeyBox;
        D2D1_RECT_F userIdBox;
    };

    // ============================================================================
    // Строковые и числовые утилиты
    // ============================================================================

    std::wstring Utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (len <= 0) return L"";
        std::wstring out(static_cast<size_t>(len), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
        return out;
    }

    std::string WideToUtf8(const std::wstring& ws) {
        if (ws.empty()) return "";
        const int len = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
        if (len <= 0) return "";
        std::string out(static_cast<size_t>(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), len, nullptr, nullptr);
        return out;
    }

    int ParseIntOrDefault(const std::wstring& ws, int defaultVal, int minVal, int maxVal) {
        if (ws.empty()) return defaultVal;
        long val = 0;
        bool anyDigit = false;
        for (wchar_t ch : ws) {
            if (ch >= L'0' && ch <= L'9') {
                anyDigit = true;
                val = val * 10 + (ch - L'0');
                if (val > maxVal) {
                    val = maxVal;
                    break;
                }
            }
        }
        if (!anyDigit) return defaultVal;
        return static_cast<int>(std::clamp<long>(val, minVal, maxVal));
    }

    // ============================================================================
    // Сеть
    // ============================================================================

    bool ParseHttpUrl(const std::wstring& url, ParsedUrl& out) {
        URL_COMPONENTSW uc{};
        uc.dwStructSize = sizeof(uc);

        wchar_t hostBuf[256]{};
        wchar_t pathBuf[2048]{};
        uc.lpszHostName = hostBuf;
        uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
        uc.lpszUrlPath = pathBuf;
        uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));

        if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
            return false;
        }

        out.https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
        out.port = uc.nPort != 0 ? uc.nPort : (out.https ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT);
        out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
        if (uc.dwUrlPathLength > 0) {
            out.path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
        }
        else {
            out.path = L"/";
        }
        if (uc.dwExtraInfoLength > 0) {
            out.path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
        }
        return !out.host.empty();
    }

    bool DownloadBytesWinHttp(const std::wstring& url, int timeoutSeconds, std::vector<BYTE>& outBytes) {
        ParsedUrl parsed{};
        if (!ParseHttpUrl(url, parsed)) return false;

        HINTERNET hSession = GetThreadWinHttpSession();
        if (!hSession) return false;

        const int timeoutMs = std::max(5, timeoutSeconds) * 1000;

        WinHttpHandle hConnect(WinHttpConnect(hSession, parsed.host.c_str(), parsed.port, 0));
        if (!hConnect) return false;

        const DWORD reqFlags = parsed.https ? WINHTTP_FLAG_SECURE : 0;
        WinHttpHandle hRequest(WinHttpOpenRequest(
            hConnect.get(),
            L"GET",
            parsed.path.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            reqFlags));
        if (!hRequest) return false;

        WinHttpSetTimeouts(hRequest.get(), timeoutMs, timeoutMs, timeoutMs, timeoutMs);

        if (!WinHttpSendRequest(
            hRequest.get(),
            WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(hRequest.get(), nullptr)) {
            return false;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(
            hRequest.get(),
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &statusCode,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX);

        if (statusCode < 200 || statusCode >= 300) return false;

        outBytes.clear();
        for (;;) {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(hRequest.get(), &available)) return false;
            if (available == 0) break;

            std::vector<BYTE> chunk(available);
            DWORD readBytes = 0;
            if (!WinHttpReadData(hRequest.get(), chunk.data(), available, &readBytes)) return false;
            outBytes.insert(outBytes.end(), chunk.begin(), chunk.begin() + readBytes);
        }

        return !outBytes.empty();
    }

    // ============================================================================
    // WIC декодирование
    // ============================================================================

    bool DecodeImageBytesWic(const std::vector<BYTE>& bytes, UINT maxDim, DecodedImage& outImg) {
        if (bytes.empty()) return false;

        IWICImagingFactory* wicFactory = GetThreadWicFactory();
        if (!wicFactory) return false;

        ComPtr<IWICStream> stream;
        if (FAILED(wicFactory->CreateStream(stream.put()))) return false;
        if (FAILED(stream->InitializeFromMemory(
            const_cast<BYTE*>(bytes.data()),
            static_cast<DWORD>(bytes.size())))) {
            return false;
        }

        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wicFactory->CreateDecoderFromStream(
            stream.get(),
            nullptr,
            WICDecodeMetadataCacheOnDemand,
            decoder.put()))) {
            return false;
        }

        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.put()))) return false;

        UINT origW = 0, origH = 0;
        frame->GetSize(&origW, &origH);
        if (origW == 0 || origH == 0) return false;

        UINT targetW = origW;
        UINT targetH = origH;
        if (maxDim > 0 && (origW > maxDim || origH > maxDim)) {
            if (origW >= origH) {
                targetW = maxDim;
                targetH = std::max<UINT>(1, static_cast<UINT>((static_cast<double>(origH) * maxDim) / origW));
            }
            else {
                targetH = maxDim;
                targetW = std::max<UINT>(1, static_cast<UINT>((static_cast<double>(origW) * maxDim) / origH));
            }
        }

        ComPtr<IWICBitmapScaler> scaler;
        IWICBitmapSource* source = frame.get();
        if (targetW != origW || targetH != origH) {
            if (SUCCEEDED(wicFactory->CreateBitmapScaler(scaler.put())) && scaler) {
                if (SUCCEEDED(scaler->Initialize(
                    frame.get(), targetW, targetH,
                    WICBitmapInterpolationModeFant))) {
                    source = scaler.get();
                }
            }
        }

        ComPtr<IWICFormatConverter> converter;
        if (FAILED(wicFactory->CreateFormatConverter(converter.put()))) return false;
        if (FAILED(converter->Initialize(
            source,
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom))) {
            return false;
        }

        const UINT stride = targetW * 4;
        outImg.width = targetW;
        outImg.height = targetH;
        outImg.bgraPremultiplied.resize(static_cast<size_t>(stride) * targetH);

        return SUCCEEDED(converter->CopyPixels(
            nullptr,
            stride,
            static_cast<UINT>(outImg.bgraPremultiplied.size()),
            outImg.bgraPremultiplied.data()));
    }

    // ============================================================================
    // Состояние приложения
    // ============================================================================

    struct WindowAppState {
        HWND mainHwnd = nullptr;
        HWND refreshBtnHwnd = nullptr;
        HWND prevBtnHwnd = nullptr;
        HWND nextBtnHwnd = nullptr;
        HWND settingsBtnHwnd = nullptr;

        NetworkWorkerPool* pool = nullptr;

        ComPtr<ID2D1Factory> d2dFactory;
        ComPtr<ID2D1HwndRenderTarget> renderTarget;
        ComPtr<IDWriteFactory> dwriteFactory;
        ComPtr<IDWriteTextFormat> titleFormat;
        ComPtr<IDWriteTextFormat> bodyFormat;
        ComPtr<IDWriteTextFormat> smallFormat;

        ComPtr<ID2D1SolidColorBrush> bgBrush;
        ComPtr<ID2D1SolidColorBrush> panelBrush;
        ComPtr<ID2D1SolidColorBrush> cardBrush;
        ComPtr<ID2D1SolidColorBrush> thumbBgBrush;
        ComPtr<ID2D1SolidColorBrush> overlayBrush;
        ComPtr<ID2D1SolidColorBrush> borderBrush;
        ComPtr<ID2D1SolidColorBrush> accentBrush;
        ComPtr<ID2D1SolidColorBrush> textBrush;
        ComPtr<ID2D1SolidColorBrush> mutedTextBrush;

        std::wstring searchQuery = L"cat";
        std::wstring apiKey;
        std::wstring userId;
        std::wstring statusText = L"Готово | Нажмите Настройки или кликните по карточке для полного экрана";
        int activeField = FIELD_QUERY;
        int timeoutSeconds = 30;
        int configuredWidth = 1280;
        int configuredHeight = 800;
        bool configuredMaximized = false;
        std::atomic<int> generationId{ 0 };
        bool isSearching = false;
        int currentPage = 0;
        int scrollOffsetY = 0;
        std::vector<CardItem> items{};

        std::atomic<bool> fullscreenOpen{ false };
        size_t fullscreenCardIndex = 0;
        std::atomic<int> fullscreenGeneration{ 0 };
        bool fullscreenLoading = false;
        bool fullscreenFailed = false;
        std::wstring fullscreenStatus;
        ComPtr<ID2D1Bitmap> fullscreenBitmap;

        bool settingsOpen = false;
        std::wstring draftApiKey;
        std::wstring draftUserId;
        std::wstring draftQuery;
        std::wstring draftTimeout;
        std::wstring draftWidth;
        std::wstring draftHeight;
        bool draftMaximized = false;

        std::mutex pendingMutex;
        SearchResultPayload* pendingSearch = nullptr;
        std::vector<PreviewResultPayload*> pendingPreviews{};
        FullscreenResultPayload* pendingFullscreen = nullptr;
    };

    // ============================================================================
    // Управление ресурсами
    // ============================================================================

    void ClearFullscreenBitmap(WindowAppState* state) {
        if (state) state->fullscreenBitmap.reset();
    }

    void ClearCardBitmaps(WindowAppState* state) {
        if (!state) return;
        for (auto& card : state->items) {
            card.d2dBitmap.reset();
        }
    }

    void SafeReleaseD2D(WindowAppState* state) {
        if (!state) return;
        ClearFullscreenBitmap(state);
        ClearCardBitmaps(state);
        for (auto& card : state->items) {
            card.previewRequested = false;
        }
        state->mutedTextBrush.reset();
        state->textBrush.reset();
        state->accentBrush.reset();
        state->borderBrush.reset();
        state->overlayBrush.reset();
        state->thumbBgBrush.reset();
        state->cardBrush.reset();
        state->panelBrush.reset();
        state->bgBrush.reset();
        state->renderTarget.reset();
    }

    void ReleaseAll(WindowAppState* state) {
        if (!state) return;
        SafeReleaseD2D(state);
        state->smallFormat.reset();
        state->bodyFormat.reset();
        state->titleFormat.reset();
        state->dwriteFactory.reset();
        state->d2dFactory.reset();

        std::lock_guard<std::mutex> lock(state->pendingMutex);
        delete state->pendingSearch;
        state->pendingSearch = nullptr;
        for (auto* p : state->pendingPreviews) delete p;
        state->pendingPreviews.clear();
        delete state->pendingFullscreen;
        state->pendingFullscreen = nullptr;
    }

    HRESULT EnsureDeviceResources(HWND hwnd, WindowAppState* state) {
        if (!state || !state->d2dFactory) return E_FAIL;
        if (state->renderTarget) return S_OK;

        RECT rc{};
        GetClientRect(hwnd, &rc);
        const UINT32 w = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
        const UINT32 h = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));

        HRESULT hr = state->d2dFactory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(w, h), D2D1_PRESENT_OPTIONS_NONE),
            state->renderTarget.put());
        if (FAILED(hr)) return hr;

        struct BrushSpec {
            ComPtr<ID2D1SolidColorBrush>* target;
            D2D1::ColorF color;
        };

        const BrushSpec specs[] = {
            { &state->bgBrush, D2D1::ColorF(0.06f, 0.07f, 0.09f, 1.0f) },
            { &state->panelBrush, D2D1::ColorF(0.10f, 0.11f, 0.14f, 1.0f) },
            { &state->cardBrush, D2D1::ColorF(0.13f, 0.15f, 0.19f, 1.0f) },
            { &state->thumbBgBrush, D2D1::ColorF(0.08f, 0.09f, 0.12f, 1.0f) },
            { &state->overlayBrush, D2D1::ColorF(0.03f, 0.04f, 0.05f, 0.94f) },
            { &state->borderBrush, D2D1::ColorF(0.24f, 0.27f, 0.33f, 1.0f) },
            { &state->accentBrush, D2D1::ColorF(0.95f, 0.45f, 0.10f, 1.0f) },
            { &state->textBrush, D2D1::ColorF(0.94f, 0.95f, 0.97f, 1.0f) },
            { &state->mutedTextBrush, D2D1::ColorF(0.62f, 0.66f, 0.72f, 1.0f) },
        };

        for (const auto& s : specs) {
            hr = state->renderTarget->CreateSolidColorBrush(s.color, s.target->put());
            if (FAILED(hr)) {
                SafeReleaseD2D(state);
                return hr;
            }
        }

        return S_OK;
    }

    // ============================================================================
    // Настройки
    // ============================================================================

    void PersistSettingsToDisk(HWND hwnd, WindowAppState* state, bool captureWindowRect) {
        if (!state) return;
        rorno::v2_4pc::config::AppSettings s = rorno::v2_4pc::config::AppSettings::load();
        s.api_key = WideToUtf8(state->apiKey);
        s.user_id = WideToUtf8(state->userId);
        s.last_query = WideToUtf8(state->searchQuery.empty() ? L"cat" : state->searchQuery);
        s.timeout_seconds = std::max(5, state->timeoutSeconds);

        if (captureWindowRect && hwnd && IsWindow(hwnd)) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            if (GetWindowPlacement(hwnd, &wp)) {
                const bool isMax = (wp.showCmd == SW_SHOWMAXIMIZED);
                state->configuredMaximized = isMax;
                s.window_maximized = isMax;

                const RECT r = wp.rcNormalPosition;
                const int rw = r.right - r.left;
                const int rh = r.bottom - r.top;
                if (rw >= 320 && rh >= 240) {
                    state->configuredWidth = rw;
                    state->configuredHeight = rh;
                    s.window_width = rw;
                    s.window_height = rh;
                }
            }
        }
        else {
            s.window_width = std::max(320, state->configuredWidth);
            s.window_height = std::max(240, state->configuredHeight);
            s.window_maximized = state->configuredMaximized;
        }

        s.save();
    }

    void OpenSettingsModal(WindowAppState* state) {
        if (!state) return;
        state->settingsOpen = true;
        state->draftApiKey = state->apiKey;
        state->draftUserId = state->userId;
        state->draftQuery = state->searchQuery;
        state->draftTimeout = std::to_wstring(state->timeoutSeconds);
        state->draftWidth = std::to_wstring(state->configuredWidth);
        state->draftHeight = std::to_wstring(state->configuredHeight);
        state->draftMaximized = state->configuredMaximized;
        state->activeField = FIELD_SET_API_KEY;
    }

    void CloseSettingsModal(WindowAppState* state, bool apply) {
        if (!state) return;
        if (apply) {
            state->apiKey = state->draftApiKey;
            state->userId = state->draftUserId;
            state->searchQuery = state->draftQuery.empty() ? L"cat" : state->draftQuery;
            state->timeoutSeconds = ParseIntOrDefault(state->draftTimeout, 30, 5, 300);
            const int prevW = state->configuredWidth;
            const int prevH = state->configuredHeight;
            const bool prevMax = state->configuredMaximized;

            state->configuredWidth = ParseIntOrDefault(state->draftWidth, 1280, 640, 7680);
            state->configuredHeight = ParseIntOrDefault(state->draftHeight, 800, 480, 4320);
            state->configuredMaximized = state->draftMaximized;

            PersistSettingsToDisk(state->mainHwnd, state, false);

            if (state->mainHwnd && IsWindow(state->mainHwnd)) {
                if (state->configuredMaximized != prevMax) {
                    ShowWindow(state->mainHwnd, state->configuredMaximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
                }
                if (!state->configuredMaximized && (state->configuredWidth != prevW || state->configuredHeight != prevH)) {
                    SetWindowPos(
                        state->mainHwnd, nullptr, 0, 0,
                        state->configuredWidth, state->configuredHeight,
                        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            state->statusText = L"Настройки сохранены (таймаут: " + std::to_wstring(state->timeoutSeconds) + L"с)";
        }
        state->settingsOpen = false;
        state->activeField = FIELD_QUERY;
    }

    // ============================================================================
    // Геометрия
    // ============================================================================

    SettingsModalRects GetSettingsModalRects(float width, float height) {
        const float modalW = std::min(580.0f, std::max(340.0f, width - 60.0f));
        const float modalH = std::min(470.0f, std::max(360.0f, height - 80.0f));
        const float left = (width - modalW) * 0.5f;
        const float top = (height - modalH) * 0.5f;
        const float right = left + modalW;
        const float bottom = top + modalH;

        const float labelW = 190.0f;
        const float fieldLeft = left + 20.0f + labelW;
        const float fieldRight = right - 20.0f;
        const float fieldH = 32.0f;
        const float rowGap = 42.0f;
        const float firstY = top + 64.0f;

        SettingsModalRects r{};
        r.modalBox = D2D1::RectF(left, top, right, bottom);
        r.apiKeyBox = D2D1::RectF(fieldLeft, firstY, fieldRight, firstY + fieldH);
        r.userIdBox = D2D1::RectF(fieldLeft, firstY + rowGap, fieldRight, firstY + rowGap + fieldH);
        r.queryBox = D2D1::RectF(fieldLeft, firstY + rowGap * 2.0f, fieldRight, firstY + rowGap * 2.0f + fieldH);
        r.timeoutBox = D2D1::RectF(fieldLeft, firstY + rowGap * 3.0f, fieldLeft + 120.0f, firstY + rowGap * 3.0f + fieldH);
        r.widthBox = D2D1::RectF(fieldLeft, firstY + rowGap * 4.0f, fieldLeft + 120.0f, firstY + rowGap * 4.0f + fieldH);
        r.heightBox = D2D1::RectF(fieldLeft + 136.0f, firstY + rowGap * 4.0f, fieldLeft + 256.0f, firstY + rowGap * 4.0f + fieldH);
        r.maximizedBox = D2D1::RectF(left + 20.0f, firstY + rowGap * 5.0f + 4.0f, left + 24.0f + 220.0f, firstY + rowGap * 5.0f + 28.0f);

        const float btnW = 130.0f;
        const float btnH = 34.0f;
        const float btnY = bottom - 50.0f;
        r.cancelBtn = D2D1::RectF(right - 20.0f - btnW, btnY, right - 20.0f, btnY + btnH);
        r.saveBtn = D2D1::RectF(right - 32.0f - btnW * 2.0f, btnY, right - 32.0f - btnW, btnY + btnH);
        return r;
    }

    D2D1_RECT_F GetCloseFullscreenRect(float width) {
        return D2D1::RectF(std::max(140.0f, width - 166.0f), 14.0f, std::max(260.0f, width - 20.0f), 46.0f);
    }

    TopBarRects GetTopBarRects(float width) {
        const float rightControlsStart = std::max(540.0f, width - 460.0f);
        const float availForInputs = std::max(260.0f, rightControlsStart - 205.0f);

        const float queryW = std::max(110.0f, availForInputs * 0.36f);
        const float apiW = std::max(110.0f, availForInputs * 0.38f);
        const float uidW = std::max(70.0f, availForInputs - queryW - apiW - 16.0f);

        const float qLeft = 195.0f;
        const float qRight = qLeft + queryW;
        const float kLeft = qRight + 8.0f;
        const float kRight = kLeft + apiW;
        const float uLeft = kRight + 8.0f;
        const float uRight = std::min(rightControlsStart - 10.0f, uLeft + uidW);

        TopBarRects r{};
        r.queryBox = D2D1::RectF(qLeft, 15.0f, qRight, 45.0f);
        r.apiKeyBox = D2D1::RectF(kLeft, 15.0f, kRight, 45.0f);
        r.userIdBox = D2D1::RectF(uLeft, 15.0f, std::max(uLeft + 60.0f, uRight), 45.0f);
        return r;
    }

    bool PointInRect(float px, float py, const D2D1_RECT_F& r) {
        return px >= r.left && px <= r.right && py >= r.top && py <= r.bottom;
    }

    // ============================================================================
    // Работа с буфером обмена
    // ============================================================================

    std::wstring* GetActiveBuffer(WindowAppState* state) {
        if (!state) return nullptr;
        switch (state->activeField) {
        case FIELD_QUERY: return &state->searchQuery;
        case FIELD_API_KEY: return &state->apiKey;
        case FIELD_USER_ID: return &state->userId;
        case FIELD_SET_API_KEY: return &state->draftApiKey;
        case FIELD_SET_USER_ID: return &state->draftUserId;
        case FIELD_SET_QUERY: return &state->draftQuery;
        case FIELD_SET_TIMEOUT: return &state->draftTimeout;
        case FIELD_SET_WIDTH: return &state->draftWidth;
        case FIELD_SET_HEIGHT: return &state->draftHeight;
        default: return nullptr;
        }
    }

    bool IsNumericOnlyField(int field) {
        return field == FIELD_SET_TIMEOUT || field == FIELD_SET_WIDTH || field == FIELD_SET_HEIGHT;
    }

    void PasteFromClipboard(HWND hwnd, WindowAppState* state) {
        std::wstring* target = GetActiveBuffer(state);
        if (!target || !OpenClipboard(hwnd)) return;

        const bool numericOnly = IsNumericOnlyField(state->activeField);

        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            const wchar_t* pszText = static_cast<const wchar_t*>(GlobalLock(hData));
            if (pszText) {
                std::wstring pasted(pszText);
                GlobalUnlock(hData);

                std::wstring cleaned;
                cleaned.reserve(pasted.size());
                for (wchar_t ch : pasted) {
                    if (numericOnly) {
                        if (ch >= L'0' && ch <= L'9') cleaned.push_back(ch);
                    }
                    else if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
                        if (cleaned.empty() || cleaned.back() != L' ') cleaned.push_back(L' ');
                    }
                    else if (ch >= 32) {
                        cleaned.push_back(ch);
                    }
                }
                if (!numericOnly) {
                    while (!cleaned.empty() && cleaned.front() == L' ') cleaned.erase(cleaned.begin());
                    while (!cleaned.empty() && cleaned.back() == L' ') cleaned.pop_back();
                }

                if (!cleaned.empty()) {
                    target->append(cleaned);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
        }
        CloseClipboard();
    }

    void CopyActiveFieldToClipboard(HWND hwnd, WindowAppState* state) {
        const std::wstring* src = GetActiveBuffer(state);
        if (!src || src->empty() || !OpenClipboard(hwnd)) return;

        EmptyClipboard();
        const size_t bytes = (src->size() + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hMem) {
            void* dst = GlobalLock(hMem);
            if (dst) {
                memcpy(dst, src->c_str(), bytes);
                GlobalUnlock(hMem);
                if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
                    GlobalFree(hMem);
                }
            }
            else {
                GlobalFree(hMem);
            }
        }
        CloseClipboard();
    }

    // ============================================================================
    // Прототипы функций, используемых в отрисовке
    // ============================================================================

    void RequestPreviewForCard(HWND hwnd, WindowAppState* state, size_t idx, int expectedGen);
    void LayoutChildControls(HWND hwnd, WindowAppState* state);
    void StartAsyncSearch(HWND hwnd, WindowAppState* state, int targetPage);
    void OpenFullscreenForCard(HWND hwnd, WindowAppState* state, size_t idx);
    void CloseFullscreenViewer(HWND hwnd, WindowAppState* state);

    // ============================================================================
    // Отрисовка: примитивы
    // ============================================================================

    void DrawString(
        ID2D1HwndRenderTarget* rt,
        const std::wstring& text,
        IDWriteTextFormat* fmt,
        const D2D1_RECT_F& rect,
        ID2D1SolidColorBrush* brush) {
        if (!rt || !fmt || !brush || text.empty()) return;
        rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmt, rect, brush,
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void DrawFittedBitmap(ID2D1HwndRenderTarget* rt, ID2D1Bitmap* bmp, const D2D1_RECT_F& box) {
        if (!rt || !bmp) return;
        const D2D1_SIZE_F bmpSize = bmp->GetSize();
        if (bmpSize.width <= 0.0f || bmpSize.height <= 0.0f) return;

        const float boxW = std::max(1.0f, box.right - box.left);
        const float boxH = std::max(1.0f, box.bottom - box.top);
        const float scale = std::min(boxW / bmpSize.width, boxH / bmpSize.height);
        const float drawW = bmpSize.width * scale;
        const float drawH = bmpSize.height * scale;
        const float dx = box.left + (boxW - drawW) * 0.5f;
        const float dy = box.top + (boxH - drawH) * 0.5f;

        rt->DrawBitmap(bmp, D2D1::RectF(dx, dy, dx + drawW, dy + drawH));
    }

    void DrawInputBox(
        ID2D1HwndRenderTarget* rt,
        WindowAppState* state,
        int fieldId,
        const D2D1_RECT_F& rect,
        const std::wstring& value,
        const std::wstring& placeholder) {
        const bool isActive = (state->activeField == fieldId);
        rt->FillRectangle(rect, state->cardBrush.get());
        rt->DrawRectangle(rect, isActive ? state->accentBrush.get() : state->borderBrush.get(),
            isActive ? 2.0f : 1.0f);
        const std::wstring disp = value.empty() ? placeholder : (value + (isActive ? L"|" : L""));
        DrawString(
            rt, disp, state->smallFormat.get(),
            D2D1::RectF(rect.left + 8.0f, rect.top + 7.0f, rect.right - 8.0f, rect.bottom - 4.0f),
            value.empty() ? state->mutedTextBrush.get() : state->textBrush.get());
    }

    // ============================================================================
    // Отрисовка: оверлей настроек
    // ============================================================================

    void OnPaintSettingsOverlay(ID2D1HwndRenderTarget* rt, WindowAppState* state, float w, float h) {
        if (!rt || !state || !state->settingsOpen) return;

        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), state->overlayBrush.get());

        const SettingsModalRects r = GetSettingsModalRects(w, h);
        rt->FillRectangle(r.modalBox, state->panelBrush.get());
        rt->DrawRectangle(r.modalBox, state->borderBrush.get(), 1.5f);

        DrawString(
            rt, L"Настройки приложения", state->titleFormat.get(),
            D2D1::RectF(r.modalBox.left + 20.0f, r.modalBox.top + 16.0f,
                r.modalBox.right - 20.0f, r.modalBox.top + 50.0f),
            state->textBrush.get());

        const float labelLeft = r.modalBox.left + 20.0f;
        const float labelRight = r.apiKeyBox.left - 10.0f;

        DrawString(rt, L"API Key:", state->bodyFormat.get(),
            D2D1::RectF(labelLeft, r.apiKeyBox.top + 5.0f, labelRight, r.apiKeyBox.bottom),
            state->textBrush.get());
        DrawInputBox(rt, state, FIELD_SET_API_KEY, r.apiKeyBox, state->draftApiKey, L"Введите API Key...");

        DrawString(rt, L"User ID:", state->bodyFormat.get(),
            D2D1::RectF(labelLeft, r.userIdBox.top + 5.0f, labelRight, r.userIdBox.bottom),
            state->textBrush.get());
        DrawInputBox(rt, state, FIELD_SET_USER_ID, r.userIdBox, state->draftUserId, L"Введите User ID...");

        DrawString(rt, L"Тег по умолчанию:", state->bodyFormat.get(),
            D2D1::RectF(labelLeft, r.queryBox.top + 5.0f, labelRight, r.queryBox.bottom),
            state->textBrush.get());
        DrawInputBox(rt, state, FIELD_SET_QUERY, r.queryBox, state->draftQuery, L"cat");

        DrawString(rt, L"Таймаут сети (сек):", state->bodyFormat.get(),
            D2D1::RectF(labelLeft, r.timeoutBox.top + 5.0f, labelRight, r.timeoutBox.bottom),
            state->textBrush.get());
        DrawInputBox(rt, state, FIELD_SET_TIMEOUT, r.timeoutBox, state->draftTimeout, L"30");

        DrawString(rt, L"Окно (Ш x В):", state->bodyFormat.get(),
            D2D1::RectF(labelLeft, r.widthBox.top + 5.0f, labelRight, r.widthBox.bottom),
            state->textBrush.get());
        DrawInputBox(rt, state, FIELD_SET_WIDTH, r.widthBox, state->draftWidth, L"1280");
        DrawInputBox(rt, state, FIELD_SET_HEIGHT, r.heightBox, state->draftHeight, L"800");

        rt->FillRectangle(r.maximizedBox,
            state->draftMaximized ? state->accentBrush.get() : state->cardBrush.get());
        rt->DrawRectangle(r.maximizedBox, state->borderBrush.get(), 1.0f);
        DrawString(
            rt,
            state->draftMaximized ? L"[X] На весь экран при запуске" : L"[ ] На весь экран при запуске",
            state->bodyFormat.get(),
            D2D1::RectF(r.maximizedBox.left + 8.0f, r.maximizedBox.top + 2.0f,
                r.maximizedBox.right + 80.0f, r.maximizedBox.bottom + 4.0f),
            state->textBrush.get());

        rt->FillRectangle(r.saveBtn, state->accentBrush.get());
        DrawString(rt, L"Сохранить", state->bodyFormat.get(),
            D2D1::RectF(r.saveBtn.left + 26.0f, r.saveBtn.top + 6.0f, r.saveBtn.right - 8.0f, r.saveBtn.bottom),
            state->textBrush.get());

        rt->FillRectangle(r.cancelBtn, state->cardBrush.get());
        rt->DrawRectangle(r.cancelBtn, state->borderBrush.get(), 1.0f);
        DrawString(rt, L"Отмена", state->bodyFormat.get(),
            D2D1::RectF(r.cancelBtn.left + 34.0f, r.cancelBtn.top + 6.0f, r.cancelBtn.right - 8.0f, r.cancelBtn.bottom),
            state->textBrush.get());
    }

    // ============================================================================
    // Отрисовка: полноэкранный просмотр
    // ============================================================================

    void OnPaintFullscreenOverlay(ID2D1HwndRenderTarget* rt, WindowAppState* state, float w, float h) {
        if (!rt || !state || !state->fullscreenOpen.load()) return;

        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), state->overlayBrush.get());

        const float topBarH = 60.0f;
        const float bottomBarH = 40.0f;

        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, topBarH), state->panelBrush.get());
        rt->DrawLine(D2D1::Point2F(0.0f, topBarH), D2D1::Point2F(w, topBarH),
            state->borderBrush.get(), 1.0f);

        std::wstring headerTitle = L"Полноэкранный просмотр";
        if (state->fullscreenCardIndex < state->items.size()) {
            headerTitle = state->items[state->fullscreenCardIndex].title + L" — " +
                state->items[state->fullscreenCardIndex].subtitle;
        }
        DrawString(rt, headerTitle, state->bodyFormat.get(),
            D2D1::RectF(20.0f, 16.0f, std::max(240.0f, w - 185.0f), 46.0f),
            state->textBrush.get());

        const D2D1_RECT_F closeRect = GetCloseFullscreenRect(w);
        rt->FillRectangle(closeRect, state->accentBrush.get());
        DrawString(rt, L"Закрыть (ESC)", state->smallFormat.get(),
            D2D1::RectF(closeRect.left + 16.0f, closeRect.top + 8.0f,
                closeRect.right - 8.0f, closeRect.bottom - 4.0f),
            state->textBrush.get());

        const D2D1_RECT_F viewBox = D2D1::RectF(24.0f, topBarH + 16.0f, w - 24.0f, h - bottomBarH - 12.0f);
        if (state->fullscreenBitmap) {
            DrawFittedBitmap(rt, state->fullscreenBitmap.get(), viewBox);
        }
        else {
            const std::wstring msg = state->fullscreenFailed
                ? (state->fullscreenStatus.empty() ? L"Не удалось загрузить изображение" : state->fullscreenStatus)
                : (state->fullscreenStatus.empty() ? L"Загрузка..." : state->fullscreenStatus);
            DrawString(rt, msg, state->bodyFormat.get(),
                D2D1::RectF(viewBox.left, (viewBox.top + viewBox.bottom) * 0.5f - 14.0f,
                    viewBox.right, (viewBox.top + viewBox.bottom) * 0.5f + 24.0f),
                state->mutedTextBrush.get());
        }

        rt->FillRectangle(D2D1::RectF(0.0f, h - bottomBarH, w, h), state->panelBrush.get());
        rt->DrawLine(D2D1::Point2F(0.0f, h - bottomBarH), D2D1::Point2F(w, h - bottomBarH),
            state->borderBrush.get(), 1.0f);
        std::wstring urlText;
        if (state->fullscreenCardIndex < state->items.size()) {
            urlText = !state->items[state->fullscreenCardIndex].fullUrl.empty()
                ? state->items[state->fullscreenCardIndex].fullUrl
                : state->items[state->fullscreenCardIndex].previewUrl;
        }
        DrawString(rt, urlText.empty() ? L"ESC — вернуться к списку" : urlText, state->smallFormat.get(),
            D2D1::RectF(18.0f, h - bottomBarH + 10.0f, w - 18.0f, h - 6.0f),
            state->mutedTextBrush.get());
    }

    // ============================================================================
    // Отрисовка: основная сцена
    // ============================================================================

    void PaintCardGrid(HWND hwnd, ID2D1HwndRenderTarget* rt, WindowAppState* state, float w, float h,
        float contentTop, float contentBottom, int cols, float cardW, float cardH,
        float thumbH, float marginX, float gap) {
        (void)h;
        if (state->items.empty()) {
            DrawString(
                rt,
                state->isSearching
                ? L"Загрузка постов..."
                : L"Посты не отображаются. Проверьте статус внизу или введите тег и нажмите Enter / Обновить (F5).",
                state->bodyFormat.get(),
                D2D1::RectF(marginX, 60.0f + 24.0f, w - marginX, 60.0f + 70.0f),
                state->mutedTextBrush.get());
        }

        const int currentGen = state->generationId.load();

        for (size_t i = 0; i < state->items.size(); ++i) {
            state->items[i].lastCardRect = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);

            const int row = static_cast<int>(i) / cols;
            const int col = static_cast<int>(i) % cols;
            const float x = marginX + static_cast<float>(col) * (cardW + gap);
            const float y = contentTop + static_cast<float>(row) * (cardH + gap);

            if (y + cardH < 60.0f - 220.0f || y > contentBottom + 220.0f) continue;

            RequestPreviewForCard(hwnd, state, i, currentGen);

            const D2D1_RECT_F cardRect = D2D1::RectF(x, y, x + cardW, y + cardH);
            state->items[i].lastCardRect = cardRect;
            rt->FillRectangle(cardRect, state->cardBrush.get());
            rt->DrawRectangle(cardRect, state->borderBrush.get(), 1.0f);

            const D2D1_RECT_F thumbRect = D2D1::RectF(x + 10.0f, y + 10.0f, x + cardW - 10.0f, y + 10.0f + thumbH);
            rt->FillRectangle(thumbRect, state->thumbBgBrush.get());

            if (state->items[i].d2dBitmap) {
                DrawFittedBitmap(rt, state->items[i].d2dBitmap.get(), thumbRect);
            }
            else {
                const std::wstring ph = state->items[i].previewFailed
                    ? L"Нет превью"
                    : (state->items[i].previewUrl.empty() ? L"Без URL превью" : L"Загрузка превью...");
                DrawString(rt, ph, state->smallFormat.get(),
                    D2D1::RectF(thumbRect.left + 8.0f, thumbRect.top + (thumbH * 0.4f),
                        thumbRect.right - 8.0f, thumbRect.bottom - 8.0f),
                    state->mutedTextBrush.get());
            }

            const float textTop = thumbRect.bottom + 8.0f;
            DrawString(rt, state->items[i].title, state->bodyFormat.get(),
                D2D1::RectF(x + 12.0f, textTop, x + cardW - 12.0f, textTop + 26.0f),
                state->textBrush.get());
            DrawString(rt, state->items[i].subtitle, state->smallFormat.get(),
                D2D1::RectF(x + 12.0f, textTop + 28.0f, x + cardW - 12.0f, y + cardH - 8.0f),
                state->mutedTextBrush.get());
        }
    }

    void OnPaint(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        if (FAILED(EnsureDeviceResources(hwnd, state))) {
            ValidateRect(hwnd, nullptr);
            return;
        }

        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
        const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));

        auto* rt = state->renderTarget.get();
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0.06f, 0.07f, 0.09f, 1.0f));

        const float topBarH = 60.0f;
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, topBarH), state->panelBrush.get());
        rt->DrawLine(D2D1::Point2F(0.0f, topBarH), D2D1::Point2F(w, topBarH),
            state->borderBrush.get(), 1.0f);

        DrawString(rt, L"RORNO v2.4 PC", state->titleFormat.get(),
            D2D1::RectF(18.0f, 15.0f, 190.0f, 45.0f), state->textBrush.get());

        const TopBarRects bars = GetTopBarRects(w);
        DrawInputBox(rt, state, FIELD_QUERY, bars.queryBox, state->searchQuery, L"Тег (cat)...");
        DrawInputBox(rt, state, FIELD_API_KEY, bars.apiKeyBox, state->apiKey, L"API Key...");
        DrawInputBox(rt, state, FIELD_USER_ID, bars.userIdBox, state->userId, L"User ID...");

        const float bottomBarH = 34.0f;
        const float contentTop = topBarH + 16.0f - static_cast<float>(state->scrollOffsetY);
        const float contentBottom = h - bottomBarH - 8.0f;
        const float marginX = 20.0f;
        const float gap = 14.0f;
        const int cols = std::max(1, static_cast<int>((w - marginX * 2.0f + gap) / 280.0f));
        const float cardW = (w - marginX * 2.0f - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float cardH = 240.0f;
        const float thumbH = 156.0f;

        rt->PushAxisAlignedClip(D2D1::RectF(0.0f, topBarH + 1.0f, w, h - bottomBarH),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        PaintCardGrid(hwnd, rt, state, w, h, contentTop, contentBottom, cols, cardW, cardH,
            thumbH, marginX, gap);

        rt->PopAxisAlignedClip();

        rt->FillRectangle(D2D1::RectF(0.0f, h - bottomBarH, w, h), state->panelBrush.get());
        rt->DrawLine(D2D1::Point2F(0.0f, h - bottomBarH), D2D1::Point2F(w, h - bottomBarH),
            state->borderBrush.get(), 1.0f);
        DrawString(rt, state->statusText, state->smallFormat.get(),
            D2D1::RectF(16.0f, h - bottomBarH + 8.0f, w - 16.0f, h - 4.0f),
            state->mutedTextBrush.get());

        if (state->fullscreenOpen.load()) {
            OnPaintFullscreenOverlay(rt, state, w, h);
        }
        if (state->settingsOpen) {
            OnPaintSettingsOverlay(rt, state, w, h);
        }

        const HRESULT endHr = rt->EndDraw();
        if (endHr == D2DERR_RECREATE_TARGET) {
            SafeReleaseD2D(state);
        }
        ValidateRect(hwnd, nullptr);
    }

    // ============================================================================
    // Полноэкранный просмотр
    // ============================================================================

    void CloseFullscreenViewer(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        state->fullscreenOpen.store(false);
        state->fullscreenLoading = false;
        state->fullscreenFailed = false;
        state->fullscreenStatus.clear();
        state->fullscreenGeneration.fetch_add(1);
        ClearFullscreenBitmap(state);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void OpenFullscreenForCard(HWND hwnd, WindowAppState* state, size_t idx) {
        if (!state || idx >= state->items.size()) return;
        if (!state->pool) return;

        const CardItem& card = state->items[idx];
        ClearFullscreenBitmap(state);

        state->fullscreenOpen.store(true);
        state->fullscreenCardIndex = idx;
        state->fullscreenFailed = false;
        const int fsGen = state->fullscreenGeneration.fetch_add(1) + 1;

        const std::wstring targetUrl = !card.fullUrl.empty() ? card.fullUrl : card.previewUrl;
        if (targetUrl.empty()) {
            state->fullscreenLoading = false;
            state->fullscreenFailed = true;
            state->fullscreenStatus = L"Нет ссылки на изображение для этого поста";
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }

        state->fullscreenLoading = true;
        state->fullscreenStatus = L"Загрузка полного изображения...";
        InvalidateRect(hwnd, nullptr, FALSE);

        const int timeoutCopy = state->timeoutSeconds;
        const std::wstring fallbackUrl = card.previewUrl;

        state->pool->enqueue([hwnd, state, idx, targetUrl, fallbackUrl, timeoutCopy, fsGen]() {
            if (state->fullscreenGeneration.load() != fsGen || !state->fullscreenOpen.load()) return;

            auto* res = new FullscreenResultPayload();
            res->generation = fsGen;
            res->cardIndex = idx;
            res->fullUrl = targetUrl;

            std::vector<BYTE> bytes;
            bool downloaded = DownloadBytesWinHttp(targetUrl, timeoutCopy, bytes);
            bool decoded = downloaded && DecodeImageBytesWic(bytes, 1920, res->decoded);

            if (!decoded && !fallbackUrl.empty() && fallbackUrl != targetUrl) {
                bytes.clear();
                if (DownloadBytesWinHttp(fallbackUrl, timeoutCopy, bytes) &&
                    DecodeImageBytesWic(bytes, 1920, res->decoded)) {
                    res->fullUrl = fallbackUrl;
                    decoded = true;
                }
            }

            res->ok = decoded;

            if (state->fullscreenGeneration.load() != fsGen || !state->fullscreenOpen.load()) {
                delete res;
                return;
            }

            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                delete state->pendingFullscreen;
                state->pendingFullscreen = res;
            }
            PostMessageW(hwnd, WM_APP_FULLSCREEN_READY, 0, 0);
            });
    }

    // ============================================================================
    // Превью
    // ============================================================================

    void RequestPreviewForCard(HWND hwnd, WindowAppState* state, size_t idx, int expectedGen) {
        if (!state || idx >= state->items.size() || !state->pool) return;

        CardItem& card = state->items[idx];
        if (card.previewRequested || card.previewFailed || card.d2dBitmap || card.previewUrl.empty()) return;

        card.previewRequested = true;
        const std::wstring urlCopy = card.previewUrl;
        const int timeoutCopy = state->timeoutSeconds;

        state->pool->enqueue([hwnd, state, idx, urlCopy, timeoutCopy, expectedGen]() {
            if (state->generationId.load() != expectedGen) return;

            auto* res = new PreviewResultPayload();
            res->cardIndex = idx;
            res->previewUrl = urlCopy;

            std::vector<BYTE> rawBytes;
            if (DownloadBytesWinHttp(urlCopy, timeoutCopy, rawBytes) &&
                DecodeImageBytesWic(rawBytes, 420, res->decoded)) {
                res->ok = true;
            }

            if (state->generationId.load() != expectedGen) {
                delete res;
                return;
            }

            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                state->pendingPreviews.push_back(res);
            }
            PostMessageW(hwnd, WM_APP_PREVIEW_READY, 0, 0);
            });
    }

    // ============================================================================
    // Поиск
    // ============================================================================

    std::vector<CardItem> BuildCardsFromController() {
        std::vector<CardItem> out;
        const auto& loadedPosts = rorno::v2_4pc::core::AppController::posts();
        out.reserve(loadedPosts.size());

        for (size_t i = 0; i < loadedPosts.size(); ++i) {
            const auto& p = loadedPosts[i];
            CardItem card;
            card.index = i;
            card.title = p.id.empty() ? L"Post" : (L"Post #" + Utf8ToWide(p.id));

            std::wstring meta;
            if (p.width > 0 && p.height > 0) {
                meta += std::to_wstring(p.width) + L"x" + std::to_wstring(p.height);
            }
            if (!p.tags.empty()) {
                if (!meta.empty()) meta += L" | ";
                meta += Utf8ToWide(p.tags[0]);
                if (p.tags.size() > 1) meta += L" +" + std::to_wstring(p.tags.size() - 1);
            }
            if (meta.empty()) {
                meta = !p.preview_url.empty() ? Utf8ToWide(p.preview_url) : Utf8ToWide(p.file_url);
            }
            card.subtitle = meta;

            if (!p.preview_url.empty()) card.previewUrl = Utf8ToWide(p.preview_url);
            else if (!p.sample_url.empty()) card.previewUrl = Utf8ToWide(p.sample_url);
            else if (!p.file_url.empty()) card.previewUrl = Utf8ToWide(p.file_url);

            if (!p.file_url.empty()) card.fullUrl = Utf8ToWide(p.file_url);
            else if (!p.sample_url.empty()) card.fullUrl = Utf8ToWide(p.sample_url);
            else if (!p.preview_url.empty()) card.fullUrl = Utf8ToWide(p.preview_url);

            out.push_back(std::move(card));
        }
        return out;
    }

    void StartAsyncSearch(HWND hwnd, WindowAppState* state, int targetPage) {
        if (!state || state->isSearching || !state->pool) return;

        CloseFullscreenViewer(hwnd, state);
        state->settingsOpen = false;
        PersistSettingsToDisk(hwnd, state, false);

        const int pageToLoad = std::max(0, targetPage);
        const std::wstring wideQuery = state->searchQuery.empty() ? L"cat" : state->searchQuery;
        const std::string utf8Query = WideToUtf8(wideQuery);
        const int gen = state->generationId.fetch_add(1) + 1;

        state->isSearching = true;
        state->statusText = L"Поиск \"" + wideQuery + L"\" (стр. " + std::to_wstring(pageToLoad) + L")...";
        if (state->refreshBtnHwnd) EnableWindow(state->refreshBtnHwnd, FALSE);
        if (state->prevBtnHwnd) EnableWindow(state->prevBtnHwnd, FALSE);
        if (state->nextBtnHwnd) EnableWindow(state->nextBtnHwnd, FALSE);
        if (state->settingsBtnHwnd) EnableWindow(state->settingsBtnHwnd, FALSE);
        InvalidateRect(hwnd, nullptr, FALSE);

        state->pool->enqueue([hwnd, state, wideQuery, utf8Query, pageToLoad, gen]() {
            if (state->generationId.load() != gen) return;

            rorno::v2_4pc::core::AppController::search(utf8Query, pageToLoad);

            auto* payload = new SearchResultPayload();
            payload->query = wideQuery;
            payload->page = pageToLoad;
            payload->errorText = Utf8ToWide(rorno::v2_4pc::core::AppController::last_error());
            payload->ok = payload->errorText.empty();
            if (payload->ok) {
                payload->cards = BuildCardsFromController();
            }

            if (state->generationId.load() != gen) {
                delete payload;
                return;
            }

            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                delete state->pendingSearch;
                state->pendingSearch = payload;
            }
            PostMessageW(hwnd, WM_APP_SEARCH_DONE, 0, 0);
            }, true); // urgent
    }

    // ============================================================================
    // Layout дочерних кнопок
    // ============================================================================

    void LayoutChildControls(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        const BOOL showTopButtons = (!state->fullscreenOpen.load() && !state->settingsOpen) ? TRUE : FALSE;
        if (state->refreshBtnHwnd) ShowWindow(state->refreshBtnHwnd, showTopButtons ? SW_SHOW : SW_HIDE);
        if (state->nextBtnHwnd) ShowWindow(state->nextBtnHwnd, showTopButtons ? SW_SHOW : SW_HIDE);
        if (state->prevBtnHwnd) ShowWindow(state->prevBtnHwnd, showTopButtons ? SW_SHOW : SW_HIDE);
        if (state->settingsBtnHwnd) ShowWindow(state->settingsBtnHwnd, showTopButtons ? SW_SHOW : SW_HIDE);

        if (!showTopButtons) return;

        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int w = std::max<int>(720, rc.right - rc.left);

        const int btnH = 30;
        const int btnY = 15;
        const int refreshW = 126;
        const int pageBtnW = 86;
        const int settingsW = 112;

        const int refreshX = w - refreshW - 16;
        const int nextX = refreshX - pageBtnW - 8;
        const int prevX = nextX - pageBtnW - 8;
        const int settingsX = prevX - settingsW - 10;

        if (state->refreshBtnHwnd) MoveWindow(state->refreshBtnHwnd, refreshX, btnY, refreshW, btnH, TRUE);
        if (state->nextBtnHwnd) MoveWindow(state->nextBtnHwnd, nextX, btnY, pageBtnW, btnH, TRUE);
        if (state->prevBtnHwnd) MoveWindow(state->prevBtnHwnd, prevX, btnY, pageBtnW, btnH, TRUE);
        if (state->settingsBtnHwnd) MoveWindow(state->settingsBtnHwnd, settingsX, btnY, settingsW, btnH, TRUE);
    }

    // ============================================================================
    // Обработчики сообщений
    // ============================================================================

    void HandleSearchDone(HWND hwnd, WindowAppState* state) {
        if (!state) return;

        SearchResultPayload* payload = nullptr;
        {
            std::lock_guard<std::mutex> lock(state->pendingMutex);
            payload = state->pendingSearch;
            state->pendingSearch = nullptr;
            for (auto* p : state->pendingPreviews) delete p;
            state->pendingPreviews.clear();
        }

        state->isSearching = false;
        if (state->refreshBtnHwnd) EnableWindow(state->refreshBtnHwnd, TRUE);
        if (state->prevBtnHwnd) EnableWindow(state->prevBtnHwnd, TRUE);
        if (state->nextBtnHwnd) EnableWindow(state->nextBtnHwnd, TRUE);
        if (state->settingsBtnHwnd) EnableWindow(state->settingsBtnHwnd, TRUE);

        if (payload) {
            ClearCardBitmaps(state);
            state->currentPage = payload->page;
            if (!payload->ok) {
                state->statusText = L"Ошибка [" + payload->query + L", стр. " +
                    std::to_wstring(payload->page) + L"]: " + payload->errorText;
            }
            else {
                state->scrollOffsetY = 0;
                state->items = std::move(payload->cards);
                state->statusText = L"Постов: " + std::to_wstring(state->items.size()) +
                    L" | query: \"" + payload->query + L"\" | стр. " + std::to_wstring(state->currentPage);
            }
            delete payload;
        }

        LayoutChildControls(hwnd, state);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void HandlePreviewReady(HWND hwnd, WindowAppState* state) {
        if (!state) return;

        std::vector<PreviewResultPayload*> batch;
        {
            std::lock_guard<std::mutex> lock(state->pendingMutex);
            batch.swap(state->pendingPreviews);
        }

        if (SUCCEEDED(EnsureDeviceResources(hwnd, state)) && state->renderTarget) {
            for (auto* p : batch) {
                if (p && p->cardIndex < state->items.size()) {
                    CardItem& card = state->items[p->cardIndex];
                    if (card.previewUrl == p->previewUrl) {
                        if (p->ok && p->decoded.width > 0 && p->decoded.height > 0 &&
                            !p->decoded.bgraPremultiplied.empty()) {
                            D2D1_BITMAP_PROPERTIES props{};
                            props.pixelFormat = D2D1::PixelFormat(
                                DXGI_FORMAT_B8G8R8A8_UNORM,
                                D2D1_ALPHA_MODE_PREMULTIPLIED);
                            props.dpiX = 96.0f;
                            props.dpiY = 96.0f;

                            ComPtr<ID2D1Bitmap> bmp;
                            const UINT pitch = p->decoded.width * 4;
                            if (SUCCEEDED(state->renderTarget->CreateBitmap(
                                D2D1::SizeU(p->decoded.width, p->decoded.height),
                                p->decoded.bgraPremultiplied.data(),
                                pitch, &props, bmp.put()))) {
                                card.d2dBitmap = std::move(bmp);
                                card.previewFailed = false;
                            }
                            else {
                                card.previewFailed = true;
                            }
                        }
                        else {
                            card.previewFailed = true;
                        }
                    }
                }
                delete p;
            }
        }
        else {
            for (auto* p : batch) delete p;
        }

        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void HandleFullscreenReady(HWND hwnd, WindowAppState* state) {
        if (!state) return;

        FullscreenResultPayload* p = nullptr;
        {
            std::lock_guard<std::mutex> lock(state->pendingMutex);
            p = state->pendingFullscreen;
            state->pendingFullscreen = nullptr;
        }

        if (!p) return;

        if (p->generation == state->fullscreenGeneration.load() && state->fullscreenOpen.load()) {
            state->fullscreenLoading = false;
            if (p->ok && p->decoded.width > 0 && p->decoded.height > 0 &&
                !p->decoded.bgraPremultiplied.empty() &&
                SUCCEEDED(EnsureDeviceResources(hwnd, state)) && state->renderTarget) {
                D2D1_BITMAP_PROPERTIES props{};
                props.pixelFormat = D2D1::PixelFormat(
                    DXGI_FORMAT_B8G8R8A8_UNORM,
                    D2D1_ALPHA_MODE_PREMULTIPLIED);
                props.dpiX = 96.0f;
                props.dpiY = 96.0f;

                ComPtr<ID2D1Bitmap> bmp;
                const UINT pitch = p->decoded.width * 4;
                if (SUCCEEDED(state->renderTarget->CreateBitmap(
                    D2D1::SizeU(p->decoded.width, p->decoded.height),
                    p->decoded.bgraPremultiplied.data(),
                    pitch, &props, bmp.put()))) {
                    ClearFullscreenBitmap(state);
                    state->fullscreenBitmap = std::move(bmp);
                    state->fullscreenFailed = false;
                    state->fullscreenStatus.clear();
                }
                else {
                    state->fullscreenFailed = true;
                    state->fullscreenStatus = L"Ошибка создания текстуры полного экрана";
                }
            }
            else {
                state->fullscreenFailed = true;
                state->fullscreenStatus = L"Не удалось загрузить или декодировать изображение (возможно видео/формат без кадра)";
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }

        delete p;
    }

    void HandleLButtonDown(HWND hwnd, WindowAppState* state, float px, float py, float w, float h) {
        if (!state) return;
        SetFocus(hwnd);

        if (state->settingsOpen) {
            const SettingsModalRects r = GetSettingsModalRects(w, h);
            if (PointInRect(px, py, r.saveBtn)) {
                CloseSettingsModal(state, true);
                LayoutChildControls(hwnd, state);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (PointInRect(px, py, r.cancelBtn) || !PointInRect(px, py, r.modalBox)) {
                CloseSettingsModal(state, false);
                LayoutChildControls(hwnd, state);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (PointInRect(px, py, r.maximizedBox)) {
                state->draftMaximized = !state->draftMaximized;
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (PointInRect(px, py, r.apiKeyBox)) state->activeField = FIELD_SET_API_KEY;
            else if (PointInRect(px, py, r.userIdBox)) state->activeField = FIELD_SET_USER_ID;
            else if (PointInRect(px, py, r.queryBox)) state->activeField = FIELD_SET_QUERY;
            else if (PointInRect(px, py, r.timeoutBox)) state->activeField = FIELD_SET_TIMEOUT;
            else if (PointInRect(px, py, r.widthBox)) state->activeField = FIELD_SET_WIDTH;
            else if (PointInRect(px, py, r.heightBox)) state->activeField = FIELD_SET_HEIGHT;
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }

        if (state->fullscreenOpen.load()) {
            const D2D1_RECT_F closeRect = GetCloseFullscreenRect(w);
            if (PointInRect(px, py, closeRect) || py <= 60.0f) {
                CloseFullscreenViewer(hwnd, state);
                LayoutChildControls(hwnd, state);
            }
            return;
        }

        const TopBarRects bars = GetTopBarRects(w);
        if (PointInRect(px, py, bars.queryBox)) {
            state->activeField = FIELD_QUERY;
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (PointInRect(px, py, bars.apiKeyBox)) {
            state->activeField = FIELD_API_KEY;
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (PointInRect(px, py, bars.userIdBox)) {
            state->activeField = FIELD_USER_ID;
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }

        state->activeField = FIELD_NONE;

        for (size_t i = 0; i < state->items.size(); ++i) {
            const D2D1_RECT_F& r = state->items[i].lastCardRect;
            if (r.right > r.left && r.bottom > r.top && PointInRect(px, py, r)) {
                OpenFullscreenForCard(hwnd, state, i);
                LayoutChildControls(hwnd, state);
                return;
            }
        }

        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void HandleChar(HWND hwnd, WindowAppState* state, wchar_t ch) {
        if (!state || state->fullscreenOpen.load() || state->activeField == FIELD_NONE) return;

        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) return;

        if (ch == L'\r' || ch == L'\n') {
            if (state->settingsOpen) {
                CloseSettingsModal(state, true);
                LayoutChildControls(hwnd, state);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            StartAsyncSearch(hwnd, state, 0);
            return;
        }
        if (ch == L'\b') {
            std::wstring* buf = GetActiveBuffer(state);
            if (buf && !buf->empty()) {
                buf->pop_back();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return;
        }
        if (ch >= 32) {
            if (IsNumericOnlyField(state->activeField) && (ch < L'0' || ch > L'9')) return;
            std::wstring* buf = GetActiveBuffer(state);
            if (buf) {
                buf->push_back(ch);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
    }

    void HandleKeyDown(HWND hwnd, WindowAppState* state, WPARAM vk) {
        if (!state) return;

        if (vk == VK_ESCAPE) {
            if (state->settingsOpen) {
                CloseSettingsModal(state, false);
                LayoutChildControls(hwnd, state);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (state->fullscreenOpen.load()) {
                CloseFullscreenViewer(hwnd, state);
                LayoutChildControls(hwnd, state);
                return;
            }
            PersistSettingsToDisk(hwnd, state, true);
            DestroyWindow(hwnd);
            return;
        }

        if (state->fullscreenOpen.load()) return;

        const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;

        if (ctrlDown && !altDown && (vk == 'V' || vk == VK_INSERT)) {
            PasteFromClipboard(hwnd, state);
            return;
        }
        if (ctrlDown && !altDown && vk == 'C') {
            CopyActiveFieldToClipboard(hwnd, state);
            return;
        }
        if (ctrlDown && !altDown && vk == 'X') {
            CopyActiveFieldToClipboard(hwnd, state);
            std::wstring* buf = GetActiveBuffer(state);
            if (buf && !buf->empty()) {
                buf->clear();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return;
        }

        if (state->settingsOpen) return;

        if (vk == VK_F5) {
            StartAsyncSearch(hwnd, state, state->currentPage);
            return;
        }
        if (vk == VK_RETURN) {
            StartAsyncSearch(hwnd, state, 0);
            return;
        }
    }

    // ============================================================================
    // Оконная процедура
    // ============================================================================

    LRESULT CALLBACK RornoWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* state = reinterpret_cast<WindowAppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            auto* created = static_cast<WindowAppState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
            created->mainHwnd = hwnd;

            HINSTANCE hInst = cs->hInstance;
            created->settingsBtnHwnd = CreateWindowExW(
                0, L"BUTTON", L"Настройки",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                0, 0, 112, 30,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SETTINGS_BTN)),
                hInst, nullptr);
            created->prevBtnHwnd = CreateWindowExW(
                0, L"BUTTON", L"Назад",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                0, 0, 86, 30,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PREV_PAGE_BTN)),
                hInst, nullptr);
            created->nextBtnHwnd = CreateWindowExW(
                0, L"BUTTON", L"Далее",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                0, 0, 86, 30,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_NEXT_PAGE_BTN)),
                hInst, nullptr);
            created->refreshBtnHwnd = CreateWindowExW(
                0, L"BUTTON", L"Обновить (F5)",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                0, 0, 126, 30,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REFRESH_BTN)),
                hInst, nullptr);

            LayoutChildControls(hwnd, created);
            return 0;
        }

        case WM_COMMAND: {
            if (!state || state->fullscreenOpen.load() || state->settingsOpen) break;
            const int ctrlId = LOWORD(wParam);
            if (ctrlId == IDC_SETTINGS_BTN) {
                SetFocus(hwnd);
                OpenSettingsModal(state);
                LayoutChildControls(hwnd, state);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (ctrlId == IDC_REFRESH_BTN) {
                SetFocus(hwnd);
                StartAsyncSearch(hwnd, state, state->currentPage);
                return 0;
            }
            if (ctrlId == IDC_PREV_PAGE_BTN) {
                SetFocus(hwnd);
                StartAsyncSearch(hwnd, state, std::max(0, state->currentPage - 1));
                return 0;
            }
            if (ctrlId == IDC_NEXT_PAGE_BTN) {
                SetFocus(hwnd);
                StartAsyncSearch(hwnd, state, state->currentPage + 1);
                return 0;
            }
            break;
        }

        case WM_APP_SEARCH_DONE:
            HandleSearchDone(hwnd, state);
            return 0;

        case WM_APP_PREVIEW_READY:
            HandlePreviewReady(hwnd, state);
            return 0;

        case WM_APP_FULLSCREEN_READY:
            HandleFullscreenReady(hwnd, state);
            return 0;

        case WM_SIZE: {
            if (state) {
                LayoutChildControls(hwnd, state);
                if (state->renderTarget) {
                    const UINT32 w = std::max<UINT32>(1, LOWORD(lParam));
                    const UINT32 h = std::max<UINT32>(1, HIWORD(lParam));
                    state->renderTarget->Resize(D2D1::SizeU(w, h));
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            if (!state) break;
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
            const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
            const float px = static_cast<float>(LOWORD(lParam));
            const float py = static_cast<float>(HIWORD(lParam));
            HandleLButtonDown(hwnd, state, px, py, w, h);
            return 0;
        }

        case WM_CHAR: {
            if (!state) break;
            HandleChar(hwnd, state, static_cast<wchar_t>(wParam));
            return 0;
        }

        case WM_KEYDOWN: {
            if (!state) break;
            HandleKeyDown(hwnd, state, wParam);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (!state || state->fullscreenOpen.load() || state->settingsOpen) break;
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            state->scrollOffsetY = std::max(0, state->scrollOffsetY - (delta / 3));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_PAINT:
            OnPaint(hwnd, state);
            return 0;

        case WM_DESTROY: {
            if (state) {
                PersistSettingsToDisk(hwnd, state, true);
            }
            PostQuitMessage(0);
            return 0;
        }

        default:
            break;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

} // namespace

int WINAPI wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ PWSTR pCmdLine,
    _In_ int nCmdShow) {
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(pCmdLine);

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        return 1;
    }

    rorno::v2_4pc::core::AppController::load_credentials();
    const rorno::v2_4pc::config::AppSettings initialSettings = rorno::v2_4pc::config::AppSettings::load();

    WindowAppState state{};
    if (initialSettings.timeout_seconds > 0) {
        state.timeoutSeconds = initialSettings.timeout_seconds;
    }
    if (initialSettings.window_width >= 320) {
        state.configuredWidth = initialSettings.window_width;
    }
    if (initialSettings.window_height >= 240) {
        state.configuredHeight = initialSettings.window_height;
    }
    state.configuredMaximized = initialSettings.window_maximized;

    if (!initialSettings.last_query.empty()) {
        state.searchQuery = Utf8ToWide(initialSettings.last_query);
    }
    if (!initialSettings.api_key.empty()) {
        state.apiKey = Utf8ToWide(initialSettings.api_key);
    }
    if (!initialSettings.user_id.empty()) {
        state.userId = Utf8ToWide(initialSettings.user_id);
    }

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, state.d2dFactory.put()))) {
        ReleaseAll(&state);
        CoUninitialize();
        return 1;
    }

    if (FAILED(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(state.dwriteFactory.put())))) {
        ReleaseAll(&state);
        CoUninitialize();
        return 1;
    }

    state.dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 20.0f, L"ru-ru", state.titleFormat.put());
    state.dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"ru-ru", state.bodyFormat.put());
    state.dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"ru-ru", state.smallFormat.put());

    const wchar_t* className = L"RornoMainWindowClass";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = RornoWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;

    if (!RegisterClassExW(&wc)) {
        ReleaseAll(&state);
        CoUninitialize();
        return 1;
    }

    const int initW = state.configuredWidth;
    const int initH = state.configuredHeight;

    HWND hwnd = CreateWindowExW(
        0, className, L"Rorno v2.4 PC",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        initW, initH,
        nullptr, nullptr,
        hInstance, &state);

    if (!hwnd) {
        ReleaseAll(&state);
        CoUninitialize();
        return 1;
    }

    ShowWindow(hwnd, state.configuredMaximized ? SW_SHOWMAXIMIZED : nCmdShow);
    UpdateWindow(hwnd);

    // Пул воркеров: ограничиваем параллельные загрузки
    NetworkWorkerPool pool(6);
    state.pool = &pool;

    StartAsyncSearch(hwnd, &state, 0);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Останавливаем пул до очистки ресурсов, чтобы воркеры не касались state после ReleaseAll
    pool.stop();
    state.pool = nullptr;
    ReleaseAll(&state);
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}