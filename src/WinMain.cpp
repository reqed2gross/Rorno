#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <objbase.h>
#include <dwmapi.h>

#include "RornoCore.hpp"
#include "media/MediaPlayer.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <condition_variable>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <wincodec.h>
#include <shlwapi.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shlwapi.lib")

// Функции для работы с Direct2D и WIC
void InitializeDirect2D(ID2D1Factory** pFactory, ID2D1HwndRenderTarget** pRenderTarget);
void CreateBitmapFromUri(IWICImagingFactory* pWicFactory, const wchar_t* uri, IWICBitmapSource** ppBitmapSource);


namespace {

    std::wstring GetExecutableDirectory() {
        wchar_t buf[MAX_PATH]{};
        const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return L"";
        std::wstring path(buf, n);
        const size_t slash = path.find_last_of(L"\\/");
        return slash == std::wstring::npos ? L"" : path.substr(0, slash);
    }

    std::wstring FindAssetPath(const wchar_t* fileName) {
        const std::wstring exeDir = GetExecutableDirectory();
        if (!exeDir.empty()) {
            const std::wstring p = exeDir + L"\\assets\\" + fileName;
            if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
        }
        const std::wstring cwd = L"assets\\" + std::wstring(fileName);
        if (GetFileAttributesW(cwd.c_str()) != INVALID_FILE_ATTRIBUTES) return cwd;
        return L"";
    }

