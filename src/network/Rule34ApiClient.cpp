#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "network/Rule34ApiClient.hpp"
#include "media/MediaType.hpp"

#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace rorno::v2_4pc::network {

    namespace {

        std::string ReadEnvUtf8(const char* name) {
            if (!name || !*name) {
                return "";
            }
            char* buf = nullptr;
            size_t len = 0;
            if (_dupenv_s(&buf, &len, name) == 0 && buf != nullptr) {
                std::string out(buf);
                free(buf);
                return out;
            }
            return "";
        }

        std::wstring UrlEncode(const std::string& value) {
            static const wchar_t* hex = L"0123456789ABCDEF";
            std::wstring out;
            out.reserve(value.size() * 3);
            for (unsigned char c : value) {
                if ((c >= 'A' && c <= 'Z') ||
                    (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') ||
                    c == '-' || c == '_' || c == '.' || c == '~') {
                    out.push_back(static_cast<wchar_t>(c));
                }
                else if (c == ' ') {
                    out.append(L"%20");
                }
                else {
                    out.push_back(L'%');
                    out.push_back(hex[(c >> 4) & 0x0F]);
                    out.push_back(hex[c & 0x0F]);
                }
            }
            return out;
        }

        std::string UnescapeJsonString(const std::string& raw) {
            std::string out;
            out.reserve(raw.size());
            for (size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] == '\\' && i + 1 < raw.size()) {
                    const char n = raw[++i];
                    switch (n) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default: out.push_back(n); break;
                    }
                }
                else {
                    out.push_back(raw[i]);
                }
            }
            return out;
        }

        bool ExtractJsonStringField(const std::string& obj, const std::string& key, std::string& outVal) {
            const std::string needle = "\"" + key + "\"";
            size_t pos = obj.find(needle);
            while (pos != std::string::npos) {
                const size_t colon = obj.find(':', pos + needle.size());
                if (colon == std::string::npos) {
                    return false;
                }
                const size_t valStart = obj.find_first_not_of(" \t\r\n", colon + 1);
                if (valStart == std::string::npos) {
                    return false;
                }
                if (obj[valStart] == '"') {
                    size_t i = valStart + 1;
                    std::string acc;
                    while (i < obj.size()) {
                        if (obj[i] == '\\' && i + 1 < obj.size()) {
                            acc.push_back(obj[i]);
                            acc.push_back(obj[++i]);
                        }
                        else if (obj[i] == '"') {
                            outVal = UnescapeJsonString(acc);
                            return true;
                        }
                        else {
                            acc.push_back(obj[i]);
                        }
                        ++i;
                    }
                    return false;
                }
                if (obj.compare(valStart, 4, "null") == 0) {
                    outVal.clear();
                    return true;
                }
                pos = obj.find(needle, colon + 1);
            }
            return false;
        }

        int ExtractJsonIntField(const std::string& obj, const std::string& key, int fallback = 0) {
            const std::string needle = "\"" + key + "\"";
            const size_t pos = obj.find(needle);
            if (pos == std::string::npos) {
                return fallback;
            }
            const size_t colon = obj.find(':', pos + needle.size());
            if (colon == std::string::npos) {
                return fallback;
            }
            const size_t valStart = obj.find_first_not_of(" \t\r\n", colon + 1);
            if (valStart == std::string::npos) {
                return fallback;
            }
            if (obj[valStart] == '"') {
                const size_t endQuote = obj.find('"', valStart + 1);
                if (endQuote == std::string::npos) {
                    return fallback;
                }
                return std::atoi(obj.substr(valStart + 1, endQuote - (valStart + 1)).c_str());
            }
            return std::atoi(obj.c_str() + valStart);
        }

        std::vector<std::string> SplitTags(const std::string& tagsSpaceSeparated) {
            std::vector<std::string> tags;
            size_t start = 0;
            while (start < tagsSpaceSeparated.size()) {
                while (start < tagsSpaceSeparated.size() && std::isspace(static_cast<unsigned char>(tagsSpaceSeparated[start]))) {
                    ++start;
                }
                if (start >= tagsSpaceSeparated.size()) {
                    break;
                }
                size_t end = start;
                while (end < tagsSpaceSeparated.size() && !std::isspace(static_cast<unsigned char>(tagsSpaceSeparated[end]))) {
                    ++end;
                }
                tags.push_back(tagsSpaceSeparated.substr(start, end - start));
                start = end;
            }
            return tags;
        }

        bool HttpGetUtf8(
            const std::wstring& host,
            const std::wstring& path,
            int timeoutSeconds,
            std::string& outBody,
            std::string& outError)
        {
            HINTERNET hSession = WinHttpOpen(
                L"Rorno/2.4 (Windows)",
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0
            );
            if (!hSession) {
                outError = "WinHttpOpen failed";
                return false;
            }

            const int timeoutMs = std::max(5, timeoutSeconds) * 1000;
            WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

            HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
            if (!hConnect) {
                outError = "WinHttpConnect failed";
                WinHttpCloseHandle(hSession);
                return false;
            }

            HINTERNET hRequest = WinHttpOpenRequest(
                hConnect,
                L"GET",
                path.c_str(),
                nullptr,
                WINHTTP_NO_REFERER,
                WINHTTP_DEFAULT_ACCEPT_TYPES,
                WINHTTP_FLAG_SECURE
            );
            if (!hRequest) {
                outError = "WinHttpOpenRequest failed";
                WinHttpCloseHandle(hConnect);
                WinHttpCloseHandle(hSession);
                return false;
            }

            const BOOL sent = WinHttpSendRequest(
                hRequest,
                WINHTTP_NO_ADDITIONAL_HEADERS,
                0,
                WINHTTP_NO_REQUEST_DATA,
                0,
                0,
                0
            );
            if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
                outError = "WinHttpSendRequest/ReceiveResponse failed";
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

            outBody.clear();
            for (;;) {
                DWORD available = 0;
                if (!WinHttpQueryDataAvailable(hRequest, &available)) {
                    outError = "WinHttpQueryDataAvailable failed";
                    WinHttpCloseHandle(hRequest);
                    WinHttpCloseHandle(hConnect);
                    WinHttpCloseHandle(hSession);
                    return false;
                }
                if (available == 0) {
                    break;
                }
                std::vector<char> buf(available);
                DWORD readBytes = 0;
                if (!WinHttpReadData(hRequest, buf.data(), available, &readBytes)) {
                    outError = "WinHttpReadData failed";
                    WinHttpCloseHandle(hRequest);
                    WinHttpCloseHandle(hConnect);
                    WinHttpCloseHandle(hSession);
                    return false;
                }
                outBody.append(buf.data(), readBytes);
            }

            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);

            if (statusCode < 200 || statusCode >= 300) {
                outError = "HTTP status " + std::to_string(statusCode);
                return false;
            }
            return true;
        }

        std::vector<config::PostDescriptor> ParsePostsJsonArray(const std::string& json) {
            std::vector<config::PostDescriptor> result;
            const size_t arrStart = json.find('[');
            if (arrStart == std::string::npos) {
                return result;
            }

            int depth = 0;
            bool inString = false;
            bool escaped = false;
            size_t objStart = std::string::npos;

            for (size_t i = arrStart; i < json.size(); ++i) {
                const char c = json[i];
                if (inString) {
                    if (escaped) {
                        escaped = false;
                    }
                    else if (c == '\\') {
                        escaped = true;
                    }
                    else if (c == '"') {
                        inString = false;
                    }
                    continue;
                }

                if (c == '"') {
                    inString = true;
                }
                else if (c == '{') {
                    if (depth == 0) {
                        objStart = i;
                    }
                    ++depth;
                }
                else if (c == '}') {
                    --depth;
                    if (depth == 0 && objStart != std::string::npos) {
                        const std::string obj = json.substr(objStart, i - objStart + 1);
                        config::PostDescriptor post;
                        const int idNum = ExtractJsonIntField(obj, "id", 0);
                        post.id = idNum > 0 ? std::to_string(idNum) : "";
                        ExtractJsonStringField(obj, "id", post.id);
                        ExtractJsonStringField(obj, "file_url", post.file_url);
                        ExtractJsonStringField(obj, "preview_url", post.preview_url);
                        ExtractJsonStringField(obj, "sample_url", post.sample_url);
                        ExtractJsonStringField(obj, "md5", post.md5);
                        post.width = ExtractJsonIntField(obj, "width", 0);
                        post.height = ExtractJsonIntField(obj, "height", 0);
                        post.score = static_cast<double>(ExtractJsonIntField(obj, "score", 0));

                        std::string rawTags;
                        if (ExtractJsonStringField(obj, "tags", rawTags)) {
                            post.tags = SplitTags(rawTags);
                        }

                        const std::string& mediaSrc = !post.file_url.empty()
                            ? post.file_url
                            : (!post.sample_url.empty() ? post.sample_url : post.preview_url);
                        post.media_type = rorno::v2_4pc::media::detect_media_kind(mediaSrc);

                        if (!post.id.empty() || !post.file_url.empty() || !post.preview_url.empty()) {
                            result.push_back(std::move(post));
                        }
                        objStart = std::string::npos;
                    }
                }
            }

            return result;
        }

    } // namespace

    FetchResult Rule34ApiClient::fetch_posts(const std::string& query, int page, int limit) {
        FetchResult res;
        config::AppSettings settings = config::AppSettings::load();

        if (settings.api_key.empty()) {
            settings.api_key = ReadEnvUtf8("RORNO_API_KEY");
        }
        if (settings.user_id.empty()) {
            settings.user_id = ReadEnvUtf8("RORNO_USER_ID");
        }

        const int effectiveLimit = limit > 0 ? limit : (settings.page_limit > 0 ? settings.page_limit : 20);
        const int effectivePage = std::max(0, page);

        std::wstring path = L"/index.php?page=dapi&s=post&q=index&json=1"
            L"&pid=" + std::to_wstring(effectivePage) +
            L"&limit=" + std::to_wstring(effectiveLimit) +
            L"&tags=" + UrlEncode(query.empty() ? std::string("cat") : query);

        if (!settings.api_key.empty()) {
            path += L"&api_key=" + UrlEncode(settings.api_key);
        }
        if (!settings.user_id.empty()) {
            path += L"&user_id=" + UrlEncode(settings.user_id);
        }

        std::string body;
        std::string err;
        if (!HttpGetUtf8(L"api.rule34.xxx", path, settings.timeout_seconds, body, err)) {
            res.ok = false;
            res.error_text = err;
            return res;
        }

        res.posts = ParsePostsJsonArray(body);
        res.ok = true;
        return res;
    }

} // namespace rorno::v2_4pc::network