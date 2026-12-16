#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "RornoCore.hpp"

#include <windows.h>
#include <winhttp.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace rorno::native {

    namespace {

        std::wstring ToWide(const std::string& s) {
            if (s.empty()) return {};
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            if (n <= 0) return {};
            std::wstring ws(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), ws.data(), n);
            return ws;
        }

        std::string ToUtf8(const std::wstring& ws) {
            if (ws.empty()) return {};
            const int n = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
            if (n <= 0) return {};
            std::string s(static_cast<size_t>(n), '\0');
            WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), s.data(), n, nullptr, nullptr);
            return s;
        }

        std::string TrimCopy(const std::string& s) {
            size_t a = 0;
            while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
            size_t b = s.size();
            while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
            return s.substr(a, b - a);
        }

        std::string ToLowerCopy(const std::string& s) {
            std::string out = s;
            for (char& c : out) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            return out;
        }

        std::string UrlEncodeComponent(const std::string& value) {
            static const char hex[] = "0123456789ABCDEF";
            std::string out;
            out.reserve(value.size() * 3);
            for (unsigned char c : value) {
                if ((c >= 'A' && c <= 'Z') ||
                    (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') ||
                    c == '-' || c == '_' || c == '.' || c == '~') {
                    out.push_back(static_cast<char>(c));
                }
                else if (c == ' ') {
                    out.append("%20");
                }
                else {
                    out.push_back('%');
                    out.push_back(hex[(c >> 4) & 0x0F]);
                    out.push_back(hex[c & 0x0F]);
                }
            }
            return out;
        }

        std::string EscapeJsonString(const std::string& s) {
            std::string out;
            out.reserve(s.size() + 8);
            for (unsigned char c : s) {
                switch (c) {
                case '"':  out.append("\\\""); break;
                case '\\': out.append("\\\\"); break;
                case '\b': out.append("\\b"); break;
                case '\f': out.append("\\f"); break;
                case '\n': out.append("\\n"); break;
                case '\r': out.append("\\r"); break;
                case '\t': out.append("\\t"); break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                        out.append(buf);
                    }
                    else {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
                }
            }
            return out;
        }

        struct JsonValue {
            enum class Type { Null, Bool, Number, String, Array, Object };
            Type type = Type::Null;
            bool boolVal = false;
            double numVal = 0.0;
            std::string strVal;
            std::vector<JsonValue> arrVal;
            std::vector<std::pair<std::string, JsonValue>> objVal;

            const JsonValue* get(const std::string& key) const {
                if (type != Type::Object) return nullptr;
                for (const auto& kv : objVal) {
                    if (kv.first == key) return &kv.second;
                }
                return nullptr;
            }

            std::string getString(const std::string& key, const std::string& def = {}) const {
                const JsonValue* v = get(key);
                if (!v) return def;
                if (v->type == Type::String) return v->strVal;
                if (v->type == Type::Number) {
                    std::ostringstream oss;
                    const long long ll = static_cast<long long>(v->numVal);
                    if (std::fabs(v->numVal - static_cast<double>(ll)) < 1e-9) {
                        oss << ll;
                    }
                    else {
                        oss << v->numVal;
                    }
                    return oss.str();
                }
                if (v->type == Type::Bool) return v->boolVal ? "true" : "false";
                return def;
            }

            int getInt(const std::string& key, int def = 0) const {
                const JsonValue* v = get(key);
                if (!v) return def;
                if (v->type == Type::Number) return static_cast<int>(v->numVal);
                if (v->type == Type::String) {
                    const std::string t = TrimCopy(v->strVal);
                    if (t.empty()) return def;
                    return std::atoi(t.c_str());
                }
                if (v->type == Type::Bool) return v->boolVal ? 1 : 0;
                return def;
            }

            long long getInt64(const std::string& key, long long def = 0) const {
                const JsonValue* v = get(key);
                if (!v) return def;
                if (v->type == Type::Number) return static_cast<long long>(v->numVal);
                if (v->type == Type::String) {
                    const std::string t = TrimCopy(v->strVal);
                    if (t.empty()) return def;
                    return std::atoll(t.c_str());
                }
                return def;
            }

            bool getBool(const std::string& key, bool def = false) const {
                const JsonValue* v = get(key);
                if (!v) return def;
                if (v->type == Type::Bool) return v->boolVal;
                if (v->type == Type::Number) return v->numVal != 0.0;
                if (v->type == Type::String) {
                    const std::string low = ToLowerCopy(TrimCopy(v->strVal));
                    if (low == "true" || low == "1" || low == "yes") return true;
                    if (low == "false" || low == "0" || low == "no") return false;
                }
                return def;
            }
        };

        class JsonParser {
        public:
            explicit JsonParser(const std::string& src) : m_s(src), m_pos(0) {}

            bool parseRoot(JsonValue& out, size_t& errOffset, std::string& errMsg) {
                skipWs();
                if (eof()) {
                    errOffset = m_pos;
                    errMsg = "Пустой JSON";
                    return false;
                }
                return parseValue(out, errOffset, errMsg);
            }

        private:
            const std::string& m_s;
            size_t m_pos;

            bool eof() const { return m_pos >= m_s.size(); }
            char peek() const { return eof() ? '\0' : m_s[m_pos]; }

            void skipWs() {
                while (!eof() && std::isspace(static_cast<unsigned char>(m_s[m_pos]))) {
                    ++m_pos;
                }
            }

            bool parseValue(JsonValue& out, size_t& errOffset, std::string& errMsg) {
                skipWs();
                if (eof()) {
                    errOffset = m_pos;
                    errMsg = "Неожиданный конец JSON";
                    return false;
                }
                const char c = peek();
                if (c == '{') return parseObject(out, errOffset, errMsg);
                if (c == '[') return parseArray(out, errOffset, errMsg);
                if (c == '"') {
                    out.type = JsonValue::Type::String;
                    return parseString(out.strVal, errOffset, errMsg);
                }
                if (c == 't' || c == 'f') {
                    return parseBool(out, errOffset, errMsg);
                }
                if (c == 'n') {
                    return parseNull(out, errOffset, errMsg);
                }
                if (c == '-' || (c >= '0' && c <= '9')) {
                    return parseNumber(out, errOffset, errMsg);
                }
                errOffset = m_pos;
                errMsg = "Неожиданный символ в JSON";
                return false;
            }

            static void appendUtf8Codepoint(std::string& dst, unsigned int cp) {
                if (cp <= 0x7F) {
                    dst.push_back(static_cast<char>(cp));
                }
                else if (cp <= 0x7FF) {
                    dst.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
                    dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else if (cp <= 0xFFFF) {
                    dst.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
                    dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else if (cp <= 0x10FFFF) {
                    dst.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
                    dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                    dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            }

            bool parseHex4(unsigned int& outHex) {
                if (m_pos + 4 > m_s.size()) return false;
                unsigned int v = 0;
                for (int i = 0; i < 4; ++i) {
                    const char ch = m_s[m_pos++];
                    v <<= 4;
                    if (ch >= '0' && ch <= '9') v |= static_cast<unsigned int>(ch - '0');
                    else if (ch >= 'a' && ch <= 'f') v |= static_cast<unsigned int>(10 + (ch - 'a'));
                    else if (ch >= 'A' && ch <= 'F') v |= static_cast<unsigned int>(10 + (ch - 'A'));
                    else return false;
                }
                outHex = v;
                return true;
            }

            bool parseString(std::string& out, size_t& errOffset, std::string& errMsg) {
                if (eof() || m_s[m_pos] != '"') {
                    errOffset = m_pos;
                    errMsg = "Ожидалась кавычка";
                    return false;
                }
                ++m_pos;
                out.clear();
                while (!eof()) {
                    const char c = m_s[m_pos++];
                    if (c == '"') {
                        return true;
                    }
                    if (c == '\\') {
                        if (eof()) {
                            errOffset = m_pos;
                            errMsg = "Незавершённая escape-последовательность";
                            return false;
                        }
                        const char esc = m_s[m_pos++];
                        switch (esc) {
                        case '"':  out.push_back('"'); break;
                        case '\\': out.push_back('\\'); break;
                        case '/':  out.push_back('/'); break;
                        case 'b':  out.push_back('\b'); break;
                        case 'f':  out.push_back('\f'); break;
                        case 'n':  out.push_back('\n'); break;
                        case 'r':  out.push_back('\r'); break;
                        case 't':  out.push_back('\t'); break;
                        case 'u': {
                            unsigned int cp = 0;
                            if (!parseHex4(cp)) {
                                errOffset = m_pos;
                                errMsg = "Некорректный \\u escape";
                                return false;
                            }
                            if (cp >= 0xD800 && cp <= 0xDBFF && m_pos + 2 <= m_s.size() && m_s[m_pos] == '\\' && m_s[m_pos + 1] == 'u') {
                                m_pos += 2;
                                unsigned int low = 0;
                                if (parseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                }
                            }
                            appendUtf8Codepoint(out, cp);
                            break;
                        }
                        default:
                            out.push_back(esc);
                            break;
                        }
                    }
                    else {
                        out.push_back(c);
                    }
                }
                errOffset = m_pos;
                errMsg = "Незакрытая строка в JSON";
                return false;
            }

            bool parseBool(JsonValue& out, size_t& errOffset, std::string& errMsg) {
                if (m_s.compare(m_pos, 4, "true") == 0) {
                    m_pos += 4;
                    out.type = JsonValue::Type::Bool;
                    out.boolVal = true;
                    return true;
                }
                if (m_s.compare(m_pos, 5, "false") == 0) {
                    m_pos += 5;
                    out.type = JsonValue::Type::Bool;
                    out.boolVal = false;
                    return true;
                }
                errOffset = m_pos;
                errMsg = "Ожидалось true или false";
                return false;
            }

            bool parseNull(JsonValue& out, size_t& errOffset, std::string& errMsg) {
                if (m_s.compare(m_pos, 4, "null") == 0) {
                    m_pos += 4;
                    out.type = JsonValue::Type::Null;
                    return true;
                }
                errOffset = m_pos;
                errMsg = "Ожидалось null";
                return false;
            }

            bool parseNumber(JsonValue& out, size_t& errOffset, std::string& errMsg) {
                const size_t start = m_pos;
                if (peek() == '-') ++m_pos;
                if (eof() || !std::isdigit(static_cast<unsigned char>(peek()))) {
                    errOffset = start;
                    errMsg = "Некорректное число";
                    return false;
                }
                while (!eof() && std::isdigit(static_cast<unsigned char>(peek()))) ++m_pos;
                if (!eof() && peek() == '.') {
                    ++m_pos;
                    while (!eof() && std::isdigit(static_cast<unsigned char>(peek()))) ++m_pos;
                }
                if (!eof() && (peek() == 'e' || peek() == 'E')) {
                    ++m_pos;
                    if (!eof() && (peek() == '+' || peek() == '-')) ++m_pos;
                    while (!eof() && std::isdigit(static_cast<unsigned char>(peek()))) ++m_pos;
                }
                const std::string numStr = m_s.substr(start, m_pos - start);
                char* endPtr = nullptr;
                const double val = std::strtod(numStr.c_str(), &endPtr);
                if (endPtr == numStr.c_str() || !std::isfinite(val)) {
                    errOffset = start;
                    errMsg = "Ошибка конвертации числа";
                    return false;
                }
                out.type = JsonValue::Type::Number;
                out.numVal = val;
                return true;
            }

            bool parseArray(JsonValue& out, size_t& errOffset, std::string& errMsg) {
                ++m_pos;
                out.type = JsonValue::Type::Array;
                out.arrVal.clear();
                skipWs();
                if (!eof() && peek() == ']') {
                    ++m_pos;
                    return true;
                }
                while (!eof()) {
                    JsonValue elem;
                    if (!parseValue(elem, errOffset, errMsg)) return false;
                    out.arrVal.push_back(std::move(elem));
                    skipWs();
                    if (eof()) {
                        errOffset = m_pos;
                        errMsg = "Ожидалась ',' или ']' в массиве";
                        return false;
                    }
                    if (peek() == ']') {
                        ++m_pos;
                        return true;
                    }
                    if (peek() != ',') {
                        errOffset = m_pos;
                        errMsg = "Ожидалась ',' в массиве";
                        return false;
                    }
                    ++m_pos;
                }
                errOffset = m_pos;
                errMsg = "Незакрытый массив";
                return false;
            }

            bool parseObject(JsonValue& out, size_t& errOffset, std::string& errMsg) {
                ++m_pos;
                out.type = JsonValue::Type::Object;
                out.objVal.clear();
                skipWs();
                if (!eof() && peek() == '}') {
                    ++m_pos;
                    return true;
                }
                while (!eof()) {
                    skipWs();
                    if (eof() || peek() != '"') {
                        errOffset = m_pos;
                        errMsg = "Ожидался строковый ключ объекта";
                        return false;
                    }
                    std::string key;
                    if (!parseString(key, errOffset, errMsg)) return false;
                    skipWs();
                    if (eof() || peek() != ':') {
                        errOffset = m_pos;
                        errMsg = "Ожидалось ':' после ключа объекта";
                        return false;
                    }
                    ++m_pos;
                    JsonValue val;
                    if (!parseValue(val, errOffset, errMsg)) return false;
                    out.objVal.emplace_back(std::move(key), std::move(val));
                    skipWs();
                    if (eof()) {
                        errOffset = m_pos;
                        errMsg = "Ожидалась ',' или '}' в объекте";
                        return false;
                    }
                    if (peek() == '}') {
                        ++m_pos;
                        return true;
                    }
                    if (peek() != ',') {
                        errOffset = m_pos;
                        errMsg = "Ожидалась ',' в объекте";
                        return false;
                    }
                    ++m_pos;
                }
                errOffset = m_pos;
                errMsg = "Незакрытый объект";
                return false;
            }
        };

        PostItem ParsePostFromJsonObj(const JsonValue& obj) {
            PostItem p;
            p.id = TrimCopy(obj.getString("id"));
            p.fileUrl = RornoCore::normalizeMediaUrl(obj.getString("file_url"));
            p.previewUrl = RornoCore::normalizeMediaUrl(obj.getString("preview_url"));
            p.sampleUrl = RornoCore::normalizeMediaUrl(obj.getString("sample_url"));
            if (p.previewUrl.empty()) p.previewUrl = p.sampleUrl;
            if (p.sampleUrl.empty()) p.sampleUrl = p.fileUrl;
            p.tags = TrimCopy(obj.getString("tags"));
            p.createdAt = TrimCopy(obj.getString("created_at"));
            p.width = obj.getInt("width", 0);
            p.height = obj.getInt("height", 0);
            p.score = obj.getInt("score", 0);
            p.viewCount = obj.getInt64("view_count", 0);

            const MediaKind k = RornoCore::detectMediaKindFromUrl(p.fileUrl.empty() ? p.sampleUrl : p.fileUrl);
            p.isVideo = (k == MediaKind::Video);
            p.isGif = (k == MediaKind::Gif);
            p.isAudio = (k == MediaKind::Audio);
            return p;
        }

        bool CrackHttpUrl(const std::wstring& wurl,
            bool& outHttps,
            INTERNET_PORT& outPort,
            std::wstring& outHost,
            std::wstring& outPath) {
            URL_COMPONENTSW uc{};
            uc.dwStructSize = sizeof(uc);
            wchar_t hostBuf[256]{};
            wchar_t pathBuf[4096]{};
            uc.lpszHostName = hostBuf;
            uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
            uc.lpszUrlPath = pathBuf;
            uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));

            if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
                return false;
            }
            outHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
            outPort = uc.nPort != 0 ? uc.nPort : (outHttps ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT);
            outHost.assign(uc.lpszHostName, uc.dwHostNameLength);
            if (uc.dwUrlPathLength > 0) {
                outPath.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
            }
            else {
                outPath = L"/";
            }
            if (uc.dwExtraInfoLength > 0) {
                outPath.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
            }
            return !outHost.empty();
        }

    } // namespace

    MediaKind PostItem::kind() const {
        if (isAudio) return MediaKind::Audio;
        if (isVideo) return MediaKind::Video;
        if (isGif) return MediaKind::Gif;
        return RornoCore::detectMediaKindFromUrl(fileUrl.empty() ? sampleUrl : fileUrl);
    }

    std::string PostItem::searchTypeKey() const {
        return RornoCore::mediaKindToSearchType(kind());
    }

    bool PostItem::hasTag(const std::string& lowerTag) const {
        if (lowerTag.empty() || tags.empty()) return false;
        const std::string lowerAll = ToLowerCopy(tags);
        size_t i = 0;
        while (i < lowerAll.size()) {
            while (i < lowerAll.size() && std::isspace(static_cast<unsigned char>(lowerAll[i]))) ++i;
            const size_t start = i;
            while (i < lowerAll.size() && !std::isspace(static_cast<unsigned char>(lowerAll[i]))) ++i;
            if (start < i && lowerAll.substr(start, i - start) == lowerTag) {
                return true;
            }
        }
        return false;
    }

    RornoCore::RornoCore(const std::string& storageDir) {
        if (!storageDir.empty()) {
            m_storageDir = ensureDirectoryExists(storageDir);
        }
        else {
            wchar_t appDataBuf[MAX_PATH]{};
            if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appDataBuf))) {
                std::string base = ToUtf8(appDataBuf);
                if (!base.empty() && base.back() != '\\' && base.back() != '/') base.push_back('\\');
                base += "Rorno_v2_4pc";
                m_storageDir = ensureDirectoryExists(base);
            }
            else {
                m_storageDir = ensureDirectoryExists(".");
            }
        }
        std::string ignoredErr;
        loadFavorites(ignoredErr);
    }

    std::string RornoCore::ensureDirectoryExists(const std::string& dirPath) {
        const std::string clean = TrimCopy(dirPath);
        if (clean.empty()) return ".";
        const std::wstring wdir = ToWide(clean);
        if (!wdir.empty()) {
            SHCreateDirectoryExW(nullptr, wdir.c_str(), nullptr);
        }
        return clean;
    }

    std::string RornoCore::favoritesFilePath() const {
        std::string dir = m_storageDir;
        if (!dir.empty() && dir.back() != '\\' && dir.back() != '/') dir.push_back('\\');
        return dir + "favorites.json";
    }

    std::string RornoCore::settingsFilePath() const {
        std::string dir = m_storageDir;
        if (!dir.empty() && dir.back() != '\\' && dir.back() != '/') dir.push_back('\\');
        return dir + "settings.json";
    }

    std::string RornoCore::normalizeMediaUrl(const std::string& rawUrl) {
        std::string u = TrimCopy(rawUrl);
        if (u.size() >= 2 && u[0] == '/' && u[1] == '/') {
            u = "https:" + u;
        }
        return u;
    }

    MediaKind RornoCore::detectMediaKindFromUrl(const std::string& url) {
        const std::string clean = TrimCopy(url);
        if (clean.empty()) return MediaKind::Unknown;

        std::string path = clean;
        const size_t qPos = path.find_first_of("?#");
        if (qPos != std::string::npos) path = path.substr(0, qPos);
        const size_t dot = path.find_last_of('.');
        const size_t slash = path.find_last_of('/');
        if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || dot + 1 >= path.size()) {
            return MediaKind::Unknown;
        }

        const std::string ext = ToLowerCopy(path.substr(dot + 1));
        if (ext == "mp4" || ext == "webm" || ext == "mov") return MediaKind::Video;
        if (ext == "gif") return MediaKind::Gif;
        if (ext == "mp3" || ext == "m4a" || ext == "aac" || ext == "ogg" || ext == "oga" || ext == "opus" || ext == "wav" || ext == "flac") {
            return MediaKind::Audio;
        }
        if (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "webp" || ext == "bmp" || ext == "avif") {
            return MediaKind::Image;
        }
        return MediaKind::Unknown;
    }

    std::string RornoCore::mediaKindToSearchType(MediaKind kind) {
        switch (kind) {
        case MediaKind::Image: return "photo";
        case MediaKind::Video: return "video";
        case MediaKind::Gif:   return "gif";
        case MediaKind::Audio:
        case MediaKind::Unknown:
        default: return {};
        }
    }

    std::string RornoCore::sanitizeJsonPayload(const std::string& raw) {
        std::string cleaned = raw;
        if (cleaned.size() >= 3 &&
            static_cast<unsigned char>(cleaned[0]) == 0xEF &&
            static_cast<unsigned char>(cleaned[1]) == 0xBB &&
            static_cast<unsigned char>(cleaned[2]) == 0xBF) {
            cleaned.erase(0, 3);
        }

        std::string out;
        out.reserve(cleaned.size());
        bool inString = false;
        bool escaped = false;

        for (size_t i = 0; i < cleaned.size(); ++i) {
            const unsigned char ch = static_cast<unsigned char>(cleaned[i]);
            if (escaped) {
                out.push_back(static_cast<char>(ch));
                escaped = false;
                continue;
            }
            if (inString && ch == '\\') {
                out.push_back('\\');
                escaped = true;
                continue;
            }
            if (ch == '"') {
                inString = !inString;
                out.push_back('"');
                continue;
            }
            if (inString && ch < 0x20) {
                if (ch == '\n') out.append("\\n");
                else if (ch == '\r') out.append("\\r");
                else if (ch == '\t') out.append("\\t");
                else {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    out.append(buf);
                }
                continue;
            }
            out.push_back(static_cast<char>(ch));
        }

        std::string noSpecial;
        noSpecial.reserve(out.size());
        inString = false;
        escaped = false;
        for (size_t i = 0; i < out.size(); ++i) {
            const char ch = out[i];
            if (escaped) {
                noSpecial.push_back(ch);
                escaped = false;
                continue;
            }
            if (inString && ch == '\\') {
                noSpecial.push_back(ch);
                escaped = true;
                continue;
            }
            if (ch == '"') {
                inString = !inString;
                noSpecial.push_back(ch);
                continue;
            }
            if (!inString) {
                if (out.compare(i, 3, "NaN") == 0) {
                    noSpecial.append("null");
                    i += 2;
                    continue;
                }
                if (out.compare(i, 8, "Infinity") == 0) {
                    noSpecial.append("null");
                    i += 7;
                    continue;
                }
                if (out.compare(i, 9, "+Infinity") == 0) {
                    noSpecial.append("null");
                    i += 8;
                    continue;
                }
                if (out.compare(i, 9, "-Infinity") == 0) {
                    noSpecial.append("null");
                    i += 8;
                    continue;
                }
            }
            noSpecial.push_back(ch);
        }

        const size_t arrPos = noSpecial.find('[');
        const size_t objPos = noSpecial.find('{');
        size_t startPos = std::string::npos;
        if (arrPos != std::string::npos && objPos != std::string::npos) {
            startPos = std::min(arrPos, objPos);
        }
        else if (arrPos != std::string::npos) {
            startPos = arrPos;
        }
        else if (objPos != std::string::npos) {
            startPos = objPos;
        }
        if (startPos != std::string::npos && startPos > 0) {
            noSpecial.erase(0, startPos);
        }
        return TrimCopy(noSpecial);
    }

    bool RornoCore::parsePostsJson(const std::string& rawPayload, std::vector<PostItem>& outPosts, std::string& outError) {
        outPosts.clear();
        outError.clear();

        const std::string trimmed = TrimCopy(rawPayload);
        if (trimmed.empty()) {
            return true;
        }

        JsonValue root;
        size_t errOffset = 0;
        std::string errMsg;
        JsonParser parser1(trimmed);
        if (!parser1.parseRoot(root, errOffset, errMsg)) {
            const std::string sanitized = sanitizeJsonPayload(trimmed);
            if (sanitized.empty()) {
                return true;
            }
            JsonParser parser2(sanitized);
            if (!parser2.parseRoot(root, errOffset, errMsg)) {
                outError = "Ошибка парсинга JSON (позиция " + std::to_string(errOffset) + "): " + errMsg;
                return false;
            }
        }

        if (root.type == JsonValue::Type::Array) {
            outPosts.reserve(root.arrVal.size());
            for (const auto& elem : root.arrVal) {
                if (elem.type == JsonValue::Type::Object) {
                    PostItem item = ParsePostFromJsonObj(elem);
                    if (!item.id.empty() || !item.fileUrl.empty() || !item.previewUrl.empty()) {
                        outPosts.push_back(std::move(item));
                    }
                }
            }
            return true;
        }

        if (root.type == JsonValue::Type::Object) {
            const JsonValue* postArr = root.get("post");
            if (postArr && postArr->type == JsonValue::Type::Array) {
                outPosts.reserve(postArr->arrVal.size());
                for (const auto& elem : postArr->arrVal) {
                    if (elem.type == JsonValue::Type::Object) {
                        outPosts.push_back(ParsePostFromJsonObj(elem));
                    }
                }
                return true;
            }
            if (postArr && postArr->type == JsonValue::Type::Object) {
                outPosts.push_back(ParsePostFromJsonObj(*postArr));
                return true;
            }
            outError = "Неожиданная структура JSON-ответа API";
            return false;
        }

        outError = "Ожидался JSON-массив или объект постов";
        return false;
    }

    bool RornoCore::parseAutocompleteJson(const std::string& rawPayload,
        std::vector<AutocompleteSuggestion>& outItems,
        std::string& outError) {
        outItems.clear();
        outError.clear();

        const std::string trimmed = TrimCopy(rawPayload);
        if (trimmed.empty()) return true;

        JsonValue root;
        size_t errOffset = 0;
        std::string errMsg;
        JsonParser p1(trimmed);
        if (!p1.parseRoot(root, errOffset, errMsg)) {
            const std::string san = sanitizeJsonPayload(trimmed);
            JsonParser p2(san);
            if (!p2.parseRoot(root, errOffset, errMsg)) {
                outError = "Ошибка парсинга подсказок тегов (позиция " + std::to_string(errOffset) + "): " + errMsg;
                return false;
            }
        }

        if (root.type != JsonValue::Type::Array) {
            outError = "Ожидался JSON-массив подсказок";
            return false;
        }

        for (const auto& elem : root.arrVal) {
            if (elem.type == JsonValue::Type::Object) {
                AutocompleteSuggestion s;
                s.label = elem.getString("label");
                s.value = elem.getString("value");
                if (s.value.empty()) s.value = s.label;
                if (s.label.empty()) s.label = s.value;
                if (!s.value.empty()) outItems.push_back(std::move(s));
            }
            else if (elem.type == JsonValue::Type::String && !elem.strVal.empty()) {
                outItems.push_back(AutocompleteSuggestion{ elem.strVal, elem.strVal });
            }
        }
        return true;
    }

    bool RornoCore::httpGetUtf8(const std::string& url,
        int timeoutSeconds,
        std::string& outBody,
        int& outHttpStatus,
        std::string& outError) {
        outBody.clear();
        outHttpStatus = 0;
        outError.clear();

        const std::wstring wurl = ToWide(url);
        bool https = true;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        std::wstring host;
        std::wstring path;
        if (!CrackHttpUrl(wurl, https, port, host, path)) {
            outError = "Некорректный URL: " + url;
            return false;
        }

        HINTERNET hSession = WinHttpOpen(
            L"Rule34App-Rorno/2.4 (Windows)",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0
        );
        if (!hSession) {
            outError = "WinHttpOpen завершился с ошибкой";
            return false;
        }

        const int ms = std::max(5, timeoutSeconds) * 1000;
        WinHttpSetTimeouts(hSession, ms, ms, ms, ms);

        HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
        if (!hConnect) {
            WinHttpCloseHandle(hSession);
            outError = "Не удалось подключиться к хосту";
            return false;
        }

        const DWORD flags = https ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(
            hConnect,
            L"GET",
            path.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            flags
        );
        if (!hReq) {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            outError = "Не удалось открыть HTTP-запрос";
            return false;
        }

        WinHttpAddRequestHeaders(hReq, L"Accept: application/json, text/plain, */*\r\n", static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);

        if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(hReq, nullptr)) {
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            outError = "Ошибка передачи или получения HTTP-ответа";
            return false;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(
            hReq,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &statusCode,
            &statusSize,
            WINHTTP_NO_HEADER_INDEX
        );
        outHttpStatus = static_cast<int>(statusCode);

        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hReq, &avail)) {
                WinHttpCloseHandle(hReq);
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                outError = "Ошибка чтения размера ответа";
                return false;
            }
            if (avail == 0) break;
            std::string chunk(avail, '\0');
            DWORD readBytes = 0;
            if (!WinHttpReadData(hReq, chunk.data(), avail, &readBytes)) {
                WinHttpCloseHandle(hReq);
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                outError = "Ошибка чтения тела ответа";
                return false;
            }
            outBody.append(chunk.data(), readBytes);
        }

        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);

        if (outHttpStatus < 200 || outHttpStatus >= 300) {
            outError = "HTTP " + std::to_string(outHttpStatus);
            return false;
        }
        return true;
    }

    bool RornoCore::httpDownloadToFile(const std::string& url,
        const std::string& targetPath,
        int timeoutSeconds,
        std::string& outError) {
        outError.clear();
        const std::wstring wurl = ToWide(url);
        bool https = true;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        std::wstring host;
        std::wstring path;
        if (!CrackHttpUrl(wurl, https, port, host, path)) {
            outError = "Некорректный URL файла";
            return false;
        }

        HINTERNET hSession = WinHttpOpen(
            L"Rule34App-Rorno/2.4 (Windows)",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0
        );
        if (!hSession) {
            outError = "WinHttpOpen не удался";
            return false;
        }

        const int ms = std::max(5, timeoutSeconds) * 1000;
        WinHttpSetTimeouts(hSession, ms, ms, ms, ms);

        HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
        if (!hConnect) {
            WinHttpCloseHandle(hSession);
            outError = "Ошибка подключения при скачивании файла";
            return false;
        }

        const DWORD flags = https ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!hReq) {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            outError = "Ошибка создания запроса файла";
            return false;
        }

        if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(hReq, nullptr)) {
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            outError = "Ошибка загрузки файла";
            return false;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
        if (statusCode < 200 || statusCode >= 300) {
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            outError = "HTTP " + std::to_string(statusCode) + " при скачивании";
            return false;
        }

        const std::string partPath = targetPath + ".part";
        std::ofstream ofs(ToWide(partPath), std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            WinHttpCloseHandle(hReq);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            outError = "Не удалось открыть временный файл: " + partPath;
            return false;
        }

        long long totalBytes = 0;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hReq, &avail)) {
                ofs.close();
                DeleteFileW(ToWide(partPath).c_str());
                WinHttpCloseHandle(hReq);
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                outError = "Ошибка проверки данных файла";
                return false;
            }
            if (avail == 0) break;
            std::vector<char> buf(avail);
            DWORD readBytes = 0;
            if (!WinHttpReadData(hReq, buf.data(), avail, &readBytes)) {
                ofs.close();
                DeleteFileW(ToWide(partPath).c_str());
                WinHttpCloseHandle(hReq);
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                outError = "Ошибка чтения данных файла";
                return false;
            }
            ofs.write(buf.data(), readBytes);
            totalBytes += readBytes;
        }
        ofs.close();

        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);

        if (totalBytes <= 0) {
            DeleteFileW(ToWide(partPath).c_str());
            outError = "Скачанный файл пуст";
            return false;
        }

        if (!MoveFileExW(ToWide(partPath).c_str(), ToWide(targetPath).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            DeleteFileW(ToWide(partPath).c_str());
            outError = "Не удалось переместить файл в итоговый путь";
            return false;
        }
        return true;
    }

    bool RornoCore::fetchPosts(const std::string& tags,
        int page,
        int limit,
        const std::string& apiKey,
        const std::string& userId,
        int timeoutSeconds,
        std::vector<PostItem>& outPosts,
        std::string& outError) const {
        outPosts.clear();
        outError.clear();

        const int safePage = std::max(0, page);
        const int safeLimit = std::clamp(limit, 1, 100);
        const std::string cleanTags = TrimCopy(tags);
        const std::string cleanKey = TrimCopy(apiKey);
        const std::string cleanUid = TrimCopy(userId);

        std::ostringstream url;
        url << "https://api.rule34.xxx/index.php?page=dapi&s=post&q=index&json=1"
            << "&pid=" << safePage
            << "&limit=" << safeLimit;
        if (!cleanTags.empty()) {
            url << "&tags=" << UrlEncodeComponent(cleanTags);
        }
        if (!cleanKey.empty() && !cleanUid.empty()) {
            url << "&api_key=" << UrlEncodeComponent(cleanKey)
                << "&user_id=" << UrlEncodeComponent(cleanUid);
        }

        std::string body;
        int httpStatus = 0;
        std::string httpErr;
        if (!httpGetUtf8(url.str(), timeoutSeconds, body, httpStatus, httpErr)) {
            outError = "Ошибка загрузки постов: " + httpErr;
            return false;
        }

        return parsePostsJson(body, outPosts, outError);
    }

    bool RornoCore::fetchTagSuggestions(const std::string& prefix,
        int timeoutSeconds,
        std::vector<AutocompleteSuggestion>& outSuggestions,
        std::string& outError) const {
        outSuggestions.clear();
        outError.clear();

        const std::string clean = TrimCopy(prefix);
        if (clean.empty()) return true;

        const std::string url = "https://api.rule34.xxx/autocomplete.php?q=" + UrlEncodeComponent(clean);
        std::string body;
        int httpStatus = 0;
        std::string httpErr;
        if (!httpGetUtf8(url, timeoutSeconds, body, httpStatus, httpErr)) {
            outError = httpErr;
            return false;
        }
        return parseAutocompleteJson(body, outSuggestions, outError);
    }

    std::vector<std::string> RornoCore::parseBlacklistTokens(const std::string& raw) {
        std::vector<std::string> out;
        std::string cur;
        for (char ch : raw) {
            if (std::isspace(static_cast<unsigned char>(ch)) || ch == ',') {
                const std::string low = ToLowerCopy(TrimCopy(cur));
                if (!low.empty() && std::find(out.begin(), out.end(), low) == out.end()) {
                    out.push_back(low);
                }
                cur.clear();
            }
            else {
                cur.push_back(ch);
            }
        }
        const std::string low = ToLowerCopy(TrimCopy(cur));
        if (!low.empty() && std::find(out.begin(), out.end(), low) == out.end()) {
            out.push_back(low);
        }
        return out;
    }

    std::vector<PostItem> RornoCore::filterAndSortPosts(const std::vector<PostItem>& source,
        const std::vector<std::string>& blacklistTokens,
        bool allowPhoto,
        bool allowGif,
        bool allowVideo,
        bool allowAudio,
        const std::string& sortMode) {
        std::vector<PostItem> filtered;
        filtered.reserve(source.size());

        for (const auto& post : source) {
            bool blocked = false;
            for (const auto& badTag : blacklistTokens) {
                if (post.hasTag(badTag)) {
                    blocked = true;
                    break;
                }
            }
            if (blocked) continue;

            const MediaKind k = post.kind();
            bool allowed = false;
            if (k == MediaKind::Image && allowPhoto) allowed = true;
            else if (k == MediaKind::Gif && allowGif) allowed = true;
            else if (k == MediaKind::Video && allowVideo) allowed = true;
            else if (k == MediaKind::Audio && allowAudio) allowed = true;
            else if (k == MediaKind::Unknown && allowPhoto) allowed = true;

            if (allowed) {
                filtered.push_back(post);
            }
        }

        const std::string mode = ToLowerCopy(TrimCopy(sortMode));
        std::stable_sort(filtered.begin(), filtered.end(), [&mode](const PostItem& a, const PostItem& b) {
            if (mode == "newest") {
                if (a.createdAt != b.createdAt && !a.createdAt.empty() && !b.createdAt.empty()) {
                    return a.createdAt > b.createdAt;
                }
            }
            else if (mode == "viewed") {
                if (a.viewCount != b.viewCount) {
                    return a.viewCount > b.viewCount;
                }
            }
            else if (mode == "best") {
                const double ratioA = static_cast<double>(a.score) / std::max<long long>(1, a.viewCount);
                const double ratioB = static_cast<double>(b.score) / std::max<long long>(1, b.viewCount);
                if (std::fabs(ratioA - ratioB) > 1e-12) {
                    return ratioA > ratioB;
                }
            }

            if (a.score != b.score) return a.score > b.score;
            if (a.viewCount != b.viewCount) return a.viewCount > b.viewCount;
            return std::atoll(a.id.c_str()) > std::atoll(b.id.c_str());
            });

        return filtered;
    }

    bool RornoCore::isFavorite(const std::string& postId) const {
        const std::string clean = TrimCopy(postId);
        if (clean.empty()) return false;
        return std::find(m_favoriteIds.begin(), m_favoriteIds.end(), clean) != m_favoriteIds.end();
    }

    size_t RornoCore::favoriteCount() const {
        return m_favoriteIds.size();
    }

    std::vector<PostItem> RornoCore::favoritePosts() const {
        std::vector<PostItem> out;
        out.reserve(m_favoriteIds.size());
        for (const auto& id : m_favoriteIds) {
            auto it = std::find_if(m_favoriteMeta.begin(), m_favoriteMeta.end(), [&id](const PostItem& p) {
                return p.id == id;
                });
            if (it != m_favoriteMeta.end()) {
                out.push_back(*it);
            }
            else {
                PostItem stub;
                stub.id = id;
                out.push_back(std::move(stub));
            }
        }
        return out;
    }

    bool RornoCore::toggleFavoritePost(const PostItem& post, std::string& outError) {
        const std::string id = TrimCopy(post.id);
        if (id.empty()) {
            outError = "Пустой ID поста";
            return false;
        }
        const bool currentlyFav = isFavorite(id);
        return setFavorite(id, !currentlyFav, &post, outError);
    }

    bool RornoCore::setFavorite(const std::string& postId, bool fav, const PostItem* meta, std::string& outError) {
        outError.clear();
        const std::string id = TrimCopy(postId);
        if (id.empty()) {
            outError = "Пустой ID поста";
            return false;
        }

        auto it = std::find(m_favoriteIds.begin(), m_favoriteIds.end(), id);
        if (fav) {
            if (it == m_favoriteIds.end()) {
                m_favoriteIds.insert(m_favoriteIds.begin(), id);
            }
            if (meta) {
                PostItem copy = *meta;
                copy.id = id;
                auto mit = std::find_if(m_favoriteMeta.begin(), m_favoriteMeta.end(), [&id](const PostItem& p) {
                    return p.id == id;
                    });
                if (mit != m_favoriteMeta.end()) {
                    *mit = std::move(copy);
                }
                else {
                    m_favoriteMeta.push_back(std::move(copy));
                }
            }
        }
        else {
            if (it != m_favoriteIds.end()) {
                m_favoriteIds.erase(it);
            }
            m_favoriteMeta.erase(
                std::remove_if(m_favoriteMeta.begin(), m_favoriteMeta.end(), [&id](const PostItem& p) { return p.id == id; }),
                m_favoriteMeta.end()
            );
        }

        return saveFavorites(outError);
    }

    bool RornoCore::loadFavorites(std::string& outError) {
        outError.clear();
        m_favoriteIds.clear();
        m_favoriteMeta.clear();

        const std::string path = favoritesFilePath();
        std::ifstream ifs(ToWide(path), std::ios::binary);
        if (!ifs.is_open()) {
            return true;
        }
        std::ostringstream oss;
        oss << ifs.rdbuf();
        const std::string content = oss.str();
        if (TrimCopy(content).empty()) return true;

        JsonValue root;
        size_t errOffset = 0;
        std::string errMsg;
        JsonParser parser(sanitizeJsonPayload(content));
        if (!parser.parseRoot(root, errOffset, errMsg) || root.type != JsonValue::Type::Object) {
            outError = "Ошибка чтения favorites.json: " + errMsg;
            return false;
        }

        const JsonValue* favArr = root.get("favorites");
        if (favArr && favArr->type == JsonValue::Type::Array) {
            for (const auto& v : favArr->arrVal) {
                if (v.type == JsonValue::Type::String) {
                    const std::string id = TrimCopy(v.strVal);
                    if (!id.empty() && std::find(m_favoriteIds.begin(), m_favoriteIds.end(), id) == m_favoriteIds.end()) {
                        m_favoriteIds.push_back(id);
                    }
                }
            }
        }

        const JsonValue* postsObj = root.get("posts");
        if (postsObj && postsObj->type == JsonValue::Type::Object) {
            for (const auto& kv : postsObj->objVal) {
                if (kv.second.type == JsonValue::Type::Object) {
                    PostItem p = ParsePostFromJsonObj(kv.second);
                    if (p.id.empty()) p.id = kv.first;
                    if (p.fileUrl.empty()) p.fileUrl = normalizeMediaUrl(kv.second.getString("fileUrl"));
                    if (p.previewUrl.empty()) p.previewUrl = normalizeMediaUrl(kv.second.getString("previewUrl"));
                    if (p.viewCount == 0) p.viewCount = kv.second.getInt64("viewCount", 0);
                    if (p.createdAt.empty()) p.createdAt = kv.second.getString("createdAt");
                    if (!p.isVideo) p.isVideo = kv.second.getBool("isVideo", false);
                    if (!p.isGif) p.isGif = kv.second.getBool("isGif", false);
                    if (!p.isAudio) p.isAudio = kv.second.getBool("isAudio", false);
                    m_favoriteMeta.push_back(std::move(p));
                }
            }
        }
        return true;
    }

    bool RornoCore::saveFavorites(std::string& outError) const {
        outError.clear();
        ensureDirectoryExists(m_storageDir);

        const std::string path = favoritesFilePath();
        const std::string tmpPath = path + ".tmp";

        std::ostringstream js;
        js << "{\n  \"favorites\": [";
        for (size_t i = 0; i < m_favoriteIds.size(); ++i) {
            if (i > 0) js << ", ";
            js << "\"" << EscapeJsonString(m_favoriteIds[i]) << "\"";
        }
        js << "],\n  \"posts\": {\n";
        bool firstPost = true;
        for (const auto& id : m_favoriteIds) {
            auto it = std::find_if(m_favoriteMeta.begin(), m_favoriteMeta.end(), [&id](const PostItem& p) {
                return p.id == id;
                });
            if (it == m_favoriteMeta.end()) continue;
            if (!firstPost) js << ",\n";
            firstPost = false;
            js << "    \"" << EscapeJsonString(id) << "\": {"
                << "\"id\": \"" << EscapeJsonString(id) << "\", "
                << "\"file_url\": \"" << EscapeJsonString(it->fileUrl) << "\", "
                << "\"preview_url\": \"" << EscapeJsonString(it->previewUrl) << "\", "
                << "\"sample_url\": \"" << EscapeJsonString(it->sampleUrl) << "\", "
                << "\"tags\": \"" << EscapeJsonString(it->tags) << "\", "
                << "\"created_at\": \"" << EscapeJsonString(it->createdAt) << "\", "
                << "\"width\": " << it->width << ", "
                << "\"height\": " << it->height << ", "
                << "\"score\": " << it->score << ", "
                << "\"view_count\": " << it->viewCount << ", "
                << "\"isVideo\": " << (it->isVideo ? "true" : "false") << ", "
                << "\"isGif\": " << (it->isGif ? "true" : "false") << ", "
                << "\"isAudio\": " << (it->isAudio ? "true" : "false")
                << "}";
        }
        js << "\n  }\n}\n";

        std::ofstream ofs(ToWide(tmpPath), std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            outError = "Не удалось открыть favorites.json для записи";
            return false;
        }
        const std::string payload = js.str();
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.close();

        if (!MoveFileExW(ToWide(tmpPath).c_str(), ToWide(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            DeleteFileW(ToWide(tmpPath).c_str());
            outError = "Не удалось сохранить favorites.json";
            return false;
        }
        return true;
    }

    AppConfigData RornoCore::loadConfig() const {
        AppConfigData cfg;
        cfg.storageDir = m_storageDir;

        const std::string path = settingsFilePath();
        std::ifstream ifs(ToWide(path), std::ios::binary);
        if (!ifs.is_open()) {
            return cfg;
        }
        std::ostringstream oss;
        oss << ifs.rdbuf();
        const std::string raw = oss.str();
        if (TrimCopy(raw).empty()) return cfg;

        JsonValue root;
        size_t errOffset = 0;
        std::string errMsg;
        JsonParser parser(sanitizeJsonPayload(raw));
        if (!parser.parseRoot(root, errOffset, errMsg) || root.type != JsonValue::Type::Object) {
            return cfg;
        }

        cfg.apiKey = TrimCopy(root.getString("api_key", ""));
        cfg.userId = TrimCopy(root.getString("user_id", ""));
        const std::string q = TrimCopy(root.getString("last_query", "cat"));
        cfg.lastQuery = q.empty() ? "cat" : q;
        cfg.blacklistRaw = root.getString("blacklist_raw", "");
        const std::string sm = ToLowerCopy(TrimCopy(root.getString("sort_mode", "top")));
        if (sm == "top" || sm == "best" || sm == "viewed" || sm == "newest") {
            cfg.sortMode = sm;
        }
        cfg.allowPhoto = root.getBool("allow_photo", true);
        cfg.allowGif = root.getBool("allow_gif", true);
        cfg.allowVideo = root.getBool("allow_video", true);
        cfg.allowAudio = root.getBool("allow_audio", true);
        cfg.pageLimit = std::clamp(root.getInt("page_limit", 40), 1, 100);
        cfg.timeoutSeconds = std::clamp(root.getInt("timeout_seconds", 20), 5, 300);
        cfg.windowWidth = std::clamp(root.getInt("window_width", 1280), 640, 7680);
        cfg.windowHeight = std::clamp(root.getInt("window_height", 800), 480, 4320);
        cfg.windowMaximized = root.getBool("window_maximized", false);
        cfg.downloadDir = TrimCopy(root.getString("download_dir", ""));
        cfg.favoritesMediaDir = TrimCopy(root.getString("favorites_media_dir", ""));

        const JsonValue* hist = root.get("search_history");
        if (hist && hist->type == JsonValue::Type::Array) {
            for (const auto& item : hist->arrVal) {
                if (item.type == JsonValue::Type::String) {
                    const std::string h = TrimCopy(item.strVal);
                    if (!h.empty() && std::find(cfg.searchHistory.begin(), cfg.searchHistory.end(), h) == cfg.searchHistory.end()) {
                        cfg.searchHistory.push_back(h);
                    }
                }
            }
        }
        return cfg;
    }

    bool RornoCore::saveConfig(const AppConfigData& cfg, std::string& outError) const {
        outError.clear();
        ensureDirectoryExists(m_storageDir);

        const std::string path = settingsFilePath();
        const std::string tmpPath = path + ".tmp";

        std::ostringstream js;
        js << "{\n"
            << "  \"api_key\": \"" << EscapeJsonString(TrimCopy(cfg.apiKey)) << "\",\n"
            << "  \"user_id\": \"" << EscapeJsonString(TrimCopy(cfg.userId)) << "\",\n"
            << "  \"last_query\": \"" << EscapeJsonString(TrimCopy(cfg.lastQuery).empty() ? "cat" : TrimCopy(cfg.lastQuery)) << "\",\n"
            << "  \"blacklist_raw\": \"" << EscapeJsonString(cfg.blacklistRaw) << "\",\n"
            << "  \"sort_mode\": \"" << EscapeJsonString(cfg.sortMode) << "\",\n"
            << "  \"allow_photo\": " << (cfg.allowPhoto ? "true" : "false") << ",\n"
            << "  \"allow_gif\": " << (cfg.allowGif ? "true" : "false") << ",\n"
            << "  \"allow_video\": " << (cfg.allowVideo ? "true" : "false") << ",\n"
            << "  \"allow_audio\": " << (cfg.allowAudio ? "true" : "false") << ",\n"
            << "  \"page_limit\": " << std::clamp(cfg.pageLimit, 1, 100) << ",\n"
            << "  \"timeout_seconds\": " << std::clamp(cfg.timeoutSeconds, 5, 300) << ",\n"
            << "  \"window_width\": " << std::clamp(cfg.windowWidth, 640, 7680) << ",\n"
            << "  \"window_height\": " << std::clamp(cfg.windowHeight, 480, 4320) << ",\n"
            << "  \"window_maximized\": " << (cfg.windowMaximized ? "true" : "false") << ",\n"
            << "  \"download_dir\": \"" << EscapeJsonString(TrimCopy(cfg.downloadDir)) << "\",\n"
            << "  \"favorites_media_dir\": \"" << EscapeJsonString(TrimCopy(cfg.favoritesMediaDir)) << "\",\n"
            << "  \"search_history\": [";

        for (size_t i = 0; i < cfg.searchHistory.size(); ++i) {
            if (i > 0) js << ", ";
            js << "\"" << EscapeJsonString(cfg.searchHistory[i]) << "\"";
        }
        js << "]\n}\n";

        std::ofstream ofs(ToWide(tmpPath), std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            outError = "Не удалось открыть settings.json для записи";
            return false;
        }
        const std::string data = js.str();
        ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
        ofs.close();

        if (!MoveFileExW(ToWide(tmpPath).c_str(), ToWide(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
            DeleteFileW(ToWide(tmpPath).c_str());
            outError = "Не удалось сохранить settings.json";
            return false;
        }
        return true;
    }

    void RornoCore::addHistoryEntry(AppConfigData& cfg, const std::string& query) {
        const std::string clean = TrimCopy(query);
        if (clean.empty()) return;
        cfg.searchHistory.erase(
            std::remove(cfg.searchHistory.begin(), cfg.searchHistory.end(), clean),
            cfg.searchHistory.end()
        );
        cfg.searchHistory.insert(cfg.searchHistory.begin(), clean);
        if (cfg.searchHistory.size() > 25) {
            cfg.searchHistory.resize(25);
        }
    }

    std::string RornoCore::buildMediaFileName(const PostItem& post) {
        std::string url = !post.fileUrl.empty() ? post.fileUrl : (!post.sampleUrl.empty() ? post.sampleUrl : post.previewUrl);
        std::string ext = ".jpg";
        const size_t qPos = url.find_first_of("?#");
        const std::string cleanUrl = (qPos == std::string::npos) ? url : url.substr(0, qPos);
        const size_t dot = cleanUrl.find_last_of('.');
        const size_t slash = cleanUrl.find_last_of('/');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash) && dot + 1 < cleanUrl.size()) {
            const std::string cand = ToLowerCopy(cleanUrl.substr(dot + 1));
            bool validExt = cand.size() >= 2 && cand.size() <= 5;
            for (char c : cand) {
                if (!std::isalnum(static_cast<unsigned char>(c))) {
                    validExt = false;
                    break;
                }
            }
            if (validExt) ext = "." + cand;
        }

        std::string idPart = TrimCopy(post.id);
        if (idPart.empty()) idPart = "media";
        for (char& c : idPart) {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') {
                c = '_';
            }
        }
        if (idPart.size() > 80) idPart.resize(80);
        return "rorno_" + idPart + ext;
    }

    bool RornoCore::savePostMedia(const PostItem& post,
        const std::string& destDirectory,
        int timeoutSeconds,
        std::string& outSavedPath,
        std::string& outError) const {
        outSavedPath.clear();
        outError.clear();

        std::string dir = TrimCopy(destDirectory);
        if (dir.empty()) {
            wchar_t dlBuf[MAX_PATH]{};
            if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, dlBuf))) {
                std::string docs = ToUtf8(dlBuf);
                if (!docs.empty() && docs.back() != '\\' && docs.back() != '/') docs.push_back('\\');
                dir = docs + "Rorno_Downloads";
            }
            else {
                std::string base = m_storageDir;
                if (!base.empty() && base.back() != '\\' && base.back() != '/') base.push_back('\\');
                dir = base + "Downloads";
            }
        }
        ensureDirectoryExists(dir);

        const std::string url = !post.fileUrl.empty() ? post.fileUrl : (!post.sampleUrl.empty() ? post.sampleUrl : post.previewUrl);
        if (url.empty()) {
            outError = "У поста отсутствует ссылка на медиафайл";
            return false;
        }

        std::string sep = (!dir.empty() && dir.back() != '\\' && dir.back() != '/') ? "\\" : "";
        const std::string targetPath = dir + sep + buildMediaFileName(post);
        if (!httpDownloadToFile(url, targetPath, timeoutSeconds, outError)) {
            return false;
        }
        outSavedPath = targetPath;
        return true;
    }

} // namespace rorno::native