    HICON CreateHIconFromPngFile(const std::wstring& path, int size) {
        if (path.empty()) return nullptr;
        IWICImagingFactory* wic = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) return nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        HICON result = nullptr;
        if (SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder) {
            IWICBitmapFrameDecode* frame = nullptr;
            if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                IWICFormatConverter* conv = nullptr;
                if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
                    if (SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                        UINT ow = 0, oh = 0;
                        frame->GetSize(&ow, &oh);
                        if (ow > 0 && oh > 0) {
                            const UINT s = static_cast<UINT>(std::max(16, size));
                            IWICBitmapScaler* scaler = nullptr;
                            IWICBitmapSource* src = conv;
                            if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
                                SUCCEEDED(scaler->Initialize(conv, s, s, WICBitmapInterpolationModeFant))) {
                                src = scaler;
                            }
                            std::vector<BYTE> pixels(static_cast<size_t>(s) * s * 4);
                            if (SUCCEEDED(src->CopyPixels(nullptr, s * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
                                BITMAPV5HEADER bi{};
                                bi.bV5Size = sizeof(bi);
                                bi.bV5Width = static_cast<LONG>(s);
                                bi.bV5Height = -static_cast<LONG>(s);
                                bi.bV5Planes = 1;
                                bi.bV5BitCount = 32;
                                bi.bV5Compression = BI_BITFIELDS;
                                bi.bV5RedMask = 0x00FF0000;
                                bi.bV5GreenMask = 0x0000FF00;
                                bi.bV5BlueMask = 0x000000FF;
                                bi.bV5AlphaMask = 0xFF000000;
                                HDC hdc = GetDC(nullptr);
                                void* bits = nullptr;
                                HBITMAP color = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
                                ReleaseDC(nullptr, hdc);
                                if (color && bits) {
                                    memcpy(bits, pixels.data(), pixels.size());
                                    HBITMAP mask = CreateBitmap(static_cast<int>(s), static_cast<int>(s), 1, 1, nullptr);
                                    ICONINFO ii{};
                                    ii.fIcon = TRUE;
                                    ii.hbmColor = color;
                                    ii.hbmMask = mask;
                                    result = CreateIconIndirect(&ii);
                                    if (mask) DeleteObject(mask);
                                    DeleteObject(color);
                                }
                            }
                            if (scaler) scaler->Release();
                        }
                    }
                    conv->Release();
                }
                frame->Release();
            }
            decoder->Release();
        }
        wic->Release();
        return result;
    }

    HICON LoadAppIcon(HINSTANCE hInst, int size) {
        HICON icon = nullptr;
        if (hInst) {
            icon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
            if (!icon) icon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
        }
        if (!icon) {
            const std::wstring icoPath = FindAssetPath(L"rorno.ico");
            if (!icoPath.empty()) {
                icon = static_cast<HICON>(LoadImageW(nullptr, icoPath.c_str(), IMAGE_ICON, size, size, LR_LOADFROMFILE | LR_DEFAULTCOLOR));
            }
        }
        if (!icon) {
            const std::wstring pngPath = FindAssetPath(L"rorno.png");
            if (!pngPath.empty()) icon = CreateHIconFromPngFile(pngPath, size);
        }
        return icon;
    }

    // Запасные значения, если локальный профиль и settings.json ещё пустые
    constexpr const char* DEFAULT_API_KEY = "";
    constexpr const char* DEFAULT_USER_ID = "";

    enum ControlId : int {
        IDC_REFRESH_BTN = 1001,
        IDC_PREV_PAGE_BTN = 1002,
        IDC_NEXT_PAGE_BTN = 1003,
        IDC_SETTINGS_BTN = 1004,
        IDC_MODE_TOGGLE_BTN = 1005
    };

    enum ViewMode : int {
        MODE_SEARCH = 0,
        MODE_FAVORITES = 1
    };

    enum ActiveField : int {
        FIELD_NONE = 0,
        FIELD_QUERY = 1,
        FIELD_BLACKLIST = 2,
        FIELD_SET_PROFILE_NAME = 3,
        FIELD_SET_API_KEY = 4,
        FIELD_SET_USER_ID = 5,
        FIELD_SET_QUERY = 6,
        FIELD_SET_BLACKLIST = 7,
        FIELD_SET_TIMEOUT = 8,
        FIELD_SET_LIMIT = 9,
        FIELD_SET_WIDTH = 10,
        FIELD_SET_HEIGHT = 11
    };

    enum AppMessage : UINT {
        WM_APP_SEARCH_DONE = WM_APP + 1,
        WM_APP_PREVIEW_READY = WM_APP + 2,
        WM_APP_FULLSCREEN_READY = WM_APP + 3,
        WM_APP_SAVE_DONE = WM_APP + 4,
        WM_APP_PLAYER_READY = WM_APP + 5
    };

    struct LocalProfile {
        std::wstring name = L"Default";
        std::wstring apiKey{};
        std::wstring userId{};
        std::wstring defaultQuery = L"cat";
        std::wstring blacklist{};
        std::wstring theme = L"obsidian";
    };

    // ---------------------------------------------------------------------
    // Палитры тем оформления (5 тем, мгновенное переключение)
    // ---------------------------------------------------------------------
    std::string WideToUtf8(const std::wstring& ws);

    struct ThemePalette {
        const wchar_t* key;
        const wchar_t* label;
        D2D1_COLOR_F bg;
        D2D1_COLOR_F panel;
        D2D1_COLOR_F card;
        D2D1_COLOR_F thumbBg;
        D2D1_COLOR_F border;
        D2D1_COLOR_F accent;
        D2D1_COLOR_F text;
        D2D1_COLOR_F muted;
        bool light;
    };

    D2D1_COLOR_F ColorFromHex(unsigned int rgb, float alpha = 1.0f) {
        return D2D1::ColorF(
            static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f,
            alpha);
    }

    const ThemePalette kThemes[] = {
        { L"obsidian", L"Obsidian Ember",
          ColorFromHex(0x0B0D11), ColorFromHex(0x141820), ColorFromHex(0x1C212B), ColorFromHex(0x10141B),
          ColorFromHex(0x3D4554), ColorFromHex(0xF2731A), ColorFromHex(0xF0F2F7), ColorFromHex(0x9EA8B8), false },
        { L"nordic", L"Nordic Frost",
          ColorFromHex(0x0E141B), ColorFromHex(0x16202A), ColorFromHex(0x1E2B38), ColorFromHex(0x121B24),
          ColorFromHex(0x2E4152), ColorFromHex(0x38BDF8), ColorFromHex(0xE8F1F8), ColorFromHex(0x93A7B8), false },
        { L"violet", L"Cyber Violet",
          ColorFromHex(0x0E0B16), ColorFromHex(0x171224), ColorFromHex(0x221A34), ColorFromHex(0x130F1E),
          ColorFromHex(0x3B2E55), ColorFromHex(0xA855F7), ColorFromHex(0xF1ECFA), ColorFromHex(0xA79BC0), false },
        { L"emerald", L"Emerald Dusk",
          ColorFromHex(0x0A120F), ColorFromHex(0x111D19), ColorFromHex(0x182923), ColorFromHex(0x0D1714),
          ColorFromHex(0x2A443B), ColorFromHex(0x10B981), ColorFromHex(0xE9F5F0), ColorFromHex(0x8FAEA2), false },
        { L"paper", L"Warm Paper",
          ColorFromHex(0xF4F1EA), ColorFromHex(0xEAE5DA), ColorFromHex(0xFFFFFF), ColorFromHex(0xE4DFD3),
          ColorFromHex(0xCFC8BA), ColorFromHex(0xD95D1E), ColorFromHex(0x181B20), ColorFromHex(0x6B6F78), true },
    };
    constexpr int kThemeCount = 5;

    const ThemePalette& GetThemePalette(const std::string& key) {
        for (int i = 0; i < kThemeCount; ++i) {
            if (key == WideToUtf8(kThemes[i].key)) return kThemes[i];
        }
        return kThemes[0];
    }

    int ThemeIndexFromKey(const std::string& key) {
        for (int i = 0; i < kThemeCount; ++i) {
            if (key == WideToUtf8(kThemes[i].key)) return i;
        }
        return 0;
    }

    struct DecodedImage {
        UINT width = 0;
        UINT height = 0;
        std::vector<BYTE> bgraPremultiplied;
    };

    struct CardItem {
        size_t index = 0;
        rorno::native::PostItem post;
        std::wstring title;
        std::wstring subtitle;
        std::wstring previewUrl;
        std::wstring fullUrl;
        D2D1_RECT_F lastCardRect{};
        bool previewRequested = false;
        bool previewFailed = false;
        ID2D1Bitmap* d2dBitmap = nullptr;
        float hoverAnim = 0.0f;
        float previewFade = 0.0f;
        D2D1_RECT_F favBtnRect{};
        D2D1_RECT_F badgeRect{};
    };

    struct TagChip {
        D2D1_RECT_F rect{};
        std::wstring text{};
    };

    struct SearchResultPayload {
        bool ok = false;
        int page = 0;
        std::wstring query;
        std::wstring errorText;
        std::vector<rorno::native::PostItem> rawPosts;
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

    struct SaveResultPayload {
        bool ok = false;
        std::wstring message;
    };

    struct PlayerResultPayload {
        int generation = 0;
        bool ok = false;
        std::wstring localPath;
        std::wstring error;
    };

    struct ParsedUrl {
        bool https = true;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        std::wstring host;
        std::wstring path;
    };

    struct SettingsModalRects {
        D2D1_RECT_F modalBox;
        D2D1_RECT_F openFolderBtn;
        D2D1_RECT_F cycleProfileBtn;
        D2D1_RECT_F newProfileBtn;
        D2D1_RECT_F deleteProfileBtn;
        D2D1_RECT_F profileNameBox;
        D2D1_RECT_F apiKeyBox;
        D2D1_RECT_F maskApiKeyBtn;
        D2D1_RECT_F pasteApiKeyBtn;
        D2D1_RECT_F userIdBox;
        D2D1_RECT_F pasteUserIdBtn;
        D2D1_RECT_F queryBox;
        D2D1_RECT_F blacklistBox;
        D2D1_RECT_F timeoutBox;
        D2D1_RECT_F limitBox;
        D2D1_RECT_F widthBox;
        D2D1_RECT_F heightBox;
        D2D1_RECT_F maximizedBox;
        D2D1_RECT_F clearProfileBtn;
        D2D1_RECT_F saveBtn;
        D2D1_RECT_F cancelBtn;
        D2D1_RECT_F themeBtns[5];
    };

    struct FullscreenBarRects {
        D2D1_RECT_F prevBtn;
        D2D1_RECT_F nextBtn;
        D2D1_RECT_F favBtn;
        D2D1_RECT_F saveBtn;
        D2D1_RECT_F closeBtn;
    };

    struct FullscreenPlayerRects {
        D2D1_RECT_F bar;
        D2D1_RECT_F playBtn;
        D2D1_RECT_F loopBtn;
        D2D1_RECT_F muteBtn;
        D2D1_RECT_F timeline;
        D2D1_RECT_F volumeSlider;
        D2D1_RECT_F timeText;
    };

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

    std::string EscapeJsonString(const std::string& s) {
        std::string out;
        out.reserve(s.size() + 8);
        for (unsigned char c : s) {
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8]{};
                    snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                }
                else {
                    out.push_back(static_cast<char>(c));
                }
                break;
            }
        }
        return out;
    }

    std::string ExtractJsonStringField(const std::string& obj, const std::string& key) {
        const std::string needle = "\"" + key + "\"";
        size_t pos = obj.find(needle);
        if (pos == std::string::npos) return "";
        pos = obj.find(':', pos + needle.size());
        if (pos == std::string::npos) return "";
        pos = obj.find('"', pos + 1);
        if (pos == std::string::npos) return "";
        ++pos;

        std::string out;
        bool escaped = false;
        for (size_t i = pos; i < obj.size(); ++i) {
            const char ch = obj[i];
            if (escaped) {
                switch (ch) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(ch); break;
                }
                escaped = false;
            }
            else if (ch == '\\') {
                escaped = true;
            }
            else if (ch == '"') {
                break;
            }
            else {
                out.push_back(ch);
            }
        }
        return out;
    }

    std::wstring GetProfileStorePath(const rorno::native::RornoCore& core, const rorno::native::AppConfigData& cfg) {
        if (!cfg.storageDir.empty()) {
            std::wstring dir = Utf8ToWide(cfg.storageDir);
            while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
            return dir + L"\\local_profiles.json";
        }
        const std::wstring settingsFile = Utf8ToWide(core.settingsFilePath());
        const size_t slash = settingsFile.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            return settingsFile.substr(0, slash) + L"\\local_profiles.json";
        }
        return L"local_profiles.json";
    }

    std::wstring GetProfileDirectoryPath(const rorno::native::RornoCore& core, const rorno::native::AppConfigData& cfg) {
        if (!cfg.storageDir.empty()) return Utf8ToWide(cfg.storageDir);
        const std::wstring settingsFile = Utf8ToWide(core.settingsFilePath());
        const size_t slash = settingsFile.find_last_of(L"\\/");
        if (slash != std::wstring::npos) return settingsFile.substr(0, slash);
        return settingsFile;
    }

    void SaveLocalProfilesToDisk(const rorno::native::RornoCore& core,
        const rorno::native::AppConfigData& cfg,
        const std::vector<LocalProfile>& profiles,
        size_t activeIndex) {
        const std::wstring storePath = GetProfileStorePath(core, cfg);
        const std::wstring dirPath = GetProfileDirectoryPath(core, cfg);
        if (!dirPath.empty()) {
            CreateDirectoryW(dirPath.c_str(), nullptr);
        }

        std::ostringstream oss;
        oss << "{\n  \"activeIndex\": " << activeIndex << ",\n  \"profiles\": [\n";
        for (size_t i = 0; i < profiles.size(); ++i) {
            const auto& p = profiles[i];
            oss << "    {\n"
                << "      \"name\": \"" << EscapeJsonString(WideToUtf8(p.name)) << "\",\n"
                << "      \"apiKey\": \"" << EscapeJsonString(WideToUtf8(p.apiKey)) << "\",\n"
                << "      \"userId\": \"" << EscapeJsonString(WideToUtf8(p.userId)) << "\",\n"
                << "      \"defaultQuery\": \"" << EscapeJsonString(WideToUtf8(p.defaultQuery)) << "\",\n"
                << "      \"blacklist\": \"" << EscapeJsonString(WideToUtf8(p.blacklist)) << "\",\n"
                << "      \"theme\": \"" << EscapeJsonString(WideToUtf8(p.theme.empty() ? L"obsidian" : p.theme)) << "\"\n"
                << "    }" << (i + 1 < profiles.size() ? "," : "") << "\n";
        }
        oss << "  ]\n}\n";

        std::ofstream ofs(std::filesystem::path(storePath), std::ios::binary | std::ios::trunc);
        if (ofs.is_open()) {
            const std::string raw = oss.str();
            ofs.write(raw.data(), static_cast<std::streamsize>(raw.size()));
        }
    }

    void LoadLocalProfilesFromDisk(const rorno::native::RornoCore& core,
        const rorno::native::AppConfigData& cfg,
        std::vector<LocalProfile>& outProfiles,
        size_t& outActiveIndex) {
        outProfiles.clear();
        outActiveIndex = 0;

        const std::wstring storePath = GetProfileStorePath(core, cfg);
        std::ifstream ifs(std::filesystem::path(storePath), std::ios::binary);
        if (ifs.is_open()) {
            std::ostringstream ss;
            ss << ifs.rdbuf();
            const std::string content = ss.str();

            const size_t arrPos = content.find("\"profiles\"");
            if (arrPos != std::string::npos) {
                size_t cur = content.find('[', arrPos);
                if (cur != std::string::npos) {
                    ++cur;
                    while (cur < content.size()) {
                        const size_t objStart = content.find('{', cur);
                        if (objStart == std::string::npos) break;
                        int depth = 0;
                        size_t objEnd = std::string::npos;
                        for (size_t i = objStart; i < content.size(); ++i) {
                            if (content[i] == '{') ++depth;
                            else if (content[i] == '}') {
                                --depth;
                                if (depth == 0) {
                                    objEnd = i;
                                    break;
                                }
                            }
                        }
                        if (objEnd == std::string::npos) break;
                        const std::string obj = content.substr(objStart, objEnd - objStart + 1);

                        LocalProfile lp;
                        const std::string n = ExtractJsonStringField(obj, "name");
                        lp.name = Utf8ToWide(n.empty() ? "Profile" : n);
                        lp.apiKey = Utf8ToWide(ExtractJsonStringField(obj, "apiKey"));
                        lp.userId = Utf8ToWide(ExtractJsonStringField(obj, "userId"));
                        const std::string q = ExtractJsonStringField(obj, "defaultQuery");
                        lp.defaultQuery = Utf8ToWide(q.empty() ? "cat" : q);
                        lp.blacklist = Utf8ToWide(ExtractJsonStringField(obj, "blacklist"));
                        const std::string th = ExtractJsonStringField(obj, "theme");
                        lp.theme = Utf8ToWide(th.empty() ? "obsidian" : th);
                        outProfiles.push_back(std::move(lp));

                        cur = objEnd + 1;
                    }
                }
            }

            const size_t actPos = content.find("\"activeIndex\"");
            if (actPos != std::string::npos) {
                const size_t colon = content.find(':', actPos);
                if (colon != std::string::npos) {
                    size_t idxVal = 0;
                    bool foundDigit = false;
                    for (size_t i = colon + 1; i < content.size(); ++i) {
                        if (content[i] >= '0' && content[i] <= '9') {
                            foundDigit = true;
                            idxVal = idxVal * 10 + static_cast<size_t>(content[i] - '0');
                        }
                        else if (foundDigit) {
                            break;
                        }
                    }
                    if (foundDigit && !outProfiles.empty()) {
                        outActiveIndex = std::min(idxVal, outProfiles.size() - 1);
                    }
                }
            }
        }

        if (outProfiles.empty()) {
            LocalProfile defProfile;
            defProfile.name = L"Локальный профиль";
            defProfile.apiKey = Utf8ToWide(cfg.apiKey);
            defProfile.userId = Utf8ToWide(cfg.userId);
            defProfile.defaultQuery = Utf8ToWide(cfg.lastQuery.empty() ? "cat" : cfg.lastQuery);
            defProfile.blacklist = Utf8ToWide(cfg.blacklistRaw);
            defProfile.theme = Utf8ToWide(cfg.theme.empty() ? "obsidian" : cfg.theme);
            outProfiles.push_back(std::move(defProfile));
            outActiveIndex = 0;
            SaveLocalProfilesToDisk(core, cfg, outProfiles, outActiveIndex);
        }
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

    bool ParseHttpUrl(const std::wstring& url, ParsedUrl& out) {
        URL_COMPONENTSW uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t hostBuf[256]{};
        wchar_t pathBuf[4096]{};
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

        HINTERNET hSession = WinHttpOpen(
            L"Rorno/2.4 (Windows)",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0
        );
        if (!hSession) return false;

        const int timeoutMs = std::max(5, timeoutSeconds) * 1000;
        WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

        HINTERNET hConnect = WinHttpConnect(hSession, parsed.host.c_str(), parsed.port, 0);
        if (!hConnect) {
            WinHttpCloseHandle(hSession);
            return false;
        }

        const DWORD reqFlags = parsed.https ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hRequest = WinHttpOpenRequest(
            hConnect,
            L"GET",
            parsed.path.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            reqFlags
        );
        if (!hRequest) {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }

        if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(hRequest, nullptr)) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(
            hRequest,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &statusCode,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX
        );
        if (statusCode < 200 || statusCode >= 300) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }

        outBytes.clear();
        for (;;) {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &available)) {
                WinHttpCloseHandle(hRequest);
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                return false;
            }
            if (available == 0) break;
            std::vector<BYTE> chunk(available);
            DWORD readBytes = 0;
            if (!WinHttpReadData(hRequest, chunk.data(), available, &readBytes)) {
                WinHttpCloseHandle(hRequest);
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                return false;
            }
            outBytes.insert(outBytes.end(), chunk.begin(), chunk.begin() + readBytes);
        }

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return !outBytes.empty();
    }

    bool DecodeImageBytesWic(const std::vector<BYTE>& bytes, UINT maxDim, DecodedImage& outImg) {
        if (bytes.empty()) return false;

        IWICImagingFactory* wicFactory = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory));
        if (FAILED(hr) || !wicFactory) return false;

        IWICStream* stream = nullptr;
        hr = wicFactory->CreateStream(&stream);
        if (FAILED(hr) || !stream) {
            wicFactory->Release();
            return false;
        }

        hr = stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()));
        if (FAILED(hr)) {
            stream->Release();
            wicFactory->Release();
            return false;
        }

        IWICBitmapDecoder* decoder = nullptr;
        hr = wicFactory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
        if (FAILED(hr) || !decoder) {
            stream->Release();
            wicFactory->Release();
            return false;
        }

        IWICBitmapFrameDecode* frame = nullptr;
        hr = decoder->GetFrame(0, &frame);
        if (FAILED(hr) || !frame) {
            decoder->Release();
            stream->Release();
            wicFactory->Release();
            return false;
        }

        UINT origW = 0, origH = 0;
        frame->GetSize(&origW, &origH);
        if (origW == 0 || origH == 0) {
            frame->Release();
            decoder->Release();
            stream->Release();
            wicFactory->Release();
            return false;
        }

        UINT targetW = origW, targetH = origH;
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

        IWICFormatConverter* converter = nullptr;
        hr = wicFactory->CreateFormatConverter(&converter);
        if (FAILED(hr) || !converter) {
            frame->Release();
            decoder->Release();
            stream->Release();
            wicFactory->Release();
            return false;
        }

        IWICBitmapSource* source = frame;
        IWICBitmapScaler* scaler = nullptr;
        if (targetW != origW || targetH != origH) {
            if (SUCCEEDED(wicFactory->CreateBitmapScaler(&scaler)) && scaler) {
                if (SUCCEEDED(scaler->Initialize(frame, targetW, targetH, WICBitmapInterpolationModeFant))) {
                    source = scaler;
                }
            }
        }

        hr = converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (FAILED(hr)) {
            if (scaler) scaler->Release();
            converter->Release();
            frame->Release();
            decoder->Release();
            stream->Release();
            wicFactory->Release();
            return false;
        }

        const UINT stride = targetW * 4;
        outImg.width = targetW;
        outImg.height = targetH;
        outImg.bgraPremultiplied.resize(static_cast<size_t>(stride) * targetH);
        hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(outImg.bgraPremultiplied.size()), outImg.bgraPremultiplied.data());

        if (scaler) scaler->Release();
        converter->Release();
        frame->Release();
        decoder->Release();
        stream->Release();
        wicFactory->Release();
        return SUCCEEDED(hr);
    }

    struct WindowAppState {
        rorno::native::RornoCore core{ std::string{} };
        rorno::native::AppConfigData config{};
        std::vector<LocalProfile> profiles{};
        size_t activeProfileIndex = 0;

        HWND mainHwnd = nullptr;
        HWND modeToggleBtnHwnd = nullptr;
        HWND refreshBtnHwnd = nullptr;
        HWND prevBtnHwnd = nullptr;
        HWND nextBtnHwnd = nullptr;
        HWND settingsBtnHwnd = nullptr;

        ID2D1Factory* d2dFactory = nullptr;
        ID2D1HwndRenderTarget* renderTarget = nullptr;
        IDWriteFactory* dwriteFactory = nullptr;
        IDWriteTextFormat* titleFormat = nullptr;
        IDWriteTextFormat* bodyFormat = nullptr;
        IDWriteTextFormat* smallFormat = nullptr;

        ID2D1SolidColorBrush* bgBrush = nullptr;
        ID2D1SolidColorBrush* panelBrush = nullptr;
        ID2D1SolidColorBrush* cardBrush = nullptr;
        ID2D1SolidColorBrush* thumbBgBrush = nullptr;
        ID2D1SolidColorBrush* overlayBrush = nullptr;
        ID2D1SolidColorBrush* borderBrush = nullptr;
        ID2D1SolidColorBrush* accentBrush = nullptr;
        ID2D1SolidColorBrush* textBrush = nullptr;
        ID2D1SolidColorBrush* mutedTextBrush = nullptr;

        int viewMode = MODE_SEARCH;
        std::string themeKey = "obsidian";
        float scrollY = 0.0f;
        float targetScrollY = 0.0f;
        float modalAnim = 0.0f;
        float fullscreenAnim = 0.0f;
        float fullscreenFade = 0.0f;
        float playerFade = 0.0f;
        int hoveredCard = -1;
        int hoveredNav = -1;
        int hoveredChip = -1;
        int hoveredCardFav = -1;
        bool trackMouse = false;
        int visibleCardCount = 0;
        double fpsValue = 0.0;
        unsigned long long lastFrameTick = 0;
        std::vector<TagChip> tagChips{};
        std::wstring searchQuery = L"cat";
        std::wstring blacklistRaw{};
        std::string sortMode = "top";
        bool allowPhoto = true;
        bool allowGif = true;
        bool allowVideo = true;
        bool allowAudio = true;

        std::wstring statusText = L"Готово | Локальный профиль активен (F2 или кнопка «Профиль»)";
        int activeField = FIELD_QUERY;
        int caretPos = 0;
        int selAnchor = 0;
        bool draftAuthCleared = false;
        int generationId = 0;
        bool isSearching = false;
        int currentPage = 0;
        int scrollOffsetY = 0;
        std::vector<rorno::native::PostItem> lastSearchRawPosts{};
        std::vector<CardItem> items{};

        bool fullscreenOpen = false;
        size_t fullscreenCardIndex = 0;
        int fullscreenGeneration = 0;
        bool fullscreenLoading = false;
        bool fullscreenFailed = false;
        std::wstring fullscreenStatus{};
        ID2D1Bitmap* fullscreenBitmap = nullptr;

        // Медиаплеер (видео/аудио) в полноэкранном просмотрщике.
        rorno::native::MediaPlayer player{};
        bool playerActive = false;
        bool playerLoading = false;
        bool playerFailed = false;
        bool playerIsVideo = false;
        bool playerIsAudio = false;
        bool playerLoop = false;
        bool playerMuted = false;
        float playerVolume = 1.0f;
        bool playerDraggingTimeline = false;
        bool playerDraggingVolume = false;
        std::wstring playerStatus{};
        std::wstring playerLocalPath{};
        ID2D1Bitmap* playerBitmap = nullptr;
        unsigned long long playerFrameSerial = 0;
        std::wstring osdText{};
        unsigned long long osdUntilTick = 0;
        PlayerResultPayload* pendingPlayer = nullptr;

        bool settingsOpen = false;
        bool maskApiKey = true;
        std::wstring draftProfileName{};
        std::wstring draftApiKey{};
        std::wstring draftUserId{};
        std::wstring draftQuery{};
        std::wstring draftBlacklist{};
        std::wstring draftTimeout{};
        std::wstring draftLimit{};
        std::wstring draftWidth{};
        std::wstring draftHeight{};
        bool draftMaximized = false;
        std::wstring draftTheme = L"obsidian";

        std::mutex pendingMutex{};
        SearchResultPayload* pendingSearch = nullptr;
        std::vector<PreviewResultPayload*> pendingPreviews{};
        FullscreenResultPayload* pendingFullscreen = nullptr;
        SaveResultPayload* pendingSave = nullptr;
    };

    void SetActiveField(WindowAppState* state, int field);
    void ResetCaretToEnd(WindowAppState* state);

    void ClearFullscreenBitmap(WindowAppState* state) {
        if (!state) return;
        if (state->fullscreenBitmap) {
            state->fullscreenBitmap->Release();
            state->fullscreenBitmap = nullptr;
        }
    }

    void ClearPlayerBitmap(WindowAppState* state) {
        if (!state) return;
        if (state->playerBitmap) {
            state->playerBitmap->Release();
            state->playerBitmap = nullptr;
        }
    }

    void StopPlayer(WindowAppState* state) {
        if (!state) return;
        state->player.Close();
        state->playerActive = false;
        state->playerLoading = false;
        state->playerFailed = false;
        state->playerIsVideo = false;
        state->playerIsAudio = false;
        state->playerDraggingTimeline = false;
        state->playerDraggingVolume = false;
        state->playerStatus.clear();
        state->playerLocalPath.clear();
        state->playerFrameSerial = 0;
        ClearPlayerBitmap(state);
    }

    void ShowOsd(WindowAppState* state, const std::wstring& text) {
        if (!state) return;
        state->osdText = text;
        state->osdUntilTick = GetTickCount64() + 1400;
    }

    std::wstring FormatTimeMs(double ms) {
        if (ms < 0.0) ms = 0.0;
        const long long totalSec = static_cast<long long>(ms / 1000.0);
        const long long m = totalSec / 60;
        const long long s = totalSec % 60;
        wchar_t buf[32]{};
        swprintf(buf, 32, L"%02lld:%02lld", m, s);
        return buf;
    }

    bool IsMediaPost(const rorno::native::PostItem& post) {
        return post.isVideo || post.isAudio || post.kind() == rorno::native::MediaKind::Video || post.kind() == rorno::native::MediaKind::Audio;
    }

    void StartPlayerForCard(HWND hwnd, WindowAppState* state, size_t idx) {
        if (!state || idx >= state->items.size()) return;
        const CardItem& card = state->items[idx];
        const rorno::native::PostItem& post = card.post;

        StopPlayer(state);
        const int gen = state->fullscreenGeneration;
        state->playerLoading = true;
        state->playerIsVideo = post.isVideo || post.kind() == rorno::native::MediaKind::Video;
        state->playerIsAudio = post.isAudio || post.kind() == rorno::native::MediaKind::Audio;
        state->playerStatus = L"Загрузка медиафайла...";
        InvalidateRect(hwnd, nullptr, FALSE);

        const std::wstring url = !card.fullUrl.empty() ? card.fullUrl : card.previewUrl;
        const std::wstring downloadDir = Utf8ToWide(state->config.downloadDir);
        const int timeoutCopy = state->config.timeoutSeconds;
        const rorno::native::RornoCore* corePtr = &state->core;
        const rorno::native::PostItem postCopy = post;

        std::thread([hwnd, state, gen, url, downloadDir, timeoutCopy, corePtr, postCopy]() {
            auto* res = new PlayerResultPayload();
            res->generation = gen;

            std::wstring localPath;
            if (!url.empty() && (url.rfind(L"http://", 0) == 0 || url.rfind(L"https://", 0) == 0)) {
                // Скачиваем во временный кэш рядом с профилем.
                std::string cacheDir = corePtr->ensureDirectoryExists(WideToUtf8(downloadDir));
                if (cacheDir.empty()) cacheDir = ".";
                std::string fileName = rorno::native::RornoCore::buildMediaFileName(postCopy);
                if (fileName.empty()) fileName = "media.bin";
                const std::string target = cacheDir + "\\" + fileName;
                std::string err;
                if (rorno::native::RornoCore::httpDownloadToFile(WideToUtf8(url), target, timeoutCopy, err)) {
                    localPath = Utf8ToWide(target);
                }
                else {
                    res->error = L"Не удалось скачать медиафайл: " + Utf8ToWide(err);
                }
            }
            else if (!url.empty()) {
                localPath = url;
            }
            else {
                res->error = L"Нет ссылки на медиафайл";
            }

            res->localPath = localPath;
            res->ok = !localPath.empty();

            if (state->fullscreenGeneration != gen || !state->fullscreenOpen) {
                delete res;
                return;
            }
            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                delete state->pendingPlayer;
                state->pendingPlayer = res;
            }
            PostMessageW(hwnd, WM_APP_PLAYER_READY, 0, 0);
            }).detach();
    }

    void ClearCardBitmaps(WindowAppState* state) {
        if (!state) return;
        for (auto& card : state->items) {
            if (card.d2dBitmap) {
                card.d2dBitmap->Release();
                card.d2dBitmap = nullptr;
            }
        }
    }

    void SafeReleaseD2D(WindowAppState* state) {
        if (!state) return;
        ClearFullscreenBitmap(state);
        ClearCardBitmaps(state);
        for (auto& card : state->items) {
            card.previewRequested = false;
        }
        if (state->mutedTextBrush) { state->mutedTextBrush->Release(); state->mutedTextBrush = nullptr; }
        if (state->textBrush) { state->textBrush->Release(); state->textBrush = nullptr; }
        if (state->accentBrush) { state->accentBrush->Release(); state->accentBrush = nullptr; }
        if (state->borderBrush) { state->borderBrush->Release(); state->borderBrush = nullptr; }
        if (state->overlayBrush) { state->overlayBrush->Release(); state->overlayBrush = nullptr; }
        if (state->thumbBgBrush) { state->thumbBgBrush->Release(); state->thumbBgBrush = nullptr; }
        if (state->cardBrush) { state->cardBrush->Release(); state->cardBrush = nullptr; }
        if (state->panelBrush) { state->panelBrush->Release(); state->panelBrush = nullptr; }
        if (state->bgBrush) { state->bgBrush->Release(); state->bgBrush = nullptr; }
        if (state->renderTarget) { state->renderTarget->Release(); state->renderTarget = nullptr; }
    }

    void ReleaseAll(WindowAppState* state) {
        if (!state) return;
        SafeReleaseD2D(state);
        if (state->smallFormat) { state->smallFormat->Release(); state->smallFormat = nullptr; }
        if (state->bodyFormat) { state->bodyFormat->Release(); state->bodyFormat = nullptr; }
        if (state->titleFormat) { state->titleFormat->Release(); state->titleFormat = nullptr; }
        if (state->dwriteFactory) { state->dwriteFactory->Release(); state->dwriteFactory = nullptr; }
        if (state->d2dFactory) { state->d2dFactory->Release(); state->d2dFactory = nullptr; }

        std::lock_guard<std::mutex> lock(state->pendingMutex);
        delete state->pendingSearch;
        state->pendingSearch = nullptr;
        for (auto* p : state->pendingPreviews) delete p;
        state->pendingPreviews.clear();
        delete state->pendingFullscreen;
        state->pendingFullscreen = nullptr;
        delete state->pendingSave;
        state->pendingSave = nullptr;
        delete state->pendingPlayer;
        state->pendingPlayer = nullptr;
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
            &state->renderTarget
        );
        if (FAILED(hr)) return hr;

        struct BrushSpec {
            ID2D1SolidColorBrush** target;
            D2D1_COLOR_F color;
        };

        const ThemePalette& pal = GetThemePalette(state->themeKey);
        const D2D1_COLOR_F overlayCol = pal.light
            ? D2D1::ColorF(0.10f, 0.11f, 0.13f, 0.55f)
            : D2D1::ColorF(0.02f, 0.03f, 0.04f, 0.86f);
        const BrushSpec specs[] = {
            { &state->bgBrush, pal.bg },
            { &state->panelBrush, pal.panel },
            { &state->cardBrush, pal.card },
            { &state->thumbBgBrush, pal.thumbBg },
            { &state->overlayBrush, overlayCol },
            { &state->borderBrush, pal.border },
            { &state->accentBrush, pal.accent },
            { &state->textBrush, pal.text },
            { &state->mutedTextBrush, pal.muted },
        };

        for (const auto& s : specs) {
            hr = state->renderTarget->CreateSolidColorBrush(s.color, s.target);
            if (FAILED(hr)) {
                SafeReleaseD2D(state);
                return hr;
            }
        }
        return S_OK;
    }

    void RebuildBrushesForTheme(WindowAppState* state) {
        if (!state || !state->renderTarget) return;
        const ThemePalette& pal = GetThemePalette(state->themeKey);
        const D2D1_COLOR_F overlayCol = pal.light
            ? D2D1::ColorF(0.10f, 0.11f, 0.13f, 0.55f)
            : D2D1::ColorF(0.02f, 0.03f, 0.04f, 0.86f);
        struct B { ID2D1SolidColorBrush** b; D2D1_COLOR_F c; };
        const B list[] = {
            { &state->bgBrush, pal.bg }, { &state->panelBrush, pal.panel },
            { &state->cardBrush, pal.card }, { &state->thumbBgBrush, pal.thumbBg },
            { &state->overlayBrush, overlayCol }, { &state->borderBrush, pal.border },
            { &state->accentBrush, pal.accent }, { &state->textBrush, pal.text },
            { &state->mutedTextBrush, pal.muted },
        };
        for (const auto& e : list) {
            if (*e.b) { (*e.b)->Release(); *e.b = nullptr; }
            state->renderTarget->CreateSolidColorBrush(e.c, e.b);
        }
    }

    void SyncStateToConfig(HWND hwnd, WindowAppState* state, bool captureWindowRect) {
        if (!state) return;
        state->config.lastQuery = WideToUtf8(state->searchQuery).empty() ? "cat" : WideToUtf8(state->searchQuery);
        state->config.blacklistRaw = WideToUtf8(state->blacklistRaw);
        state->config.sortMode = state->sortMode;
        state->config.theme = state->themeKey;
        state->config.allowPhoto = state->allowPhoto;
        state->config.allowGif = state->allowGif;
        state->config.allowVideo = state->allowVideo;
        state->config.allowAudio = state->allowAudio;

        if (captureWindowRect && hwnd && IsWindow(hwnd)) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            if (GetWindowPlacement(hwnd, &wp)) {
                state->config.windowMaximized = (wp.showCmd == SW_SHOWMAXIMIZED);
                const int rw = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
                const int rh = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
                if (rw >= 640 && rh >= 480) {
                    state->config.windowWidth = rw;
                    state->config.windowHeight = rh;
                }
            }
        }
    }

    void PersistConfigNow(HWND hwnd, WindowAppState* state, bool captureWindowRect) {
        if (!state) return;
        SyncStateToConfig(hwnd, state, captureWindowRect);
        std::string err;
        if (!state->core.saveConfig(state->config, err)) {
            state->statusText = L"Ошибка сохранения настроек: " + Utf8ToWide(err);
        }
    }

    std::vector<CardItem> BuildCardsFromPosts(const std::vector<rorno::native::PostItem>& posts,
        const rorno::native::RornoCore& core) {
        std::vector<CardItem> out;
        out.reserve(posts.size());

        for (size_t i = 0; i < posts.size(); ++i) {
            const auto& p = posts[i];
            CardItem card;
            card.index = i;
            card.post = p;

            const bool isFav = core.isFavorite(p.id);
            card.title = (isFav ? L"★ " : L"") + (p.id.empty() ? L"Post" : (L"Post #" + Utf8ToWide(p.id)));

            std::wstring meta;
            if (p.width > 0 && p.height > 0) {
                meta += std::to_wstring(p.width) + L"x" + std::to_wstring(p.height);
            }
            if (p.score != 0) {
                if (!meta.empty()) meta += L" | ";
                meta += L"★" + std::to_wstring(p.score);
            }
            if (!p.tags.empty()) {
                if (!meta.empty()) meta += L" | ";
                const std::wstring wtags = Utf8ToWide(p.tags);
                const size_t sp = wtags.find(L' ');
                meta += (sp == std::wstring::npos) ? wtags : wtags.substr(0, sp);
            }
            if (meta.empty()) {
                meta = !p.previewUrl.empty() ? Utf8ToWide(p.previewUrl) : Utf8ToWide(p.fileUrl);
            }
            card.subtitle = meta;

            if (!p.previewUrl.empty()) card.previewUrl = Utf8ToWide(p.previewUrl);
            else if (!p.sampleUrl.empty()) card.previewUrl = Utf8ToWide(p.sampleUrl);
            else if (!p.fileUrl.empty()) card.previewUrl = Utf8ToWide(p.fileUrl);

            if (!p.fileUrl.empty()) card.fullUrl = Utf8ToWide(p.fileUrl);
            else if (!p.sampleUrl.empty()) card.fullUrl = Utf8ToWide(p.sampleUrl);
            else if (!p.previewUrl.empty()) card.fullUrl = Utf8ToWide(p.previewUrl);

            out.push_back(std::move(card));
        }
        return out;
    }

    void ApplyFilterSortAndRebuildCards(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        ClearCardBitmaps(state);

        if (state->viewMode == MODE_FAVORITES) {
            const auto favs = state->core.favoritePosts();
            const auto filtered = rorno::native::RornoCore::filterAndSortPosts(
                favs,
                rorno::native::RornoCore::parseBlacklistTokens(WideToUtf8(state->blacklistRaw)),
                state->allowPhoto,
                state->allowGif,
                state->allowVideo,
                state->allowAudio,
                state->sortMode
            );
            state->items = BuildCardsFromPosts(filtered, state->core);
            state->scrollOffsetY = 0;
            state->scrollY = 0.0f;
            state->targetScrollY = 0.0f;
            state->statusText = L"Избранное: " + std::to_wstring(state->items.size()) +
                L" из " + std::to_wstring(favs.size()) + L" | сортировка: " + Utf8ToWide(state->sortMode);
        }
        else {
            const auto filtered = rorno::native::RornoCore::filterAndSortPosts(
                state->lastSearchRawPosts,
                rorno::native::RornoCore::parseBlacklistTokens(WideToUtf8(state->blacklistRaw)),
                state->allowPhoto,
                state->allowGif,
                state->allowVideo,
                state->allowAudio,
                state->sortMode
            );
            state->items = BuildCardsFromPosts(filtered, state->core);
            state->scrollOffsetY = 0;
            state->scrollY = 0.0f;
            state->targetScrollY = 0.0f;
            state->statusText = L"Постов: " + std::to_wstring(state->items.size()) +
                L" (всего в ответе: " + std::to_wstring(state->lastSearchRawPosts.size()) +
                L") | \"" + (state->searchQuery.empty() ? L"cat" : state->searchQuery) +
                L"\" | стр. " + std::to_wstring(state->currentPage) +
                L" | ★ избранных: " + std::to_wstring(state->core.favoriteCount());
        }
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }

    void CloseFullscreenViewer(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        state->fullscreenOpen = false;
        state->fullscreenLoading = false;
        state->fullscreenFailed = false;
        state->fullscreenStatus.clear();
        ++state->fullscreenGeneration;
        StopPlayer(state);
        ClearFullscreenBitmap(state);
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }

    void OpenFullscreenForCard(HWND hwnd, WindowAppState* state, size_t idx) {
        if (!state || idx >= state->items.size()) return;
        const CardItem& card = state->items[idx];
        ClearFullscreenBitmap(state);
        StopPlayer(state);

        state->fullscreenOpen = true;
        state->fullscreenCardIndex = idx;
        state->fullscreenFailed = false;
        const int fsGen = ++state->fullscreenGeneration;

        if (IsMediaPost(card.post)) {
            state->fullscreenLoading = false;
            state->fullscreenStatus.clear();
            StartPlayerForCard(hwnd, state, idx);
            return;
        }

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

        const int timeoutCopy = state->config.timeoutSeconds;
        const std::wstring fallbackUrl = card.previewUrl;

        std::thread([hwnd, state, idx, targetUrl, fallbackUrl, timeoutCopy, fsGen]() {
            HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool comInitHere = SUCCEEDED(comHr);

            auto* res = new FullscreenResultPayload();
            res->generation = fsGen;
            res->cardIndex = idx;
            res->fullUrl = targetUrl;

            std::vector<BYTE> bytes;
            bool downloaded = DownloadBytesWinHttp(targetUrl, timeoutCopy, bytes);
            bool decoded = downloaded && DecodeImageBytesWic(bytes, 1920, res->decoded);

            if (!decoded && !fallbackUrl.empty() && fallbackUrl != targetUrl) {
                bytes.clear();
                if (DownloadBytesWinHttp(fallbackUrl, timeoutCopy, bytes) && DecodeImageBytesWic(bytes, 1920, res->decoded)) {
                    res->fullUrl = fallbackUrl;
                    decoded = true;
                }
            }
            res->ok = decoded;

            if (comInitHere) CoUninitialize();

            if (state->fullscreenGeneration != fsGen || !state->fullscreenOpen) {
                delete res;
                return;
            }
            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                delete state->pendingFullscreen;
                state->pendingFullscreen = res;
            }
            PostMessageW(hwnd, WM_APP_FULLSCREEN_READY, 0, 0);
            }).detach();
    }

    void StepFullscreenCard(HWND hwnd, WindowAppState* state, int delta) {
        if (!state || !state->fullscreenOpen || state->items.empty()) return;
        const size_t count = state->items.size();
        size_t nextIdx = state->fullscreenCardIndex;
        if (delta < 0) {
            nextIdx = (nextIdx == 0) ? (count - 1) : (nextIdx - 1);
        }
        else if (delta > 0) {
            nextIdx = (nextIdx + 1) % count;
        }
        if (nextIdx != state->fullscreenCardIndex || count == 1) {
            OpenFullscreenForCard(hwnd, state, nextIdx);
        }
    }

    void RequestPreviewForCard(HWND hwnd, WindowAppState* state, size_t idx, int expectedGen) {
        if (!state || idx >= state->items.size()) return;
        CardItem& card = state->items[idx];
        if (card.previewRequested || card.previewFailed || card.d2dBitmap || card.previewUrl.empty()) return;

        card.previewRequested = true;
        const std::wstring urlCopy = card.previewUrl;
        const int timeoutCopy = state->config.timeoutSeconds;

        std::thread([hwnd, state, idx, urlCopy, timeoutCopy, expectedGen]() {
            HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool comInitHere = SUCCEEDED(comHr);

            auto* res = new PreviewResultPayload();
            res->cardIndex = idx;
            res->previewUrl = urlCopy;

            std::vector<BYTE> rawBytes;
            if (DownloadBytesWinHttp(urlCopy, timeoutCopy, rawBytes) && DecodeImageBytesWic(rawBytes, 420, res->decoded)) {
                res->ok = true;
            }

            if (comInitHere) CoUninitialize();

            if (state->generationId != expectedGen) {
                delete res;
                return;
            }
            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                state->pendingPreviews.push_back(res);
            }
            PostMessageW(hwnd, WM_APP_PREVIEW_READY, 0, 0);
            }).detach();
    }

    void StartSavePostMediaAsync(HWND hwnd, WindowAppState* state, const rorno::native::PostItem& post) {
        if (!state) return;
        const std::string dirCopy = state->config.downloadDir;
        const int timeoutCopy = state->config.timeoutSeconds;
        const rorno::native::RornoCore* corePtr = &state->core;

        state->statusText = L"Сохранение поста #" + Utf8ToWide(post.id) + L"...";
        InvalidateRect(hwnd, nullptr, FALSE);

        std::thread([hwnd, state, corePtr, post, dirCopy, timeoutCopy]() {
            std::string savedPath;
            std::string err;
            const bool ok = corePtr->savePostMedia(post, dirCopy, timeoutCopy, savedPath, err);

            auto* payload = new SaveResultPayload();
            payload->ok = ok;
            payload->message = ok
                ? (L"Сохранено в: " + Utf8ToWide(savedPath))
                : (L"Ошибка сохранения: " + Utf8ToWide(err));

            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                delete state->pendingSave;
                state->pendingSave = payload;
            }
            PostMessageW(hwnd, WM_APP_SAVE_DONE, 0, 0);
            }).detach();
    }

    void StartAsyncSearch(HWND hwnd, WindowAppState* state, int targetPage) {
        if (!state || state->isSearching) return;
        if (state->viewMode == MODE_FAVORITES) {
            ApplyFilterSortAndRebuildCards(hwnd, state);
            return;
        }

        CloseFullscreenViewer(hwnd, state);
        state->settingsOpen = false;

        const int pageToLoad = std::max(0, targetPage);
        const std::wstring wideQuery = state->searchQuery.empty() ? L"cat" : state->searchQuery;
        const std::string utf8Query = WideToUtf8(wideQuery);
        rorno::native::RornoCore::addHistoryEntry(state->config, utf8Query);
        PersistConfigNow(hwnd, state, false);

        const int gen = ++state->generationId;
        const int limitCopy = state->config.pageLimit;
        const int timeoutCopy = state->config.timeoutSeconds;
        const std::string apiKeyCopy = state->config.apiKey;
        const std::string userIdCopy = state->config.userId;
        const rorno::native::RornoCore* corePtr = &state->core;

        state->isSearching = true;
        state->statusText = L"Поиск \"" + wideQuery + L"\" (стр. " + std::to_wstring(pageToLoad) + L")...";
        if (state->refreshBtnHwnd) EnableWindow(state->refreshBtnHwnd, FALSE);
        if (state->prevBtnHwnd) EnableWindow(state->prevBtnHwnd, FALSE);
        if (state->nextBtnHwnd) EnableWindow(state->nextBtnHwnd, FALSE);
        if (state->settingsBtnHwnd) EnableWindow(state->settingsBtnHwnd, FALSE);
        if (state->modeToggleBtnHwnd) EnableWindow(state->modeToggleBtnHwnd, FALSE);
        InvalidateRect(hwnd, nullptr, FALSE);

        std::thread([hwnd, state, corePtr, wideQuery, utf8Query, pageToLoad, limitCopy, apiKeyCopy, userIdCopy, timeoutCopy, gen]() {
            auto* payload = new SearchResultPayload();
            payload->query = wideQuery;
            payload->page = pageToLoad;

            std::string err;
            payload->ok = corePtr->fetchPosts(utf8Query, pageToLoad, limitCopy, apiKeyCopy, userIdCopy, timeoutCopy, payload->rawPosts, err);
            payload->errorText = Utf8ToWide(err);

            if (state->generationId != gen) {
                delete payload;
                return;
            }
            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                delete state->pendingSearch;
                state->pendingSearch = payload;
            }
            PostMessageW(hwnd, WM_APP_SEARCH_DONE, 0, 0);
            }).detach();
    }

    void LoadDraftFromProfile(WindowAppState* state, size_t idx) {
        if (!state || state->profiles.empty()) return;
        state->activeProfileIndex = std::min(idx, state->profiles.size() - 1);
        const LocalProfile& p = state->profiles[state->activeProfileIndex];
        state->draftProfileName = p.name;
        state->draftApiKey = p.apiKey;
        state->draftUserId = p.userId;
        state->draftQuery = p.defaultQuery.empty() ? L"cat" : p.defaultQuery;
        state->draftBlacklist = p.blacklist;
        state->draftTheme = p.theme.empty() ? L"obsidian" : p.theme;
    }

    void OpenSettingsModal(WindowAppState* state) {
        if (!state) return;
        if (state->profiles.empty()) {
            LoadLocalProfilesFromDisk(state->core, state->config, state->profiles, state->activeProfileIndex);
        }
        state->settingsOpen = true;
        state->maskApiKey = true;
        LoadDraftFromProfile(state, state->activeProfileIndex);
        state->draftTimeout = std::to_wstring(state->config.timeoutSeconds);
        state->draftLimit = std::to_wstring(state->config.pageLimit);
        state->draftWidth = std::to_wstring(state->config.windowWidth);
        state->draftHeight = std::to_wstring(state->config.windowHeight);
        state->draftMaximized = state->config.windowMaximized;
        state->draftTheme = Utf8ToWide(state->themeKey);
        state->draftAuthCleared = false;
        SetActiveField(state, FIELD_SET_API_KEY);
    }

    void CloseSettingsModal(HWND hwnd, WindowAppState* state, bool apply) {
        if (!state) return;
        if (apply) {
            if (state->profiles.empty()) {
                LocalProfile lp;
                state->profiles.push_back(std::move(lp));
                state->activeProfileIndex = 0;
            }
            LocalProfile& cur = state->profiles[state->activeProfileIndex];
            cur.name = state->draftProfileName.empty() ? L"Локальный профиль" : state->draftProfileName;
            // Не затираем сохранённые API Key / User ID пустыми строками,
            // если пользователь явно не нажал «Очистить API/ID».
            if (!state->draftApiKey.empty() || state->draftAuthCleared) {
                cur.apiKey = state->draftApiKey;
            }
            if (!state->draftUserId.empty() || state->draftAuthCleared) {
                cur.userId = state->draftUserId;
            }
            cur.defaultQuery = state->draftQuery.empty() ? L"cat" : state->draftQuery;
            cur.blacklist = state->draftBlacklist;
            cur.theme = state->draftTheme.empty() ? L"obsidian" : state->draftTheme;

            const int prevW = state->config.windowWidth;
            const int prevH = state->config.windowHeight;
            const bool prevMax = state->config.windowMaximized;

            state->config.apiKey = WideToUtf8(cur.apiKey);
            state->config.userId = WideToUtf8(cur.userId);
            state->searchQuery = cur.defaultQuery;
            state->blacklistRaw = cur.blacklist;
            state->config.timeoutSeconds = ParseIntOrDefault(state->draftTimeout, 20, 5, 300);
            state->config.pageLimit = ParseIntOrDefault(state->draftLimit, 40, 1, 100);
            state->config.windowWidth = ParseIntOrDefault(state->draftWidth, 1280, 640, 7680);
            state->config.windowHeight = ParseIntOrDefault(state->draftHeight, 800, 480, 4320);
            state->config.windowMaximized = state->draftMaximized;
            state->themeKey = WideToUtf8(cur.theme);
            state->config.theme = state->themeKey;
            RebuildBrushesForTheme(state);

            PersistConfigNow(hwnd, state, false);
            SaveLocalProfilesToDisk(state->core, state->config, state->profiles, state->activeProfileIndex);

            if (hwnd && IsWindow(hwnd)) {
                if (state->config.windowMaximized != prevMax) {
                    ShowWindow(hwnd, state->config.windowMaximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
                }
                if (!state->config.windowMaximized && (state->config.windowWidth != prevW || state->config.windowHeight != prevH)) {
                    SetWindowPos(hwnd, nullptr, 0, 0, state->config.windowWidth, state->config.windowHeight, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            ApplyFilterSortAndRebuildCards(hwnd, state);
            const bool hasAuth = !state->config.apiKey.empty() && !state->config.userId.empty();
            state->statusText = L"Профиль «" + cur.name + L"» сохранён (" +
                std::wstring(hasAuth ? L"API Key + User ID заданы" : L"без API Key/User ID") +
                L", тег: " + state->searchQuery + L")";
        }
        state->settingsOpen = false;
        state->activeField = FIELD_QUERY;
    }

    void OpenProfileFolder(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        const std::wstring dir = GetProfileDirectoryPath(state->core, state->config);
        if (dir.empty()) return;
        CreateDirectoryW(dir.c_str(), nullptr);
        HINSTANCE res = ShellExecuteW(hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(res) <= 32) {
            state->statusText = L"Не удалось открыть папку профиля: " + dir;
            if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    struct TopBarLayout {
        D2D1_RECT_F titleRect;
        D2D1_RECT_F navSearch;
        D2D1_RECT_F navFeed;
        D2D1_RECT_F navProfiles;
        D2D1_RECT_F navSettings;
        bool navVisible = false;
        D2D1_RECT_F profileBtn;
        D2D1_RECT_F favoritesBtn;
        D2D1_RECT_F prevBtn;
        D2D1_RECT_F nextBtn;
        D2D1_RECT_F refreshBtn;
        D2D1_RECT_F queryBox;
        D2D1_RECT_F blacklistBox;
        D2D1_RECT_F sortChip;
        D2D1_RECT_F photoChip;
        D2D1_RECT_F gifChip;
        D2D1_RECT_F videoChip;
        D2D1_RECT_F audioChip;
    };

    TopBarLayout GetTopBarLayout(float width) {
        TopBarLayout r{};
        const float rightMargin = 16.0f;
        const float top = 12.0f;
        const float bot = 38.0f;

        // Верхняя строка: справа Direct2D-кнопки «Профиль» и «Избранное»,
        // левее них — дочерние Win32-кнопки «Назад», «Далее», «Обновить».
        const float profileW = std::clamp(width * 0.14f, 120.0f, 176.0f);
        const float favW = std::clamp(width * 0.11f, 100.0f, 132.0f);
        const float refreshW = std::clamp(width * 0.09f, 84.0f, 114.0f);
        const float pageW = std::clamp(width * 0.055f, 56.0f, 68.0f);

        r.profileBtn = D2D1::RectF(width - rightMargin - profileW, top, width - rightMargin, bot);
        r.favoritesBtn = D2D1::RectF(r.profileBtn.left - 8.0f - favW, top, r.profileBtn.left - 8.0f, bot);

        r.refreshBtn = D2D1::RectF(r.favoritesBtn.left - 10.0f - refreshW, top, r.favoritesBtn.left - 10.0f, bot);
        r.nextBtn = D2D1::RectF(r.refreshBtn.left - 6.0f - pageW, top, r.refreshBtn.left - 6.0f, bot);
        r.prevBtn = D2D1::RectF(r.nextBtn.left - 6.0f - pageW, top, r.nextBtn.left - 6.0f, bot);

        r.titleRect = D2D1::RectF(18.0f, 11.0f, std::min(190.0f, std::max(120.0f, r.prevBtn.left - 8.0f)), 42.0f);

        // Плитки навигации со значками: Поиск / Лента / Профили / Настройки.
        // Размещаются между заголовком и правой группой кнопок; при нехватке места скрываются.
        const float navLeft = r.titleRect.right + 14.0f;
        const float navRight = r.prevBtn.left - 12.0f;
        const float navAvail = navRight - navLeft;
        const float navGap = 6.0f;
        const float navTileW = (navAvail - navGap * 3.0f) / 4.0f;
        if (navTileW >= 44.0f) {
            r.navVisible = true;
            const float tw = std::min(navTileW, 104.0f);
            float nx = navLeft;
            r.navSearch = D2D1::RectF(nx, 10.0f, nx + tw, 40.0f); nx += tw + navGap;
            r.navFeed = D2D1::RectF(nx, 10.0f, nx + tw, 40.0f); nx += tw + navGap;
            r.navProfiles = D2D1::RectF(nx, 10.0f, nx + tw, 40.0f); nx += tw + navGap;
            r.navSettings = D2D1::RectF(nx, 10.0f, nx + tw, 40.0f);
        }

        // Вторая строка: поля тега/чёрного списка, сортировка и чипы типов медиа.
        const float r2Top = 48.0f;
        const float r2Bot = 74.0f;
        const float leftMargin = 18.0f;
        const float gap = 8.0f;
        const float sortW = std::clamp(width * 0.09f, 84.0f, 110.0f);
        const float chipW = std::clamp(width * 0.05f, 48.0f, 62.0f);
        const float chipGap = 5.0f;
        const float chipsTotal = sortW + 6.0f + chipW * 4.0f + chipGap * 3.0f;
        const float fieldsTotal = std::max(120.0f, width - leftMargin - rightMargin - gap - 10.0f - chipsTotal);
        const float queryW = std::clamp(fieldsTotal * 0.45f, 110.0f, 230.0f);
        const float blacklistW = std::clamp(fieldsTotal - queryW - gap, 110.0f, 220.0f);

        r.queryBox = D2D1::RectF(leftMargin, r2Top, leftMargin + queryW, r2Bot);
        r.blacklistBox = D2D1::RectF(r.queryBox.right + gap, r2Top, r.queryBox.right + gap + blacklistW, r2Bot);

        float cx = r.blacklistBox.right + 10.0f;
        r.sortChip = D2D1::RectF(cx, r2Top, cx + sortW, r2Bot);
        cx += sortW + 6.0f;

        r.photoChip = D2D1::RectF(cx, r2Top, cx + chipW, r2Bot); cx += chipW + chipGap;
        r.gifChip = D2D1::RectF(cx, r2Top, cx + chipW, r2Bot); cx += chipW + chipGap;
        r.videoChip = D2D1::RectF(cx, r2Top, cx + chipW, r2Bot); cx += chipW + chipGap;
        r.audioChip = D2D1::RectF(cx, r2Top, cx + chipW, r2Bot);
        return r;
    }

    void LayoutChildControls(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        const BOOL showTopButtons = (!state->fullscreenOpen && !state->settingsOpen) ? TRUE : FALSE;
        if (state->refreshBtnHwnd) ShowWindow(state->refreshBtnHwnd, showTopButtons ? SW_SHOW : SW_HIDE);
        if (state->nextBtnHwnd) ShowWindow(state->nextBtnHwnd, showTopButtons ? SW_SHOW : SW_HIDE);
        if (state->prevBtnHwnd) ShowWindow(state->prevBtnHwnd, showTopButtons ? SW_SHOW : SW_HIDE);
        if (state->settingsBtnHwnd) ShowWindow(state->settingsBtnHwnd, SW_HIDE);
        if (state->modeToggleBtnHwnd) ShowWindow(state->modeToggleBtnHwnd, SW_HIDE);

        if (!showTopButtons) return;

        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float w = static_cast<float>(std::max<LONG>(640, rc.right - rc.left));
        const TopBarLayout bars = GetTopBarLayout(w);

        auto place = [](HWND btn, const D2D1_RECT_F& r) {
            if (!btn) return;
            MoveWindow(btn,
                static_cast<int>(r.left),
                static_cast<int>(r.top),
                std::max<int>(1, static_cast<int>(r.right - r.left)),
                std::max<int>(1, static_cast<int>(r.bottom - r.top)),
                TRUE);
        };
        place(state->prevBtnHwnd, bars.prevBtn);
        place(state->nextBtnHwnd, bars.nextBtn);
        place(state->refreshBtnHwnd, bars.refreshBtn);
    }

    SettingsModalRects GetSettingsModalRects(float width, float height) {
        const float modalW = std::min(700.0f, std::max(620.0f, width - 56.0f));
        const float modalH = std::min(660.0f, std::max(600.0f, height - 40.0f));
        const float left = (width - modalW) * 0.5f;
        const float top = (height - modalH) * 0.5f;
        const float right = left + modalW;
        const float bottom = top + modalH;

        const float padX = 20.0f;
        const float labelW = 160.0f;
        const float fieldLeft = left + padX + labelW;
        const float fieldRight = right - padX;
        const float fieldH = 29.0f;
        const float rowGap = 37.0f;

        const float folderBtnW = 128.0f;
        const float profRowY = top + 78.0f;
        const float firstY = profRowY + rowGap;

        const float actionBtnW = 92.0f;
        const float actionGap = 6.0f;
        const float apiKeyRight = fieldRight - (actionBtnW * 2.0f + actionGap * 2.0f);
        const float userIdRight = fieldRight - (actionBtnW + actionGap);

        const float delBtnW = 86.0f;
        const float newBtnW = 86.0f;
        const float cycleBtnW = 108.0f;
        const float nameBoxRight = fieldRight - (delBtnW + newBtnW + cycleBtnW + actionGap * 3.0f);

        SettingsModalRects r{};
        r.modalBox = D2D1::RectF(left, top, right, bottom);
        r.openFolderBtn = D2D1::RectF(right - padX - folderBtnW, top + 46.0f, right - padX, top + 72.0f);

        r.profileNameBox = D2D1::RectF(fieldLeft, profRowY, nameBoxRight, profRowY + fieldH);
        r.cycleProfileBtn = D2D1::RectF(nameBoxRight + actionGap, profRowY, nameBoxRight + actionGap + cycleBtnW, profRowY + fieldH);
        r.newProfileBtn = D2D1::RectF(r.cycleProfileBtn.right + actionGap, profRowY, r.cycleProfileBtn.right + actionGap + newBtnW, profRowY + fieldH);
        r.deleteProfileBtn = D2D1::RectF(r.newProfileBtn.right + actionGap, profRowY, fieldRight, profRowY + fieldH);

        r.apiKeyBox = D2D1::RectF(fieldLeft, firstY, apiKeyRight, firstY + fieldH);
        r.maskApiKeyBtn = D2D1::RectF(apiKeyRight + actionGap, firstY, apiKeyRight + actionGap + actionBtnW, firstY + fieldH);
        r.pasteApiKeyBtn = D2D1::RectF(apiKeyRight + actionGap * 2.0f + actionBtnW, firstY, fieldRight, firstY + fieldH);

        const float row2Y = firstY + rowGap;
        r.userIdBox = D2D1::RectF(fieldLeft, row2Y, userIdRight, row2Y + fieldH);
        r.pasteUserIdBtn = D2D1::RectF(userIdRight + actionGap, row2Y, fieldRight, row2Y + fieldH);

        const float row3Y = firstY + rowGap * 2.0f;
        r.queryBox = D2D1::RectF(fieldLeft, row3Y, fieldRight, row3Y + fieldH);

        const float row4Y = firstY + rowGap * 3.0f;
        r.blacklistBox = D2D1::RectF(fieldLeft, row4Y, fieldRight, row4Y + fieldH);

        const float row5Y = firstY + rowGap * 4.0f;
        r.timeoutBox = D2D1::RectF(fieldLeft, row5Y, fieldLeft + 100.0f, row5Y + fieldH);
        r.limitBox = D2D1::RectF(fieldLeft + 190.0f, row5Y, fieldLeft + 290.0f, row5Y + fieldH);

        const float row6Y = firstY + rowGap * 5.0f;
        r.widthBox = D2D1::RectF(fieldLeft, row6Y, fieldLeft + 100.0f, row6Y + fieldH);
        r.heightBox = D2D1::RectF(fieldLeft + 116.0f, row6Y, fieldLeft + 216.0f, row6Y + fieldH);

        const float row7Y = firstY + rowGap * 6.0f + 4.0f;
        r.maximizedBox = D2D1::RectF(left + padX, row7Y, left + padX + 270.0f, row7Y + 24.0f);

        // Ряд кнопок выбора темы (5 тем) под чекбоксом.
        const float themeY = row7Y + 32.0f;
        const float themeGap = 6.0f;
        const float themeW = (fieldRight - (left + padX) - themeGap * 4.0f) / 5.0f;
        for (int i = 0; i < 5; ++i) {
            const float tx = left + padX + static_cast<float>(i) * (themeW + themeGap);
            r.themeBtns[i] = D2D1::RectF(tx, themeY, tx + themeW, themeY + 30.0f);
        }

        const float btnH = 34.0f;
        const float btnY = bottom - 48.0f;
        r.cancelBtn = D2D1::RectF(right - padX - 120.0f, btnY, right - padX, btnY + btnH);
        r.saveBtn = D2D1::RectF(r.cancelBtn.left - 10.0f - 130.0f, btnY, r.cancelBtn.left - 10.0f, btnY + btnH);
        r.clearProfileBtn = D2D1::RectF(left + padX, btnY, left + padX + 152.0f, btnY + btnH);
        return r;
    }

    FullscreenBarRects GetFullscreenBarRects(float width) {
        FullscreenBarRects r{};
        const float top = 12.0f;
        const float bot = 46.0f;
        const float closeW = 132.0f;
        const float saveW = 122.0f;
        const float favW = 142.0f;
        const float stepW = 64.0f;

        r.closeBtn = D2D1::RectF(std::max(440.0f, width - closeW - 18.0f), top, std::max(572.0f, width - 18.0f), bot);
        r.saveBtn = D2D1::RectF(r.closeBtn.left - saveW - 8.0f, top, r.closeBtn.left - 8.0f, bot);
        r.favBtn = D2D1::RectF(r.saveBtn.left - favW - 8.0f, top, r.saveBtn.left - 8.0f, bot);
        r.nextBtn = D2D1::RectF(r.favBtn.left - stepW - 8.0f, top, r.favBtn.left - 8.0f, bot);
        r.prevBtn = D2D1::RectF(r.nextBtn.left - stepW - 6.0f, top, r.nextBtn.left - 6.0f, bot);
        return r;
    }

    FullscreenPlayerRects GetFullscreenPlayerRects(float width, float height) {
        FullscreenPlayerRects r{};
        const float barH = 64.0f;
        const float barTop = height - barH;
        r.bar = D2D1::RectF(0.0f, barTop, width, height);

        const float padX = 18.0f;
        const float rowTop = barTop + 10.0f;
        const float rowBot = barTop + 40.0f;
        const float btnH = 30.0f;

        const float playW = 96.0f;
        const float loopW = 84.0f;
        const float muteW = 84.0f;
        const float timeW = 104.0f;
        const float volW = 120.0f;
        const float gap = 8.0f;

        r.playBtn = D2D1::RectF(padX, rowTop, padX + playW, rowTop + btnH);
        r.loopBtn = D2D1::RectF(r.playBtn.right + gap, rowTop, r.playBtn.right + gap + loopW, rowTop + btnH);
        r.muteBtn = D2D1::RectF(r.loopBtn.right + gap, rowTop, r.loopBtn.right + gap + muteW, rowTop + btnH);

        r.volumeSlider = D2D1::RectF(r.muteBtn.right + gap, rowTop + 10.0f, r.muteBtn.right + gap + volW, rowTop + 20.0f);
        r.timeText = D2D1::RectF(width - padX - timeW, rowTop, width - padX, rowTop + btnH);

        const float timelineLeft = r.volumeSlider.right + gap + 8.0f;
        const float timelineRight = std::max(timelineLeft + 60.0f, r.timeText.left - gap);
        r.timeline = D2D1::RectF(timelineLeft, rowTop + 10.0f, timelineRight, rowTop + 20.0f);
        return r;
    }

    bool PointInRect(float px, float py, const D2D1_RECT_F& r) {
        return px >= r.left && px <= r.right && py >= r.top && py <= r.bottom;
    }

    std::wstring* GetActiveBuffer(WindowAppState* state) {
        if (!state) return nullptr;
        switch (state->activeField) {
        case FIELD_QUERY:            return &state->searchQuery;
        case FIELD_BLACKLIST:        return &state->blacklistRaw;
        case FIELD_SET_PROFILE_NAME: return &state->draftProfileName;
        case FIELD_SET_API_KEY:      return &state->draftApiKey;
        case FIELD_SET_USER_ID:      return &state->draftUserId;
        case FIELD_SET_QUERY:        return &state->draftQuery;
        case FIELD_SET_BLACKLIST:    return &state->draftBlacklist;
        case FIELD_SET_TIMEOUT:      return &state->draftTimeout;
        case FIELD_SET_LIMIT:        return &state->draftLimit;
        case FIELD_SET_WIDTH:        return &state->draftWidth;
        case FIELD_SET_HEIGHT:       return &state->draftHeight;
        default: return nullptr;
        }
    }

    bool IsNumericOnlyField(int field) {
        return field == FIELD_SET_TIMEOUT || field == FIELD_SET_LIMIT || field == FIELD_SET_WIDTH || field == FIELD_SET_HEIGHT;
    }

    void ResetCaretToEnd(WindowAppState* state) {
        if (!state) return;
        std::wstring* buf = GetActiveBuffer(state);
        const int len = buf ? static_cast<int>(buf->size()) : 0;
        state->caretPos = len;
        state->selAnchor = len;
    }

    void SetActiveField(WindowAppState* state, int field) {
        if (!state) return;
        state->activeField = field;
        ResetCaretToEnd(state);
    }

    void GetSelectionRange(const WindowAppState* state, int len, int& outStart, int& outEnd) {
        int a = std::clamp(state->selAnchor, 0, len);
        int b = std::clamp(state->caretPos, 0, len);
        if (a > b) std::swap(a, b);
        outStart = a;
        outEnd = b;
    }

    void DeleteSelection(WindowAppState* state, std::wstring& buf) {
        int s = 0, e = 0;
        GetSelectionRange(state, static_cast<int>(buf.size()), s, e);
        if (e > s) {
            buf.erase(static_cast<size_t>(s), static_cast<size_t>(e - s));
            state->caretPos = s;
            state->selAnchor = s;
        }
    }

    void InsertTextAtCaret(WindowAppState* state, std::wstring& buf, const std::wstring& text) {
        DeleteSelection(state, buf);
        const int pos = std::clamp(state->caretPos, 0, static_cast<int>(buf.size()));
        buf.insert(static_cast<size_t>(pos), text);
        state->caretPos = pos + static_cast<int>(text.size());
        state->selAnchor = state->caretPos;
    }

    std::wstring ReadClipboardText(HWND hwnd, bool numericOnly) {
        std::wstring cleaned;
        if (!OpenClipboard(hwnd)) return cleaned;
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            const wchar_t* pszText = static_cast<const wchar_t*>(GlobalLock(hData));
            if (pszText) {
                std::wstring pasted(pszText);
                GlobalUnlock(hData);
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
            }
        }
        CloseClipboard();
        return cleaned;
    }

    void WriteClipboardText(HWND hwnd, const std::wstring& text) {
        if (!OpenClipboard(hwnd)) return;
        EmptyClipboard();
        const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hMem) {
            void* dst = GlobalLock(hMem);
            if (dst) {
                memcpy(dst, text.c_str(), bytes);
                GlobalUnlock(hMem);
                if (!SetClipboardData(CF_UNICODETEXT, hMem)) GlobalFree(hMem);
            }
            else {
                GlobalFree(hMem);
            }
        }
        CloseClipboard();
    }

    void AfterFieldEdit(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        if (!state->settingsOpen && state->activeField == FIELD_BLACKLIST) {
            ApplyFilterSortAndRebuildCards(hwnd, state);
        }
        else {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void PasteFromClipboard(HWND hwnd, WindowAppState* state) {
        std::wstring* target = GetActiveBuffer(state);
        if (!target) return;
        const std::wstring cleaned = ReadClipboardText(hwnd, IsNumericOnlyField(state->activeField));
        if (!cleaned.empty()) {
            InsertTextAtCaret(state, *target, cleaned);
            AfterFieldEdit(hwnd, state);
        }
    }

    void CopyActiveFieldToClipboard(HWND hwnd, WindowAppState* state) {
        const std::wstring* src = GetActiveBuffer(state);
        if (!src || src->empty()) return;
        int s = 0, e = 0;
        GetSelectionRange(state, static_cast<int>(src->size()), s, e);
        const std::wstring piece = (e > s) ? src->substr(static_cast<size_t>(s), static_cast<size_t>(e - s)) : *src;
        if (!piece.empty()) WriteClipboardText(hwnd, piece);
    }

    void CutActiveFieldToClipboard(HWND hwnd, WindowAppState* state) {
        std::wstring* buf = GetActiveBuffer(state);
        if (!buf || buf->empty()) return;
        int s = 0, e = 0;
        GetSelectionRange(state, static_cast<int>(buf->size()), s, e);
        if (e <= s) { s = 0; e = static_cast<int>(buf->size()); }
        const std::wstring piece = buf->substr(static_cast<size_t>(s), static_cast<size_t>(e - s));
        if (!piece.empty()) WriteClipboardText(hwnd, piece);
        buf->erase(static_cast<size_t>(s), static_cast<size_t>(e - s));
        state->caretPos = s;
        state->selAnchor = s;
        AfterFieldEdit(hwnd, state);
    }

    void DrawString(ID2D1HwndRenderTarget* rt,
        const std::wstring& text,
        IDWriteTextFormat* fmt,
        const D2D1_RECT_F& rect,
        ID2D1SolidColorBrush* brush) {
        if (!rt || !fmt || !brush || text.empty()) return;
        rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, rect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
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

    void DrawInputBox(ID2D1HwndRenderTarget* rt,
        WindowAppState* state,
        int fieldId,
        const D2D1_RECT_F& rect,
        const std::wstring& value,
        const std::wstring& placeholder,
        bool masked = false) {
        const bool isActive = (state->activeField == fieldId);
        rt->FillRectangle(rect, state->cardBrush);
        rt->DrawRectangle(rect, isActive ? state->accentBrush : state->borderBrush, isActive ? 2.0f : 1.0f);

        std::wstring shown = value;
        if (masked && !value.empty()) {
            shown.assign(value.size(), L'•');
        }
        const D2D1_RECT_F textRect = D2D1::RectF(rect.left + 8.0f, rect.top + 5.0f, rect.right - 8.0f, rect.bottom - 3.0f);
        if (shown.empty()) {
            DrawString(rt, placeholder, state->smallFormat, textRect, state->mutedTextBrush);
            if (isActive) {
                rt->FillRectangle(D2D1::RectF(textRect.left, textRect.top + 2.0f, textRect.left + 1.5f, textRect.bottom - 2.0f), state->textBrush);
            }
            return;
        }

        // Измеряем ширину символов для отрисовки выделения и каретки.
        std::vector<float> advances(shown.size(), 0.0f);
        float totalW = 0.0f;
        if (state->dwriteFactory && state->smallFormat) {
            IDWriteTextLayout* layout = nullptr;
            if (SUCCEEDED(state->dwriteFactory->CreateTextLayout(shown.c_str(), static_cast<UINT32>(shown.size()), state->smallFormat, 10000.0f, 100.0f, &layout)) && layout) {
                for (size_t i = 0; i < shown.size(); ++i) {
                    DWRITE_TEXT_METRICS tm{};
                    if (SUCCEEDED(layout->GetMetrics(&tm))) {
                        // приближённая оценка по средней ширине
                    }
                    DWRITE_HIT_TEST_METRICS hm{};
                    float x = 0.0f, y = 0.0f;
                    if (SUCCEEDED(layout->HitTestTextPosition(static_cast<UINT32>(i), FALSE, &x, &y, &hm))) {
                        advances[i] = x;
                    }
                }
                DWRITE_HIT_TEST_METRICS hmEnd{};
                float ex = 0.0f, ey = 0.0f;
                if (SUCCEEDED(layout->HitTestTextPosition(static_cast<UINT32>(shown.size()), FALSE, &ex, &ey, &hmEnd))) {
                    totalW = ex;
                }
                layout->Release();
            }
        }
        auto xAt = [&](int idx) -> float {
            if (idx <= 0) return 0.0f;
            if (idx >= static_cast<int>(shown.size())) return totalW;
            return advances[static_cast<size_t>(idx)];
        };

        if (isActive) {
            int s = 0, e = 0;
            GetSelectionRange(state, static_cast<int>(shown.size()), s, e);
            if (e > s) {
                const float sx = textRect.left + xAt(s);
                const float ex = textRect.left + xAt(e);
                rt->FillRectangle(D2D1::RectF(sx, textRect.top + 1.0f, std::max(sx + 1.0f, ex), textRect.bottom - 1.0f), state->accentBrush);
            }
        }

        DrawString(rt, shown, state->smallFormat, textRect, state->textBrush);

        if (isActive) {
            const int caret = std::clamp(state->caretPos, 0, static_cast<int>(shown.size()));
            const float cx = textRect.left + xAt(caret);
            rt->FillRectangle(D2D1::RectF(cx, textRect.top + 2.0f, cx + 1.5f, textRect.bottom - 2.0f), state->textBrush);
        }
    }

    void DrawChipButton(ID2D1HwndRenderTarget* rt,
        WindowAppState* state,
        const D2D1_RECT_F& rect,
        const std::wstring& label,
        bool active) {
        rt->FillRectangle(rect, active ? state->accentBrush : state->cardBrush);
        rt->DrawRectangle(rect, active ? state->accentBrush : state->borderBrush, 1.0f);
        DrawString(rt, label, state->smallFormat, D2D1::RectF(rect.left + 6.0f, rect.top + 5.0f, rect.right - 4.0f, rect.bottom - 3.0f), state->textBrush);
    }

    void DrawNavTile(ID2D1HwndRenderTarget* rt, WindowAppState* state, const D2D1_RECT_F& rect,
        const std::wstring& glyph, const std::wstring& label, bool active, bool hovered) {
        const ThemePalette& pal = GetThemePalette(state->themeKey);
        const D2D1_COLOR_F fill = active
            ? D2D1::ColorF(pal.accent.r, pal.accent.g, pal.accent.b, 0.92f)
            : (hovered ? D2D1::ColorF(pal.card.r, pal.card.g, pal.card.b, 0.95f)
                       : D2D1::ColorF(pal.card.r, pal.card.g, pal.card.b, 0.55f));
        ID2D1SolidColorBrush* b = nullptr;
        if (SUCCEEDED(rt->CreateSolidColorBrush(fill, &b)) && b) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rect, 8.0f, 8.0f), b);
            b->Release();
        }
        rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, 8.0f, 8.0f),
            active ? state->accentBrush : state->borderBrush, 1.0f);
        const D2D1_RECT_F glyphRect = D2D1::RectF(rect.left + 8.0f, rect.top + 4.0f, rect.left + 30.0f, rect.bottom - 2.0f);
        DrawString(rt, glyph, state->bodyFormat, glyphRect, state->textBrush);
        DrawString(rt, label, state->smallFormat,
            D2D1::RectF(rect.left + 30.0f, rect.top + 6.0f, rect.right - 4.0f, rect.bottom - 2.0f), state->textBrush);
    }

    void OnPaintSettingsOverlay(ID2D1HwndRenderTarget* rt, WindowAppState* state, float w, float h) {
        if (!rt || !state || !state->settingsOpen) return;
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), state->overlayBrush);

        const SettingsModalRects r = GetSettingsModalRects(w, h);
        const float anim = std::clamp(state->modalAnim, 0.0f, 1.0f);
        const float slide = (1.0f - anim) * 18.0f;
        const D2D1_RECT_F modalBox = D2D1::RectF(r.modalBox.left, r.modalBox.top + slide, r.modalBox.right, r.modalBox.bottom + slide);
        rt->FillRectangle(modalBox, state->panelBrush);
        rt->DrawRectangle(modalBox, state->borderBrush, 1.5f);

        DrawString(rt, L"Локальный профиль и настройки Rorno v2.4 PC", state->titleFormat,
            D2D1::RectF(r.modalBox.left + 20.0f, r.modalBox.top + 12.0f, r.modalBox.right - 20.0f, r.modalBox.top + 42.0f), state->textBrush);

        const std::wstring profilePath = GetProfileStorePath(state->core, state->config);
        DrawString(rt, L"Профили: " + profilePath, state->smallFormat,
            D2D1::RectF(r.modalBox.left + 20.0f, r.modalBox.top + 48.0f, r.openFolderBtn.left - 10.0f, r.modalBox.top + 72.0f), state->mutedTextBrush);

        rt->FillRectangle(r.openFolderBtn, state->cardBrush);
        rt->DrawRectangle(r.openFolderBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"Открыть папку", state->smallFormat,
            D2D1::RectF(r.openFolderBtn.left + 12.0f, r.openFolderBtn.top + 4.0f, r.openFolderBtn.right - 6.0f, r.openFolderBtn.bottom), state->textBrush);

        const float labelLeft = r.modalBox.left + 20.0f;
        const float labelRight = r.apiKeyBox.left - 10.0f;

        const std::wstring profCounter = L"Профиль (" + std::to_wstring(state->activeProfileIndex + 1) +
            L"/" + std::to_wstring(std::max<size_t>(1, state->profiles.size())) + L"):";
        DrawString(rt, profCounter, state->bodyFormat, D2D1::RectF(labelLeft, r.profileNameBox.top + 4.0f, labelRight, r.profileNameBox.bottom), state->textBrush);
        DrawInputBox(rt, state, FIELD_SET_PROFILE_NAME, r.profileNameBox, state->draftProfileName, L"Имя профиля...");

        rt->FillRectangle(r.cycleProfileBtn, state->cardBrush);
        rt->DrawRectangle(r.cycleProfileBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"Сменить", state->smallFormat,
            D2D1::RectF(r.cycleProfileBtn.left + 20.0f, r.cycleProfileBtn.top + 5.0f, r.cycleProfileBtn.right - 4.0f, r.cycleProfileBtn.bottom), state->textBrush);

        rt->FillRectangle(r.newProfileBtn, state->cardBrush);
        rt->DrawRectangle(r.newProfileBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"+ Новый", state->smallFormat,
            D2D1::RectF(r.newProfileBtn.left + 14.0f, r.newProfileBtn.top + 5.0f, r.newProfileBtn.right - 4.0f, r.newProfileBtn.bottom), state->textBrush);

        rt->FillRectangle(r.deleteProfileBtn, state->cardBrush);
        rt->DrawRectangle(r.deleteProfileBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"Удалить", state->smallFormat,
            D2D1::RectF(r.deleteProfileBtn.left + 14.0f, r.deleteProfileBtn.top + 5.0f, r.deleteProfileBtn.right - 4.0f, r.deleteProfileBtn.bottom), state->textBrush);

        DrawString(rt, L"API Key:", state->bodyFormat, D2D1::RectF(labelLeft, r.apiKeyBox.top + 4.0f, labelRight, r.apiKeyBox.bottom), state->textBrush);
        DrawInputBox(rt, state, FIELD_SET_API_KEY, r.apiKeyBox, state->draftApiKey, L"Введите API Key...", state->maskApiKey);

        rt->FillRectangle(r.maskApiKeyBtn, state->cardBrush);
        rt->DrawRectangle(r.maskApiKeyBtn, state->borderBrush, 1.0f);
        DrawString(rt, state->maskApiKey ? L"Показать" : L"Скрыть", state->smallFormat,
            D2D1::RectF(r.maskApiKeyBtn.left + 14.0f, r.maskApiKeyBtn.top + 5.0f, r.maskApiKeyBtn.right - 4.0f, r.maskApiKeyBtn.bottom), state->textBrush);

        rt->FillRectangle(r.pasteApiKeyBtn, state->cardBrush);
        rt->DrawRectangle(r.pasteApiKeyBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"Вставить", state->smallFormat,
            D2D1::RectF(r.pasteApiKeyBtn.left + 14.0f, r.pasteApiKeyBtn.top + 5.0f, r.pasteApiKeyBtn.right - 4.0f, r.pasteApiKeyBtn.bottom), state->textBrush);

        DrawString(rt, L"User ID:", state->bodyFormat, D2D1::RectF(labelLeft, r.userIdBox.top + 4.0f, labelRight, r.userIdBox.bottom), state->textBrush);
        DrawInputBox(rt, state, FIELD_SET_USER_ID, r.userIdBox, state->draftUserId, L"Введите User ID...");

        rt->FillRectangle(r.pasteUserIdBtn, state->cardBrush);
        rt->DrawRectangle(r.pasteUserIdBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"Вставить", state->smallFormat,
            D2D1::RectF(r.pasteUserIdBtn.left + 14.0f, r.pasteUserIdBtn.top + 5.0f, r.pasteUserIdBtn.right - 4.0f, r.pasteUserIdBtn.bottom), state->textBrush);

        DrawString(rt, L"Тег по умолчанию:", state->bodyFormat, D2D1::RectF(labelLeft, r.queryBox.top + 4.0f, labelRight, r.queryBox.bottom), state->textBrush);
        DrawInputBox(rt, state, FIELD_SET_QUERY, r.queryBox, state->draftQuery, L"cat");

        DrawString(rt, L"Чёрный список тегов:", state->bodyFormat, D2D1::RectF(labelLeft, r.blacklistBox.top + 4.0f, labelRight, r.blacklistBox.bottom), state->textBrush);
        DrawInputBox(rt, state, FIELD_SET_BLACKLIST, r.blacklistBox, state->draftBlacklist, L"tag1, tag2...");

        DrawString(rt, L"Таймаут (с) / Лимит:", state->bodyFormat, D2D1::RectF(labelLeft, r.timeoutBox.top + 4.0f, labelRight, r.timeoutBox.bottom), state->textBrush);
        DrawInputBox(rt, state, FIELD_SET_TIMEOUT, r.timeoutBox, state->draftTimeout, L"20");
        DrawString(rt, L"Лимит:", state->bodyFormat, D2D1::RectF(r.timeoutBox.right + 12.0f, r.timeoutBox.top + 4.0f, r.limitBox.left - 6.0f, r.timeoutBox.bottom), state->textBrush);
        DrawInputBox(rt, state, FIELD_SET_LIMIT, r.limitBox, state->draftLimit, L"40");

        DrawString(rt, L"Окно (Ш x В):", state->bodyFormat, D2D1::RectF(labelLeft, r.widthBox.top + 4.0f, labelRight, r.widthBox.bottom), state->textBrush);
        DrawInputBox(rt, state, FIELD_SET_WIDTH, r.widthBox, state->draftWidth, L"1280");
        DrawInputBox(rt, state, FIELD_SET_HEIGHT, r.heightBox, state->draftHeight, L"800");

        rt->FillRectangle(r.maximizedBox, state->draftMaximized ? state->accentBrush : state->cardBrush);
        rt->DrawRectangle(r.maximizedBox, state->borderBrush, 1.0f);
        DrawString(rt, state->draftMaximized ? L"[X] На весь экран при запуске" : L"[ ] На весь экран при запуске", state->bodyFormat,
            D2D1::RectF(r.maximizedBox.left + 8.0f, r.maximizedBox.top + 2.0f, r.maximizedBox.right - 8.0f, r.maximizedBox.bottom + 4.0f), state->textBrush);

        // Кнопки выбора темы (5 тем) с цветовыми образцами.
        for (int i = 0; i < kThemeCount; ++i) {
            const D2D1_RECT_F& tb = r.themeBtns[i];
            const bool sel = (state->draftTheme == kThemes[i].key);
            rt->FillRectangle(tb, sel ? state->accentBrush : state->cardBrush);
            rt->DrawRectangle(tb, sel ? state->accentBrush : state->borderBrush, sel ? 2.0f : 1.0f);
            ID2D1SolidColorBrush* sw = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(kThemes[i].accent, &sw)) && sw) {
                rt->FillRectangle(D2D1::RectF(tb.left + 6.0f, tb.top + 8.0f, tb.left + 18.0f, tb.bottom - 8.0f), sw);
                sw->Release();
            }
            DrawString(rt, kThemes[i].label, state->smallFormat,
                D2D1::RectF(tb.left + 22.0f, tb.top + 6.0f, tb.right - 4.0f, tb.bottom - 2.0f), state->textBrush);
        }

        rt->FillRectangle(r.clearProfileBtn, state->cardBrush);
        rt->DrawRectangle(r.clearProfileBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"Очистить API/ID", state->smallFormat,
            D2D1::RectF(r.clearProfileBtn.left + 20.0f, r.clearProfileBtn.top + 8.0f, r.clearProfileBtn.right - 8.0f, r.clearProfileBtn.bottom), state->textBrush);

        rt->FillRectangle(r.saveBtn, state->accentBrush);
        DrawString(rt, L"Сохранить", state->bodyFormat, D2D1::RectF(r.saveBtn.left + 26.0f, r.saveBtn.top + 6.0f, r.saveBtn.right - 8.0f, r.saveBtn.bottom), state->textBrush);

        rt->FillRectangle(r.cancelBtn, state->cardBrush);
        rt->DrawRectangle(r.cancelBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"Отмена", state->bodyFormat, D2D1::RectF(r.cancelBtn.left + 30.0f, r.cancelBtn.top + 6.0f, r.cancelBtn.right - 8.0f, r.cancelBtn.bottom), state->textBrush);
    }

    void OnPaintFullscreenOverlay(ID2D1HwndRenderTarget* rt, WindowAppState* state, float w, float h) {
        if (!rt || !state || !state->fullscreenOpen) return;
        const ThemePalette& pal = GetThemePalette(state->themeKey);
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, h), state->overlayBrush);

        const float topBarH = 58.0f;
        const bool playerMode = state->playerActive || state->playerLoading || state->playerFailed;
        const float bottomBarH = playerMode ? 64.0f : 38.0f;

        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, topBarH), state->panelBrush);
        rt->DrawLine(D2D1::Point2F(0.0f, topBarH), D2D1::Point2F(w, topBarH), state->borderBrush, 1.0f);

        const FullscreenBarRects btns = GetFullscreenBarRects(w);
        std::wstring headerTitle = L"Полноэкранный просмотр";
        bool isFav = false;
        if (state->fullscreenCardIndex < state->items.size()) {
            const auto& card = state->items[state->fullscreenCardIndex];
            headerTitle = L"[" + std::to_wstring(state->fullscreenCardIndex + 1) + L"/" + std::to_wstring(state->items.size()) +
                L"] " + card.title + L" — " + card.subtitle;
            isFav = state->core.isFavorite(card.post.id);
        }
        DrawString(rt, headerTitle, state->bodyFormat, D2D1::RectF(18.0f, 16.0f, std::max(180.0f, btns.prevBtn.left - 14.0f), 44.0f), state->textBrush);

        rt->FillRectangle(btns.prevBtn, state->cardBrush);
        rt->DrawRectangle(btns.prevBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"← Пред.", state->smallFormat,
            D2D1::RectF(btns.prevBtn.left + 8.0f, btns.prevBtn.top + 8.0f, btns.prevBtn.right - 4.0f, btns.prevBtn.bottom), state->textBrush);

        rt->FillRectangle(btns.nextBtn, state->cardBrush);
        rt->DrawRectangle(btns.nextBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"След. →", state->smallFormat,
            D2D1::RectF(btns.nextBtn.left + 8.0f, btns.nextBtn.top + 8.0f, btns.nextBtn.right - 4.0f, btns.nextBtn.bottom), state->textBrush);

        rt->FillRectangle(btns.favBtn, isFav ? state->accentBrush : state->cardBrush);
        rt->DrawRectangle(btns.favBtn, isFav ? state->accentBrush : state->borderBrush, 1.0f);
        DrawString(rt, isFav ? L"★ В избранном" : L"☆ В избранное", state->smallFormat,
            D2D1::RectF(btns.favBtn.left + 12.0f, btns.favBtn.top + 8.0f, btns.favBtn.right - 6.0f, btns.favBtn.bottom), state->textBrush);

        rt->FillRectangle(btns.saveBtn, state->cardBrush);
        rt->DrawRectangle(btns.saveBtn, state->borderBrush, 1.0f);
        DrawString(rt, L"Сохранить файл", state->smallFormat,
            D2D1::RectF(btns.saveBtn.left + 14.0f, btns.saveBtn.top + 8.0f, btns.saveBtn.right - 6.0f, btns.saveBtn.bottom), state->textBrush);

        rt->FillRectangle(btns.closeBtn, state->accentBrush);
        DrawString(rt, L"Закрыть (ESC)", state->smallFormat,
            D2D1::RectF(btns.closeBtn.left + 18.0f, btns.closeBtn.top + 8.0f, btns.closeBtn.right - 6.0f, btns.closeBtn.bottom), state->textBrush);

        const D2D1_RECT_F viewBox = D2D1::RectF(24.0f, topBarH + 14.0f, w - 24.0f, h - bottomBarH - 12.0f);

        if (playerMode) {
            if (state->playerActive && state->playerIsVideo && state->playerBitmap) {
                DrawFittedBitmap(rt, state->playerBitmap, viewBox);
            }
            else if (state->playerActive && state->playerIsAudio) {
                DrawString(rt, L"♪ Аудио", state->titleFormat,
                    D2D1::RectF(viewBox.left, (viewBox.top + viewBox.bottom) * 0.5f - 40.0f, viewBox.right, (viewBox.top + viewBox.bottom) * 0.5f),
                    state->textBrush);
                const std::wstring audioSub = state->playerStatus.empty() ? L"Воспроизведение аудио" : state->playerStatus;
                DrawString(rt, audioSub, state->bodyFormat,
                    D2D1::RectF(viewBox.left, (viewBox.top + viewBox.bottom) * 0.5f - 4.0f, viewBox.right, (viewBox.top + viewBox.bottom) * 0.5f + 30.0f),
                    state->mutedTextBrush);
            }
            else if (state->playerActive && state->playerIsVideo && !state->playerBitmap) {
                DrawString(rt, L"Ожидание видеокадра...", state->bodyFormat,
                    D2D1::RectF(viewBox.left, (viewBox.top + viewBox.bottom) * 0.5f - 14.0f, viewBox.right, (viewBox.top + viewBox.bottom) * 0.5f + 24.0f),
                    state->mutedTextBrush);
            }
            else {
                const std::wstring msg = state->playerFailed
                    ? (state->playerStatus.empty() ? L"Не удалось воспроизвести медиафайл" : state->playerStatus)
                    : (state->playerStatus.empty() ? L"Загрузка медиафайла..." : state->playerStatus);
                DrawString(rt, msg, state->bodyFormat,
                    D2D1::RectF(viewBox.left, (viewBox.top + viewBox.bottom) * 0.5f - 14.0f, viewBox.right, (viewBox.top + viewBox.bottom) * 0.5f + 24.0f),
                    state->mutedTextBrush);
            }
        }
        else if (state->fullscreenBitmap) {
            DrawFittedBitmap(rt, state->fullscreenBitmap, viewBox);
            const float fade = std::clamp(state->fullscreenFade, 0.0f, 1.0f);
            if (fade < 0.999f) {
                ID2D1SolidColorBrush* fb = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(pal.bg.r, pal.bg.g, pal.bg.b, 1.0f - fade), &fb)) && fb) {
                    rt->FillRectangle(viewBox, fb);
                    fb->Release();
                }
            }
        }
        else {
            const std::wstring msg = state->fullscreenFailed
                ? (state->fullscreenStatus.empty() ? L"Не удалось загрузить изображение" : state->fullscreenStatus)
                : (state->fullscreenStatus.empty() ? L"Загрузка..." : state->fullscreenStatus);
            DrawString(rt, msg, state->bodyFormat,
                D2D1::RectF(viewBox.left, (viewBox.top + viewBox.bottom) * 0.5f - 14.0f, viewBox.right, (viewBox.top + viewBox.bottom) * 0.5f + 24.0f),
                state->mutedTextBrush);
        }

        rt->FillRectangle(D2D1::RectF(0.0f, h - bottomBarH, w, h), state->panelBrush);
        rt->DrawLine(D2D1::Point2F(0.0f, h - bottomBarH), D2D1::Point2F(w, h - bottomBarH), state->borderBrush, 1.0f);

        if (playerMode) {
            const FullscreenPlayerRects pr = GetFullscreenPlayerRects(w, h);
            const bool playing = state->playerActive && state->player.IsPlaying();
            const double dur = state->playerActive ? state->player.DurationMs() : 0.0;
            const double pos = state->playerActive ? state->player.PositionMs() : 0.0;

            rt->FillRectangle(pr.playBtn, state->cardBrush);
            rt->DrawRectangle(pr.playBtn, state->borderBrush, 1.0f);
            DrawString(rt, playing ? L"⏸ Пауза" : L"▶ Play", state->smallFormat,
                D2D1::RectF(pr.playBtn.left + 10.0f, pr.playBtn.top + 6.0f, pr.playBtn.right - 4.0f, pr.playBtn.bottom), state->textBrush);

            rt->FillRectangle(pr.loopBtn, state->playerLoop ? state->accentBrush : state->cardBrush);
            rt->DrawRectangle(pr.loopBtn, state->playerLoop ? state->accentBrush : state->borderBrush, 1.0f);
            DrawString(rt, L"↻ Цикл", state->smallFormat,
                D2D1::RectF(pr.loopBtn.left + 10.0f, pr.loopBtn.top + 6.0f, pr.loopBtn.right - 4.0f, pr.loopBtn.bottom), state->textBrush);

            rt->FillRectangle(pr.muteBtn, state->playerMuted ? state->accentBrush : state->cardBrush);
            rt->DrawRectangle(pr.muteBtn, state->playerMuted ? state->accentBrush : state->borderBrush, 1.0f);
            DrawString(rt, state->playerMuted ? L"🔇 Mute" : L"🔊 Звук", state->smallFormat,
                D2D1::RectF(pr.muteBtn.left + 8.0f, pr.muteBtn.top + 6.0f, pr.muteBtn.right - 4.0f, pr.muteBtn.bottom), state->textBrush);

            rt->FillRectangle(D2D1::RectF(pr.volumeSlider.left, pr.volumeSlider.top, pr.volumeSlider.right, pr.volumeSlider.bottom), state->borderBrush);
            const float volFrac = std::clamp(state->playerVolume, 0.0f, 1.0f);
            const float volX = pr.volumeSlider.left + (pr.volumeSlider.right - pr.volumeSlider.left) * volFrac;
            rt->FillRectangle(D2D1::RectF(pr.volumeSlider.left, pr.volumeSlider.top, volX, pr.volumeSlider.bottom), state->accentBrush);
            rt->FillRectangle(D2D1::RectF(volX - 4.0f, pr.volumeSlider.top - 4.0f, volX + 4.0f, pr.volumeSlider.bottom + 4.0f), state->textBrush);

            rt->FillRectangle(D2D1::RectF(pr.timeline.left, pr.timeline.top, pr.timeline.right, pr.timeline.bottom), state->borderBrush);
            const float frac = (dur > 0.0) ? static_cast<float>(std::clamp(pos / dur, 0.0, 1.0)) : 0.0f;
            const float tlX = pr.timeline.left + (pr.timeline.right - pr.timeline.left) * frac;
            rt->FillRectangle(D2D1::RectF(pr.timeline.left, pr.timeline.top, tlX, pr.timeline.bottom), state->accentBrush);
            rt->FillRectangle(D2D1::RectF(tlX - 5.0f, pr.timeline.top - 5.0f, tlX + 5.0f, pr.timeline.bottom + 5.0f), state->textBrush);

            const std::wstring timeStr = FormatTimeMs(pos) + L" / " + FormatTimeMs(dur);
            DrawString(rt, timeStr, state->smallFormat, pr.timeText, state->textBrush);

            DrawString(rt, L"Space/K — пауза, J/L — перемотка, M — звук, ←/→ — посты, ESC — закрыть",
                state->smallFormat,
                D2D1::RectF(pr.bar.left + 18.0f, pr.bar.top + 42.0f, pr.bar.right - 18.0f, pr.bar.bottom - 2.0f),
                state->mutedTextBrush);
        }
        else {
            std::wstring urlText;
            if (state->fullscreenCardIndex < state->items.size()) {
                urlText = !state->items[state->fullscreenCardIndex].fullUrl.empty()
                    ? state->items[state->fullscreenCardIndex].fullUrl
                    : state->items[state->fullscreenCardIndex].previewUrl;
            }
            DrawString(rt, urlText.empty() ? L"← / → — соседний пост, ESC — вернуться к списку" : urlText, state->smallFormat,
                D2D1::RectF(18.0f, h - bottomBarH + 9.0f, w - 18.0f, h - 5.0f), state->mutedTextBrush);
        }

        if (!state->osdText.empty() && GetTickCount64() < state->osdUntilTick) {
            const float osdW = 260.0f;
            const float osdH = 44.0f;
            const D2D1_RECT_F osdRect = D2D1::RectF((w - osdW) * 0.5f, topBarH + 18.0f, (w + osdW) * 0.5f, topBarH + 18.0f + osdH);
            rt->FillRectangle(osdRect, state->cardBrush);
            rt->DrawRectangle(osdRect, state->accentBrush, 1.5f);
            DrawString(rt, state->osdText, state->bodyFormat,
                D2D1::RectF(osdRect.left + 14.0f, osdRect.top + 10.0f, osdRect.right - 10.0f, osdRect.bottom - 4.0f), state->textBrush);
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

        auto* rt = state->renderTarget;
        const ThemePalette& pal = GetThemePalette(state->themeKey);
        rt->BeginDraw();
        rt->Clear(pal.bg);

        const float headerH = 84.0f;
        rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, headerH), state->panelBrush);
        rt->DrawLine(D2D1::Point2F(0.0f, headerH), D2D1::Point2F(w, headerH), state->borderBrush, 1.0f);

        const TopBarLayout bars = GetTopBarLayout(w);
        DrawString(rt, L"RORNO v2.4 PC", state->titleFormat, bars.titleRect, state->textBrush);
        if (bars.navVisible) {
            DrawNavTile(rt, state, bars.navSearch, L"\u2315", L"\u041f\u043e\u0438\u0441\u043a", state->viewMode == MODE_SEARCH && state->activeField == FIELD_QUERY, state->hoveredNav == 0);
            DrawNavTile(rt, state, bars.navFeed, L"\u2630", L"\u041b\u0435\u043d\u0442\u0430", state->viewMode == MODE_FAVORITES, state->hoveredNav == 1);
            DrawNavTile(rt, state, bars.navProfiles, L"\u25c9", L"\u041f\u0440\u043e\u0444\u0438\u043b\u0438", false, state->hoveredNav == 2);
            DrawNavTile(rt, state, bars.navSettings, L"\u2699", L"\u041d\u0430\u0441\u0442\u0440\u043e\u0439\u043a\u0438", false, state->hoveredNav == 3);
        }
        const std::wstring activeName = (!state->profiles.empty() && state->activeProfileIndex < state->profiles.size())
            ? state->profiles[state->activeProfileIndex].name
            : L"Профиль";
        DrawChipButton(rt, state, bars.profileBtn, L"Профиль: " + activeName, true);
        DrawChipButton(rt, state, bars.favoritesBtn, state->viewMode == MODE_FAVORITES ? L"Поиск постов" : L"★ Избранное", state->viewMode == MODE_FAVORITES);

        DrawInputBox(rt, state, FIELD_QUERY, bars.queryBox, state->searchQuery, L"Тег (cat)...");
        DrawInputBox(rt, state, FIELD_BLACKLIST, bars.blacklistBox, state->blacklistRaw, L"Чёрный список тегов...");

        std::wstring sortLabel = L"Сорт: TOP";
        if (state->sortMode == "best") sortLabel = L"Сорт: BEST";
        else if (state->sortMode == "viewed") sortLabel = L"Сорт: VIEWED";
        else if (state->sortMode == "newest") sortLabel = L"Сорт: NEWEST";
        DrawChipButton(rt, state, bars.sortChip, sortLabel, false);

        DrawChipButton(rt, state, bars.photoChip, L"Фото", state->allowPhoto);
        DrawChipButton(rt, state, bars.gifChip, L"GIF", state->allowGif);
        DrawChipButton(rt, state, bars.videoChip, L"Видео", state->allowVideo);
        DrawChipButton(rt, state, bars.audioChip, L"Аудио", state->allowAudio);

        const float bottomBarH = 34.0f;
        const float marginX = 20.0f;
        const float gap = 14.0f;
        const int cols = std::max(1, static_cast<int>((w - marginX * 2.0f + gap) / 280.0f));
        const float cardW = (w - marginX * 2.0f - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float cardH = 240.0f;
        const float thumbH = 156.0f;

        // Быстрые чипы тегов / история запросов под шапкой.
        state->tagChips.clear();
        {
            std::vector<std::wstring> tags;
            auto addTag = [&](const std::wstring& t) {
                if (t.empty()) return;
                for (const auto& e : tags) if (e == t) return;
                tags.push_back(t);
            };
            for (const auto& h : state->config.searchHistory) addTag(Utf8ToWide(h));
            addTag(L"cat"); addTag(L"anime"); addTag(L"landscape"); addTag(L"portrait"); addTag(L"wallpaper");
            float cx = marginX;
            const float chipY = headerH + 8.0f;
            const float chipH = 24.0f;
            for (const auto& t : tags) {
                if (tags.size() > 12) break;
                const float cw = std::clamp(static_cast<float>(t.size()) * 8.0f + 22.0f, 46.0f, 150.0f);
                if (cx + cw > w - marginX) break;
                TagChip chip;
                chip.rect = D2D1::RectF(cx, chipY, cx + cw, chipY + chipH);
                chip.text = t;
                state->tagChips.push_back(chip);
                cx += cw + 6.0f;
            }
        }
        const float chipsRowH = state->tagChips.empty() ? 0.0f : 32.0f;
        const float contentTop = headerH + 12.0f + chipsRowH - state->scrollY;
        const float contentBottom = h - bottomBarH - 8.0f;

        rt->PushAxisAlignedClip(D2D1::RectF(0.0f, headerH + 1.0f, w, h - bottomBarH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        for (size_t ci = 0; ci < state->tagChips.size(); ++ci) {
            const auto& chip = state->tagChips[ci];
            const bool active = (state->searchQuery == chip.text);
            const bool hov = (state->hoveredChip == static_cast<int>(ci));
            const D2D1_COLOR_F fill = active ? pal.accent
                : (hov ? D2D1::ColorF(pal.accent.r, pal.accent.g, pal.accent.b, 0.28f)
                       : D2D1::ColorF(pal.card.r, pal.card.g, pal.card.b, 0.75f));
            ID2D1SolidColorBrush* cb = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(fill, &cb)) && cb) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(chip.rect, 12.0f, 12.0f), cb);
                cb->Release();
            }
            rt->DrawRoundedRectangle(D2D1::RoundedRect(chip.rect, 12.0f, 12.0f), active ? state->accentBrush : state->borderBrush, 1.0f);
            DrawString(rt, chip.text, state->smallFormat,
                D2D1::RectF(chip.rect.left + 10.0f, chip.rect.top + 3.0f, chip.rect.right - 6.0f, chip.rect.bottom - 1.0f), state->textBrush);
        }

        if (state->items.empty()) {
            const std::wstring emptyMsg = state->isSearching
                ? L"Загрузка постов..."
                : (state->viewMode == MODE_FAVORITES
                    ? L"В избранном пока пусто или посты отфильтрованы."
                    : L"Посты не найдены или отфильтрованы. Проверьте статус внизу или нажмите Обновить (F5).");
            DrawString(rt, emptyMsg, state->bodyFormat, D2D1::RectF(marginX, headerH + 24.0f, w - marginX, headerH + 70.0f), state->mutedTextBrush);
        }

        const int currentGen = state->generationId;
        state->visibleCardCount = 0;
        for (size_t i = 0; i < state->items.size(); ++i) {
            state->items[i].lastCardRect = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
            state->items[i].favBtnRect = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
            state->items[i].badgeRect = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);

            const int row = static_cast<int>(i) / cols;
            const int col = static_cast<int>(i) % cols;
            const float x = marginX + static_cast<float>(col) * (cardW + gap);
            const float y = contentTop + static_cast<float>(row) * (cardH + gap);

            if (y + cardH < headerH - 220.0f || y > contentBottom + 220.0f) {
                continue;
            }
            ++state->visibleCardCount;

            RequestPreviewForCard(hwnd, state, i, currentGen);

            const D2D1_RECT_F cardRect = D2D1::RectF(x, y, x + cardW, y + cardH);
            state->items[i].lastCardRect = cardRect;
            const float hov = std::clamp(state->items[i].hoverAnim, 0.0f, 1.0f);
            const D2D1_COLOR_F cardFill = D2D1::ColorF(
                pal.card.r + (pal.accent.r - pal.card.r) * hov * 0.10f,
                pal.card.g + (pal.accent.g - pal.card.g) * hov * 0.10f,
                pal.card.b + (pal.accent.b - pal.card.b) * hov * 0.10f, 1.0f);
            ID2D1SolidColorBrush* cardB = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(cardFill, &cardB)) && cardB) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(cardRect, 10.0f, 10.0f), cardB);
                cardB->Release();
            }
            rt->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, 10.0f, 10.0f),
                hov > 0.05f ? state->accentBrush : state->borderBrush, hov > 0.05f ? 1.5f : 1.0f);

            const D2D1_RECT_F thumbRect = D2D1::RectF(x + 10.0f, y + 10.0f, x + cardW - 10.0f, y + 10.0f + thumbH);
            rt->FillRectangle(thumbRect, state->thumbBgBrush);

            if (state->items[i].d2dBitmap) {
                const float fade = std::clamp(state->items[i].previewFade, 0.0f, 1.0f);
                if (fade < 0.999f) {
                    ID2D1SolidColorBrush* fb = nullptr;
                    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, fade), &fb)) && fb) {
                        rt->PushAxisAlignedClip(thumbRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                        DrawFittedBitmap(rt, state->items[i].d2dBitmap, thumbRect);
                        rt->PopAxisAlignedClip();
                        fb->Release();
                    }
                    else {
                        DrawFittedBitmap(rt, state->items[i].d2dBitmap, thumbRect);
                    }
                }
                else {
                    DrawFittedBitmap(rt, state->items[i].d2dBitmap, thumbRect);
                }
            }
            else {
                const std::wstring ph = state->items[i].previewFailed
                    ? (state->items[i].post.isVideo ? L"Видео (откройте для деталей)" : L"Нет превью")
                    : (state->items[i].previewUrl.empty() ? L"Без URL превью" : L"Загрузка превью...");
                DrawString(rt, ph, state->smallFormat,
                    D2D1::RectF(thumbRect.left + 8.0f, thumbRect.top + (thumbH * 0.4f), thumbRect.right - 8.0f, thumbRect.bottom - 8.0f),
                    state->mutedTextBrush);
            }

            // Бейдж типа медиа (IMG / GIF / VID / AUD) поверх превью.
            const auto& post = state->items[i].post;
            const wchar_t* badge = L"IMG";
            if (post.isVideo || post.kind() == rorno::native::MediaKind::Video) badge = L"VID";
            else if (post.isGif || post.kind() == rorno::native::MediaKind::Gif) badge = L"GIF";
            else if (post.isAudio || post.kind() == rorno::native::MediaKind::Audio) badge = L"AUD";
            const D2D1_RECT_F badgeRect = D2D1::RectF(thumbRect.left + 8.0f, thumbRect.top + 8.0f, thumbRect.left + 48.0f, thumbRect.top + 28.0f);
            state->items[i].badgeRect = badgeRect;
            ID2D1SolidColorBrush* bb = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f), &bb)) && bb) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(badgeRect, 6.0f, 6.0f), bb);
                bb->Release();
            }
            DrawString(rt, badge, state->smallFormat,
                D2D1::RectF(badgeRect.left + 8.0f, badgeRect.top + 3.0f, badgeRect.right - 2.0f, badgeRect.bottom - 1.0f), state->textBrush);

            // Плавающая кнопка ★ избранного на карточке при наведении.
            if (hov > 0.05f) {
                const D2D1_RECT_F favRect = D2D1::RectF(thumbRect.right - 38.0f, thumbRect.top + 8.0f, thumbRect.right - 8.0f, thumbRect.top + 38.0f);
                state->items[i].favBtnRect = favRect;
                const bool isFav = state->core.isFavorite(post.id);
                ID2D1SolidColorBrush* fb = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(isFav ? pal.accent : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f), &fb)) && fb) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(favRect, 8.0f, 8.0f), fb);
                    fb->Release();
                }
                DrawString(rt, isFav ? L"\u2605" : L"\u2606", state->bodyFormat,
                    D2D1::RectF(favRect.left + 8.0f, favRect.top + 4.0f, favRect.right - 2.0f, favRect.bottom - 2.0f), state->textBrush);
            }

            const float textTop = thumbRect.bottom + 8.0f;
            DrawString(rt, state->items[i].title, state->bodyFormat, D2D1::RectF(x + 12.0f, textTop, x + cardW - 12.0f, textTop + 26.0f), state->textBrush);
            DrawString(rt, state->items[i].subtitle, state->smallFormat, D2D1::RectF(x + 12.0f, textTop + 28.0f, x + cardW - 12.0f, y + cardH - 8.0f), state->mutedTextBrush);
        }

        rt->PopAxisAlignedClip();

        rt->FillRectangle(D2D1::RectF(0.0f, h - bottomBarH, w, h), state->panelBrush);
        rt->DrawLine(D2D1::Point2F(0.0f, h - bottomBarH), D2D1::Point2F(w, h - bottomBarH), state->borderBrush, 1.0f);
        DrawString(rt, state->statusText, state->smallFormat, D2D1::RectF(16.0f, h - bottomBarH + 8.0f, w - 260.0f, h - 4.0f), state->mutedTextBrush);
        {
            wchar_t info[96]{};
            swprintf(info, 96, L"\u0412\u0438\u0434\u0438\u043c\u043e: %d | %.0f FPS", state->visibleCardCount, state->fpsValue);
            DrawString(rt, info, state->smallFormat, D2D1::RectF(w - 250.0f, h - bottomBarH + 8.0f, w - 16.0f, h - 4.0f), state->mutedTextBrush);
        }

        if (state->fullscreenOpen) {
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

    void CycleSortMode(HWND hwnd, WindowAppState* state) {
        if (!state) return;
        if (state->sortMode == "top") state->sortMode = "best";
        else if (state->sortMode == "best") state->sortMode = "viewed";
        else if (state->sortMode == "viewed") state->sortMode = "newest";
        else state->sortMode = "top";
        PersistConfigNow(hwnd, state, false);
        ApplyFilterSortAndRebuildCards(hwnd, state);
    }

    LRESULT CALLBACK RornoWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* state = reinterpret_cast<WindowAppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            auto* created = static_cast<WindowAppState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
            created->mainHwnd = hwnd;

            HINSTANCE hInst = cs->hInstance;

            // Иконка окна: из ресурса .rc, иначе из assets/rorno.ico, иначе из assets/rorno.png.
            HICON bigIcon = LoadAppIcon(hInst, GetSystemMetrics(SM_CXICON));
            HICON smallIcon = LoadAppIcon(hInst, GetSystemMetrics(SM_CXSMICON));
            if (bigIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
            if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
            created->prevBtnHwnd = CreateWindowExW(
                0, L"BUTTON", L"Назад",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                0, 0, 68, 26,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PREV_PAGE_BTN)), hInst, nullptr);
            created->nextBtnHwnd = CreateWindowExW(
                0, L"BUTTON", L"Далее",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                0, 0, 68, 26,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_NEXT_PAGE_BTN)), hInst, nullptr);
            created->refreshBtnHwnd = CreateWindowExW(
                0, L"BUTTON", L"Обновить",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                0, 0, 114, 26,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REFRESH_BTN)), hInst, nullptr);

            LayoutChildControls(hwnd, created);
            SetTimer(hwnd, 1, 33, nullptr);
            return 0;
        }
        case WM_TIMER: {
            if (!state) return 0;
            if (wParam == 1) {
                const unsigned long long nowTick = GetTickCount64();
                if (state->lastFrameTick != 0) {
                    const double dt = static_cast<double>(nowTick - state->lastFrameTick) / 1000.0;
                    if (dt > 0.0) state->fpsValue = state->fpsValue * 0.9 + (1.0 / dt) * 0.1;
                }
                state->lastFrameTick = nowTick;

                bool needAnim = false;
                // Плавная прокрутка (экспоненциальное затухание).
                const float diff = state->targetScrollY - state->scrollY;
                if (std::fabs(diff) > 0.5f) {
                    state->scrollY += diff * 0.22f;
                    needAnim = true;
                }
                else if (state->scrollY != state->targetScrollY) {
                    state->scrollY = state->targetScrollY;
                    needAnim = true;
                }
                // Анимация модального окна и полноэкранного оверлея.
                const float modalTarget = state->settingsOpen ? 1.0f : 0.0f;
                if (std::fabs(state->modalAnim - modalTarget) > 0.01f) {
                    state->modalAnim += (modalTarget - state->modalAnim) * 0.25f;
                    needAnim = true;
                }
                const float fsTarget = state->fullscreenOpen ? 1.0f : 0.0f;
                if (std::fabs(state->fullscreenAnim - fsTarget) > 0.01f) {
                    state->fullscreenAnim += (fsTarget - state->fullscreenAnim) * 0.25f;
                    needAnim = true;
                }
                // Плавное появление превью и полноэкранного кадра.
                for (auto& card : state->items) {
                    if (card.d2dBitmap && card.previewFade < 1.0f) {
                        card.previewFade = std::min(1.0f, card.previewFade + 0.12f);
                        needAnim = true;
                    }
                    const float hovTarget = (static_cast<int>(card.index) == state->hoveredCard) ? 1.0f : 0.0f;
                    if (std::fabs(card.hoverAnim - hovTarget) > 0.01f) {
                        card.hoverAnim += (hovTarget - card.hoverAnim) * 0.3f;
                        needAnim = true;
                    }
                }
                if (state->fullscreenBitmap && state->fullscreenFade < 1.0f) {
                    state->fullscreenFade = std::min(1.0f, state->fullscreenFade + 0.1f);
                    needAnim = true;
                }
                if (state->playerBitmap && state->playerFade < 1.0f) {
                    state->playerFade = std::min(1.0f, state->playerFade + 0.15f);
                    needAnim = true;
                }
                if (needAnim) InvalidateRect(hwnd, nullptr, FALSE);

                if (state->fullscreenOpen && state->playerActive) {
                    std::vector<BYTE> frame;
                    UINT fw = 0, fh = 0;
                    unsigned long long serial = 0;
                    if (state->player.TakeFrame(frame, fw, fh, serial) && fw > 0 && fh > 0 && !frame.empty()) {
                        if (SUCCEEDED(EnsureDeviceResources(hwnd, state)) && state->renderTarget) {
                            D2D1_BITMAP_PROPERTIES props{};
                            props.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                            props.dpiX = 96.0f;
                            props.dpiY = 96.0f;
                            ID2D1Bitmap* bmp = nullptr;
                            if (SUCCEEDED(state->renderTarget->CreateBitmap(D2D1::SizeU(fw, fh), frame.data(), fw * 4, &props, &bmp))) {
                                ClearPlayerBitmap(state);
                                state->playerBitmap = bmp;
                                state->playerFade = 0.0f;
                                state->playerFrameSerial = serial;
                            }
                        }
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                else if (state->fullscreenOpen && !state->osdText.empty() && GetTickCount64() >= state->osdUntilTick) {
                    state->osdText.clear();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_APP_PLAYER_READY: {
            if (!state) return 0;
            PlayerResultPayload* p = nullptr;
            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                p = state->pendingPlayer;
                state->pendingPlayer = nullptr;
            }
            if (!p) return 0;
            if (p->generation == state->fullscreenGeneration && state->fullscreenOpen) {
                state->playerLoading = false;
                if (p->ok) {
                    std::wstring err;
                    if (state->player.Open(p->localPath, err)) {
                        state->playerActive = true;
                        state->playerFailed = false;
                        state->playerLocalPath = p->localPath;
                        state->player.SetVolume(state->playerVolume);
                        state->player.SetMuted(state->playerMuted);
                        state->player.SetLoop(state->playerLoop);
                        state->playerStatus = state->playerIsAudio ? L"Воспроизведение аудио" : L"Воспроизведение видео";
                    }
                    else {
                        state->playerActive = false;
                        state->playerFailed = true;
                        state->playerStatus = L"Ошибка плеера: " + err;
                    }
                }
                else {
                    state->playerActive = false;
                    state->playerFailed = true;
                    state->playerStatus = p->error.empty() ? L"Не удалось загрузить медиафайл" : p->error;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            delete p;
            return 0;
        }
        case WM_COMMAND: {
            if (!state || state->fullscreenOpen || state->settingsOpen) break;
            const int ctrlId = LOWORD(wParam);
            if (ctrlId == IDC_REFRESH_BTN) {
                SetFocus(hwnd);
                if (state->viewMode == MODE_FAVORITES) ApplyFilterSortAndRebuildCards(hwnd, state);
                else StartAsyncSearch(hwnd, state, state->currentPage);
                return 0;
            }
            if (ctrlId == IDC_PREV_PAGE_BTN) {
                SetFocus(hwnd);
                if (state->viewMode == MODE_SEARCH) StartAsyncSearch(hwnd, state, std::max(0, state->currentPage - 1));
                return 0;
            }
            if (ctrlId == IDC_NEXT_PAGE_BTN) {
                SetFocus(hwnd);
                if (state->viewMode == MODE_SEARCH) StartAsyncSearch(hwnd, state, state->currentPage + 1);
                return 0;
            }
            break;
        }
        case WM_APP_SEARCH_DONE: {
            if (!state) return 0;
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

            if (payload) {
                state->currentPage = payload->page;
                if (!payload->ok) {
                    state->statusText = L"Ошибка [" + payload->query + L", стр. " + std::to_wstring(payload->page) + L"]: " + payload->errorText;
                }
                else {
                    state->lastSearchRawPosts = std::move(payload->rawPosts);
                    ApplyFilterSortAndRebuildCards(hwnd, state);
                }
                delete payload;
            }

            LayoutChildControls(hwnd, state);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_APP_PREVIEW_READY: {
            if (!state) return 0;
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
                            if (p->ok && p->decoded.width > 0 && p->decoded.height > 0 && !p->decoded.bgraPremultiplied.empty()) {
                                D2D1_BITMAP_PROPERTIES props{};
                                props.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                                props.dpiX = 96.0f;
                                props.dpiY = 96.0f;

                                ID2D1Bitmap* bmp = nullptr;
                                const UINT pitch = p->decoded.width * 4;
                                if (SUCCEEDED(state->renderTarget->CreateBitmap(
                                    D2D1::SizeU(p->decoded.width, p->decoded.height),
                                    p->decoded.bgraPremultiplied.data(),
                                    pitch,
                                    &props,
                                    &bmp))) {
                                    if (card.d2dBitmap) card.d2dBitmap->Release();
                                    card.d2dBitmap = bmp;
                                    card.previewFailed = false;
                                    card.previewFade = 0.0f;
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
            return 0;
        }
        case WM_APP_FULLSCREEN_READY: {
            if (!state) return 0;
            FullscreenResultPayload* p = nullptr;
            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                p = state->pendingFullscreen;
                state->pendingFullscreen = nullptr;
            }
            if (!p) return 0;

            if (p->generation == state->fullscreenGeneration && state->fullscreenOpen) {
                state->fullscreenLoading = false;
                if (p->ok && p->decoded.width > 0 && p->decoded.height > 0 && !p->decoded.bgraPremultiplied.empty() &&
                    SUCCEEDED(EnsureDeviceResources(hwnd, state)) && state->renderTarget) {
                    D2D1_BITMAP_PROPERTIES props{};
                    props.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                    props.dpiX = 96.0f;
                    props.dpiY = 96.0f;

                    ID2D1Bitmap* bmp = nullptr;
                    const UINT pitch = p->decoded.width * 4;
                    if (SUCCEEDED(state->renderTarget->CreateBitmap(
                        D2D1::SizeU(p->decoded.width, p->decoded.height),
                        p->decoded.bgraPremultiplied.data(),
                        pitch,
                        &props,
                        &bmp))) {
                        ClearFullscreenBitmap(state);
                        state->fullscreenBitmap = bmp;
                        state->fullscreenFade = 0.0f;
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
            return 0;
        }
        case WM_APP_SAVE_DONE: {
            if (!state) return 0;
            SaveResultPayload* p = nullptr;
            {
                std::lock_guard<std::mutex> lock(state->pendingMutex);
                p = state->pendingSave;
                state->pendingSave = nullptr;
            }
            if (p) {
                state->statusText = p->message;
                delete p;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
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
            SetFocus(hwnd);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
            const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
            const float px = static_cast<float>(LOWORD(lParam));
            const float py = static_cast<float>(HIWORD(lParam));

            if (state->settingsOpen) {
                const SettingsModalRects r = GetSettingsModalRects(w, h);
                if (PointInRect(px, py, r.saveBtn)) {
                    CloseSettingsModal(hwnd, state, true);
                    LayoutChildControls(hwnd, state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(px, py, r.cancelBtn) || !PointInRect(px, py, r.modalBox)) {
                    CloseSettingsModal(hwnd, state, false);
                    LayoutChildControls(hwnd, state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(px, py, r.openFolderBtn)) {
                    OpenProfileFolder(hwnd, state);
                    return 0;
                }
                if (PointInRect(px, py, r.cycleProfileBtn)) {
                    if (!state->profiles.empty()) {
                        state->profiles[state->activeProfileIndex].name = state->draftProfileName.empty() ? L"Локальный профиль" : state->draftProfileName;
                        state->profiles[state->activeProfileIndex].apiKey = state->draftApiKey;
                        state->profiles[state->activeProfileIndex].userId = state->draftUserId;
                        state->profiles[state->activeProfileIndex].defaultQuery = state->draftQuery.empty() ? L"cat" : state->draftQuery;
                        state->profiles[state->activeProfileIndex].blacklist = state->draftBlacklist;

                        const size_t nextIdx = (state->activeProfileIndex + 1) % state->profiles.size();
                        LoadDraftFromProfile(state, nextIdx);
                        SaveLocalProfilesToDisk(state->core, state->config, state->profiles, state->activeProfileIndex);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
                if (PointInRect(px, py, r.newProfileBtn)) {
                    LocalProfile np;
                    np.name = L"Профиль " + std::to_wstring(state->profiles.size() + 1);
                    np.defaultQuery = state->draftQuery.empty() ? L"cat" : state->draftQuery;
                    state->profiles.push_back(std::move(np));
                    LoadDraftFromProfile(state, state->profiles.size() - 1);
                    SaveLocalProfilesToDisk(state->core, state->config, state->profiles, state->activeProfileIndex);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(px, py, r.deleteProfileBtn)) {
                    if (state->profiles.size() > 1) {
                        state->profiles.erase(state->profiles.begin() + static_cast<std::ptrdiff_t>(state->activeProfileIndex));
                        if (state->activeProfileIndex >= state->profiles.size()) {
                            state->activeProfileIndex = state->profiles.size() - 1;
                        }
                        LoadDraftFromProfile(state, state->activeProfileIndex);
                        SaveLocalProfilesToDisk(state->core, state->config, state->profiles, state->activeProfileIndex);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
                if (PointInRect(px, py, r.maskApiKeyBtn)) {
                    state->maskApiKey = !state->maskApiKey;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(px, py, r.pasteApiKeyBtn)) {
                    SetActiveField(state, FIELD_SET_API_KEY);
                    const std::wstring cleaned = ReadClipboardText(hwnd, false);
                    if (!cleaned.empty()) {
                        InsertTextAtCaret(state, state->draftApiKey, cleaned);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
                if (PointInRect(px, py, r.pasteUserIdBtn)) {
                    SetActiveField(state, FIELD_SET_USER_ID);
                    const std::wstring cleaned = ReadClipboardText(hwnd, false);
                    if (!cleaned.empty()) {
                        InsertTextAtCaret(state, state->draftUserId, cleaned);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
                if (PointInRect(px, py, r.clearProfileBtn)) {
                    state->draftApiKey.clear();
                    state->draftUserId.clear();
                    state->draftAuthCleared = true;
                    ResetCaretToEnd(state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(px, py, r.maximizedBox)) {
                    state->draftMaximized = !state->draftMaximized;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                for (int ti = 0; ti < kThemeCount; ++ti) {
                    if (PointInRect(px, py, r.themeBtns[ti])) {
                        state->draftTheme = kThemes[ti].key;
                        state->themeKey = WideToUtf8(kThemes[ti].key);
                        state->config.theme = state->themeKey;
                        RebuildBrushesForTheme(state);
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                }
                if (PointInRect(px, py, r.profileNameBox)) SetActiveField(state, FIELD_SET_PROFILE_NAME);
                else if (PointInRect(px, py, r.apiKeyBox)) SetActiveField(state, FIELD_SET_API_KEY);
                else if (PointInRect(px, py, r.userIdBox)) SetActiveField(state, FIELD_SET_USER_ID);
                else if (PointInRect(px, py, r.queryBox)) SetActiveField(state, FIELD_SET_QUERY);
                else if (PointInRect(px, py, r.blacklistBox)) SetActiveField(state, FIELD_SET_BLACKLIST);
                else if (PointInRect(px, py, r.timeoutBox)) SetActiveField(state, FIELD_SET_TIMEOUT);
                else if (PointInRect(px, py, r.limitBox)) SetActiveField(state, FIELD_SET_LIMIT);
                else if (PointInRect(px, py, r.widthBox)) SetActiveField(state, FIELD_SET_WIDTH);
                else if (PointInRect(px, py, r.heightBox)) SetActiveField(state, FIELD_SET_HEIGHT);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            if (state->fullscreenOpen) {
                const FullscreenBarRects btns = GetFullscreenBarRects(w);
                if (state->playerActive || state->playerLoading || state->playerFailed) {
                    const FullscreenPlayerRects pr = GetFullscreenPlayerRects(w, h);
                    if (PointInRect(px, py, pr.playBtn)) {
                        if (state->playerActive) {
                            state->player.TogglePlay();
                            ShowOsd(state, state->player.IsPlaying() ? L"▶ Воспроизведение" : L"⏸ Пауза");
                        }
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (PointInRect(px, py, pr.loopBtn)) {
                        state->playerLoop = !state->playerLoop;
                        state->player.SetLoop(state->playerLoop);
                        ShowOsd(state, state->playerLoop ? L"↻ Цикл включён" : L"↻ Цикл выключен");
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (PointInRect(px, py, pr.muteBtn)) {
                        state->playerMuted = !state->playerMuted;
                        state->player.SetMuted(state->playerMuted);
                        ShowOsd(state, state->playerMuted ? L"🔇 Звук выключен" : L"🔊 Звук включён");
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (PointInRect(px, py, pr.volumeSlider)) {
                        state->playerDraggingVolume = true;
                        SetCapture(hwnd);
                        const float frac = std::clamp((px - pr.volumeSlider.left) / std::max(1.0f, pr.volumeSlider.right - pr.volumeSlider.left), 0.0f, 1.0f);
                        state->playerVolume = frac;
                        state->player.SetVolume(frac);
                        ShowOsd(state, L"🔊 Громкость: " + std::to_wstring(static_cast<int>(frac * 100.0f + 0.5f)) + L"%");
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (PointInRect(px, py, pr.timeline)) {
                        state->playerDraggingTimeline = true;
                        SetCapture(hwnd);
                        const double dur = state->player.DurationMs();
                        const float frac = std::clamp((px - pr.timeline.left) / std::max(1.0f, pr.timeline.right - pr.timeline.left), 0.0f, 1.0f);
                        if (dur > 0.0) {
                            state->player.Seek(dur * frac);
                            ShowOsd(state, L"⏩ " + FormatTimeMs(dur * frac));
                        }
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                }
                if (PointInRect(px, py, btns.prevBtn)) {
                    StepFullscreenCard(hwnd, state, -1);
                    return 0;
                }
                if (PointInRect(px, py, btns.nextBtn)) {
                    StepFullscreenCard(hwnd, state, 1);
                    return 0;
                }
                if (PointInRect(px, py, btns.favBtn) && state->fullscreenCardIndex < state->items.size()) {
                    const auto& curPost = state->items[state->fullscreenCardIndex].post;
                    std::string err;
                    state->core.toggleFavoritePost(curPost, err);
                    state->statusText = err.empty()
                        ? (state->core.isFavorite(curPost.id) ? L"Добавлено в избранное: #" + Utf8ToWide(curPost.id) : L"Удалено из избранного: #" + Utf8ToWide(curPost.id))
                        : Utf8ToWide(err);
                    if (err.empty() && state->fullscreenCardIndex < state->items.size()) {
                        CardItem& card = state->items[state->fullscreenCardIndex];
                        const std::wstring baseTitle = card.post.id.empty() ? L"Post" : (L"Post #" + Utf8ToWide(card.post.id));
                        card.title = (state->core.isFavorite(card.post.id) ? L"★ " : L"") + baseTitle;
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(px, py, btns.saveBtn) && state->fullscreenCardIndex < state->items.size()) {
                    StartSavePostMediaAsync(hwnd, state, state->items[state->fullscreenCardIndex].post);
                    return 0;
                }
                if (PointInRect(px, py, btns.closeBtn)) {
                    CloseFullscreenViewer(hwnd, state);
                    LayoutChildControls(hwnd, state);
                }
                return 0;
            }

            const TopBarLayout bars = GetTopBarLayout(w);
            if (PointInRect(px, py, bars.titleRect)) {
                state->targetScrollY = 0.0f;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (bars.navVisible) {
                if (PointInRect(px, py, bars.navSearch)) {
                    state->viewMode = MODE_SEARCH;
                    SetActiveField(state, FIELD_QUERY);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(px, py, bars.navFeed)) {
                    state->viewMode = (state->viewMode == MODE_FAVORITES) ? MODE_SEARCH : MODE_FAVORITES;
                    ApplyFilterSortAndRebuildCards(hwnd, state);
                    return 0;
                }
                if (PointInRect(px, py, bars.navProfiles)) {
                    OpenSettingsModal(state);
                    LayoutChildControls(hwnd, state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (PointInRect(px, py, bars.navSettings)) {
                    OpenSettingsModal(state);
                    LayoutChildControls(hwnd, state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            for (size_t ci = 0; ci < state->tagChips.size(); ++ci) {
                if (PointInRect(px, py, state->tagChips[ci].rect)) {
                    state->searchQuery = state->tagChips[ci].text;
                    state->viewMode = MODE_SEARCH;
                    SetActiveField(state, FIELD_QUERY);
                    StartAsyncSearch(hwnd, state, 0);
                    return 0;
                }
            }
            if (PointInRect(px, py, bars.profileBtn)) {
                OpenSettingsModal(state);
                LayoutChildControls(hwnd, state);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (PointInRect(px, py, bars.favoritesBtn)) {
                state->viewMode = (state->viewMode == MODE_SEARCH) ? MODE_FAVORITES : MODE_SEARCH;
                ApplyFilterSortAndRebuildCards(hwnd, state);
                return 0;
            }
            if (PointInRect(px, py, bars.queryBox)) {
                SetActiveField(state, FIELD_QUERY);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (PointInRect(px, py, bars.blacklistBox)) {
                SetActiveField(state, FIELD_BLACKLIST);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (PointInRect(px, py, bars.sortChip)) {
                CycleSortMode(hwnd, state);
                return 0;
            }
            if (PointInRect(px, py, bars.photoChip)) {
                state->allowPhoto = !state->allowPhoto;
                PersistConfigNow(hwnd, state, false);
                ApplyFilterSortAndRebuildCards(hwnd, state);
                return 0;
            }
            if (PointInRect(px, py, bars.gifChip)) {
                state->allowGif = !state->allowGif;
                PersistConfigNow(hwnd, state, false);
                ApplyFilterSortAndRebuildCards(hwnd, state);
                return 0;
            }
            if (PointInRect(px, py, bars.videoChip)) {
                state->allowVideo = !state->allowVideo;
                PersistConfigNow(hwnd, state, false);
                ApplyFilterSortAndRebuildCards(hwnd, state);
                return 0;
            }
            if (PointInRect(px, py, bars.audioChip)) {
                state->allowAudio = !state->allowAudio;
                PersistConfigNow(hwnd, state, false);
                ApplyFilterSortAndRebuildCards(hwnd, state);
                return 0;
            }

            state->activeField = FIELD_NONE;

            for (size_t i = 0; i < state->items.size(); ++i) {
                const D2D1_RECT_F& fr = state->items[i].favBtnRect;
                if (fr.right > fr.left && fr.bottom > fr.top && PointInRect(px, py, fr)) {
                    const auto& post = state->items[i].post;
                    std::string err;
                    state->core.toggleFavoritePost(post, err);
                    if (err.empty()) {
                        const std::wstring baseTitle = post.id.empty() ? L"Post" : (L"Post #" + Utf8ToWide(post.id));
                        state->items[i].title = (state->core.isFavorite(post.id) ? L"\u2605 " : L"") + baseTitle;
                        state->statusText = state->core.isFavorite(post.id)
                            ? L"\u0414\u043e\u0431\u0430\u0432\u043b\u0435\u043d\u043e \u0432 \u0438\u0437\u0431\u0440\u0430\u043d\u043d\u043e\u0435: #" + Utf8ToWide(post.id)
                            : L"\u0423\u0434\u0430\u043b\u0435\u043d\u043e \u0438\u0437 \u0438\u0437\u0431\u0440\u0430\u043d\u043d\u043e\u0433\u043e: #" + Utf8ToWide(post.id);
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                const D2D1_RECT_F& r = state->items[i].lastCardRect;
                if (r.right > r.left && r.bottom > r.top && PointInRect(px, py, r)) {
                    OpenFullscreenForCard(hwnd, state, i);
                    LayoutChildControls(hwnd, state);
                    return 0;
                }
            }

            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!state) break;
            if (!state->fullscreenOpen && !state->settingsOpen) {
                if (!state->trackMouse) {
                    TRACKMOUSEEVENT tme{};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = hwnd;
                    TrackMouseEvent(&tme);
                    state->trackMouse = true;
                }
                const float mx = static_cast<float>(static_cast<short>(LOWORD(lParam)));
                const float my = static_cast<float>(static_cast<short>(HIWORD(lParam)));
                RECT rc2{};
                GetClientRect(hwnd, &rc2);
                const float ww = static_cast<float>(std::max<LONG>(1, rc2.right - rc2.left));
                const TopBarLayout bars = GetTopBarLayout(ww);
                int newNav = -1;
                if (bars.navVisible) {
                    if (PointInRect(mx, my, bars.navSearch)) newNav = 0;
                    else if (PointInRect(mx, my, bars.navFeed)) newNav = 1;
                    else if (PointInRect(mx, my, bars.navProfiles)) newNav = 2;
                    else if (PointInRect(mx, my, bars.navSettings)) newNav = 3;
                }
                int newChip = -1;
                for (size_t ci = 0; ci < state->tagChips.size(); ++ci) {
                    if (PointInRect(mx, my, state->tagChips[ci].rect)) { newChip = static_cast<int>(ci); break; }
                }
                int newCard = -1;
                for (size_t i = 0; i < state->items.size(); ++i) {
                    const D2D1_RECT_F& r = state->items[i].lastCardRect;
                    if (r.right > r.left && r.bottom > r.top && PointInRect(mx, my, r)) { newCard = static_cast<int>(i); break; }
                }
                if (newNav != state->hoveredNav || newChip != state->hoveredChip || newCard != state->hoveredCard) {
                    state->hoveredNav = newNav;
                    state->hoveredChip = newChip;
                    state->hoveredCard = newCard;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (!state->fullscreenOpen) break;
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
            const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
            const float px = static_cast<float>(static_cast<short>(LOWORD(lParam)));
            const float py = static_cast<float>(static_cast<short>(HIWORD(lParam)));
            const FullscreenPlayerRects pr = GetFullscreenPlayerRects(w, h);
            if (state->playerDraggingVolume) {
                const float frac = std::clamp((px - pr.volumeSlider.left) / std::max(1.0f, pr.volumeSlider.right - pr.volumeSlider.left), 0.0f, 1.0f);
                state->playerVolume = frac;
                state->player.SetVolume(frac);
                ShowOsd(state, L"🔊 Громкость: " + std::to_wstring(static_cast<int>(frac * 100.0f + 0.5f)) + L"%");
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (state->playerDraggingTimeline) {
                const double dur = state->player.DurationMs();
                const float frac = std::clamp((px - pr.timeline.left) / std::max(1.0f, pr.timeline.right - pr.timeline.left), 0.0f, 1.0f);
                if (dur > 0.0) {
                    state->player.Seek(dur * frac);
                    ShowOsd(state, L"⏩ " + FormatTimeMs(dur * frac));
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        }
        case WM_MOUSELEAVE: {
            if (state) {
                state->trackMouse = false;
                state->hoveredNav = -1;
                state->hoveredChip = -1;
                state->hoveredCard = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (!state) break;
            if (state->playerDraggingVolume || state->playerDraggingTimeline) {
                state->playerDraggingVolume = false;
                state->playerDraggingTimeline = false;
                ReleaseCapture();
                return 0;
            }
            break;
        }
        case WM_CHAR: {
            if (!state || state->fullscreenOpen || state->activeField == FIELD_NONE) break;
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) return 0;
            const wchar_t ch = static_cast<wchar_t>(wParam);
            if (ch == L'\r' || ch == L'\n') {
                if (state->settingsOpen) {
                    CloseSettingsModal(hwnd, state, true);
                    LayoutChildControls(hwnd, state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (state->activeField == FIELD_BLACKLIST) {
                    PersistConfigNow(hwnd, state, false);
                    ApplyFilterSortAndRebuildCards(hwnd, state);
                    return 0;
                }
                StartAsyncSearch(hwnd, state, 0);
                return 0;
            }
            if (ch == L'\b') {
                std::wstring* buf = GetActiveBuffer(state);
                if (buf) {
                    int s = 0, e = 0;
                    GetSelectionRange(state, static_cast<int>(buf->size()), s, e);
                    if (e > s) {
                        DeleteSelection(state, *buf);
                    }
                    else if (state->caretPos > 0) {
                        const int pos = std::clamp(state->caretPos, 0, static_cast<int>(buf->size()));
                        if (pos > 0) {
                            buf->erase(static_cast<size_t>(pos - 1), 1);
                            state->caretPos = pos - 1;
                            state->selAnchor = state->caretPos;
                        }
                    }
                    AfterFieldEdit(hwnd, state);
                }
                return 0;
            }
            if (ch >= 32) {
                if (IsNumericOnlyField(state->activeField) && (ch < L'0' || ch > L'9')) return 0;
                std::wstring* buf = GetActiveBuffer(state);
                if (buf) {
                    InsertTextAtCaret(state, *buf, std::wstring(1, ch));
                    AfterFieldEdit(hwnd, state);
                }
                return 0;
            }
            break;
        }
        case WM_KEYDOWN: {
            if (!state) break;
            if (wParam == VK_F2) {
                if (!state->fullscreenOpen) {
                    if (state->settingsOpen) CloseSettingsModal(hwnd, state, false);
                    else OpenSettingsModal(state);
                    LayoutChildControls(hwnd, state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (state->settingsOpen) {
                    CloseSettingsModal(hwnd, state, false);
                    LayoutChildControls(hwnd, state);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (state->fullscreenOpen) {
                    CloseFullscreenViewer(hwnd, state);
                    LayoutChildControls(hwnd, state);
                    return 0;
                }
                PersistConfigNow(hwnd, state, true);
                DestroyWindow(hwnd);
                return 0;
            }
            if (state->fullscreenOpen) {
                const bool ctrlDownFs = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (state->playerActive) {
                    if (wParam == VK_SPACE || wParam == 'K') {
                        state->player.TogglePlay();
                        ShowOsd(state, state->player.IsPlaying() ? L"▶ Воспроизведение" : L"⏸ Пауза");
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (wParam == 'L' && !ctrlDownFs) {
                        state->playerLoop = !state->playerLoop;
                        state->player.SetLoop(state->playerLoop);
                        ShowOsd(state, state->playerLoop ? L"↻ Цикл включён" : L"↻ Цикл выключен");
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (wParam == 'J' || (ctrlDownFs && wParam == VK_LEFT)) {
                        const double target = std::max(0.0, state->player.PositionMs() - 5000.0);
                        state->player.Seek(target);
                        ShowOsd(state, L"⏪ " + FormatTimeMs(target));
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (wParam == 'L' && ctrlDownFs) {
                        const double dur = state->player.DurationMs();
                        const double target = std::min(dur > 0.0 ? dur : state->player.PositionMs() + 5000.0, state->player.PositionMs() + 5000.0);
                        state->player.Seek(target);
                        ShowOsd(state, L"⏩ " + FormatTimeMs(target));
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (wParam == 'M') {
                        state->playerMuted = !state->playerMuted;
                        state->player.SetMuted(state->playerMuted);
                        ShowOsd(state, state->playerMuted ? L"🔇 Звук выключен" : L"🔊 Звук включён");
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                }
                if (wParam == VK_LEFT) {
                    StepFullscreenCard(hwnd, state, -1);
                    return 0;
                }
                if (wParam == VK_RIGHT) {
                    StepFullscreenCard(hwnd, state, 1);
                    return 0;
                }
                return 0;
            }

            const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;

            if (state->activeField != FIELD_NONE) {
                std::wstring* buf = GetActiveBuffer(state);
                const int len = buf ? static_cast<int>(buf->size()) : 0;
                if (ctrlDown && !altDown && wParam == 'A') {
                    state->selAnchor = 0;
                    state->caretPos = len;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (ctrlDown && !altDown && (wParam == 'V' || wParam == VK_INSERT)) {
                    PasteFromClipboard(hwnd, state);
                    return 0;
                }
                if (shiftDown && !ctrlDown && !altDown && wParam == VK_INSERT) {
                    PasteFromClipboard(hwnd, state);
                    return 0;
                }
                if (ctrlDown && !altDown && wParam == 'C') {
                    CopyActiveFieldToClipboard(hwnd, state);
                    return 0;
                }
                if (ctrlDown && !altDown && wParam == 'X') {
                    CutActiveFieldToClipboard(hwnd, state);
                    return 0;
                }
                if (wParam == VK_LEFT) {
                    if (shiftDown) {
                        state->caretPos = std::max(0, state->caretPos - 1);
                    }
                    else {
                        int s = 0, e = 0;
                        GetSelectionRange(state, len, s, e);
                        state->caretPos = (e > s) ? s : std::max(0, state->caretPos - 1);
                        state->selAnchor = state->caretPos;
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wParam == VK_RIGHT) {
                    if (shiftDown) {
                        state->caretPos = std::min(len, state->caretPos + 1);
                    }
                    else {
                        int s = 0, e = 0;
                        GetSelectionRange(state, len, s, e);
                        state->caretPos = (e > s) ? e : std::min(len, state->caretPos + 1);
                        state->selAnchor = state->caretPos;
                    }
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wParam == VK_HOME) {
                    state->caretPos = 0;
                    if (!shiftDown) state->selAnchor = 0;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wParam == VK_END) {
                    state->caretPos = len;
                    if (!shiftDown) state->selAnchor = len;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (wParam == VK_DELETE) {
                    if (buf) {
                        int s = 0, e = 0;
                        GetSelectionRange(state, len, s, e);
                        if (e > s) {
                            DeleteSelection(state, *buf);
                        }
                        else if (state->caretPos < len) {
                            buf->erase(static_cast<size_t>(state->caretPos), 1);
                        }
                        AfterFieldEdit(hwnd, state);
                    }
                    return 0;
                }
            }
            if (state->settingsOpen) return 0;

            if (wParam == VK_F5) {
                if (state->viewMode == MODE_FAVORITES) ApplyFilterSortAndRebuildCards(hwnd, state);
                else StartAsyncSearch(hwnd, state, state->currentPage);
                return 0;
            }
            if (wParam == VK_RETURN) {
                if (state->activeField == FIELD_BLACKLIST) {
                    PersistConfigNow(hwnd, state, false);
                    ApplyFilterSortAndRebuildCards(hwnd, state);
                }
                else {
                    StartAsyncSearch(hwnd, state, 0);
                }
                return 0;
            }
            break;
        }
        case WM_MOUSEWHEEL: {
            if (!state) break;
            if (state->fullscreenOpen && state->playerActive) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
                state->playerVolume = std::clamp(state->playerVolume + (delta > 0 ? 0.05f : -0.05f), 0.0f, 1.0f);
                state->player.SetVolume(state->playerVolume);
                ShowOsd(state, L"🔊 Громкость: " + std::to_wstring(static_cast<int>(state->playerVolume * 100.0f + 0.5f)) + L"%");
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (state->fullscreenOpen || state->settingsOpen) break;
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            state->targetScrollY = std::max(0.0f, state->targetScrollY - static_cast<float>(delta) * 0.55f);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_PAINT: {
            OnPaint(hwnd, state);
            return 0;
        }
        case WM_DESTROY: {
            KillTimer(hwnd, 1);
            if (state) {
                StopPlayer(state);
                PersistConfigNow(hwnd, state, true);
                if (!state->profiles.empty() && state->activeProfileIndex < state->profiles.size()) {
                    LocalProfile& cur = state->profiles[state->activeProfileIndex];
                    if (!state->config.apiKey.empty()) cur.apiKey = Utf8ToWide(state->config.apiKey);
                    if (!state->config.userId.empty()) cur.userId = Utf8ToWide(state->config.userId);
                    if (!state->searchQuery.empty()) cur.defaultQuery = state->searchQuery;
                    cur.blacklist = state->blacklistRaw;
                    SaveLocalProfilesToDisk(state->core, state->config, state->profiles, state->activeProfileIndex);
                }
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
    _In_ int nCmdShow)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(pCmdLine);

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        return 1;
    }

    WindowAppState state{};
    state.config = state.core.loadConfig();

    if (state.config.apiKey.empty() && DEFAULT_API_KEY[0] != '\0') {
        state.config.apiKey = DEFAULT_API_KEY;
    }
    if (state.config.userId.empty() && DEFAULT_USER_ID[0] != '\0') {
        state.config.userId = DEFAULT_USER_ID;
    }

    LoadLocalProfilesFromDisk(state.core, state.config, state.profiles, state.activeProfileIndex);
    if (!state.profiles.empty() && state.activeProfileIndex < state.profiles.size()) {
        const LocalProfile& ap = state.profiles[state.activeProfileIndex];
        // Активный локальный профиль — источник истины для API Key / User ID / тега / чёрного списка.
        if (!ap.apiKey.empty()) state.config.apiKey = WideToUtf8(ap.apiKey);
        if (!ap.userId.empty()) state.config.userId = WideToUtf8(ap.userId);
        if (!ap.defaultQuery.empty()) state.config.lastQuery = WideToUtf8(ap.defaultQuery);
        if (!ap.blacklist.empty()) state.config.blacklistRaw = WideToUtf8(ap.blacklist);
    }

    state.searchQuery = Utf8ToWide(state.config.lastQuery.empty() ? "cat" : state.config.lastQuery);
    state.blacklistRaw = Utf8ToWide(state.config.blacklistRaw);
    state.sortMode = state.config.sortMode;
    state.themeKey = state.config.theme.empty() ? "obsidian" : state.config.theme;
    if (!state.profiles.empty() && state.activeProfileIndex < state.profiles.size()) {
        const std::wstring& pt = state.profiles[state.activeProfileIndex].theme;
        if (!pt.empty()) state.themeKey = WideToUtf8(pt);
    }
    state.allowPhoto = state.config.allowPhoto;
    state.allowGif = state.config.allowGif;
    state.allowVideo = state.config.allowVideo;
    state.allowAudio = state.config.allowAudio;

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &state.d2dFactory))) {
        ReleaseAll(&state);
        CoUninitialize();
        return 1;
    }

    if (FAILED(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&state.dwriteFactory)))) {
        ReleaseAll(&state);
        CoUninitialize();
        return 1;
    }

    state.dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 20.0f, L"ru-ru", &state.titleFormat);
    state.dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 15.0f, L"ru-ru", &state.bodyFormat);
    state.dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"ru-ru", &state.smallFormat);

    const wchar_t* className = L"RornoMainWindowClass";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = RornoWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hIcon = LoadAppIcon(hInstance, GetSystemMetrics(SM_CXICON));
    wc.hIconSm = LoadAppIcon(hInstance, GetSystemMetrics(SM_CXSMICON));
    wc.lpszClassName = className;

    if (!RegisterClassExW(&wc)) {
        ReleaseAll(&state);
        CoUninitialize();
        return 1;
    }

    const int initW = state.config.windowWidth >= 640 ? state.config.windowWidth : 1280;
    const int initH = state.config.windowHeight >= 480 ? state.config.windowHeight : 800;

    HWND hwnd = CreateWindowExW(0, className, L"Rorno v2.4 PC", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, initW, initH,
        nullptr, nullptr, hInstance, &state);
    if (!hwnd) {
        ReleaseAll(&state);
        CoUninitialize();
        return 1;
    }

    ShowWindow(hwnd, state.config.windowMaximized ? SW_SHOWMAXIMIZED : nCmdShow);
    UpdateWindow(hwnd);
    StartAsyncSearch(hwnd, &state, 0);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ReleaseAll(&state);
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}