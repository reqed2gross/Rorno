#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <bcrypt.h>
#include <openssl/evp.h>

#include "cache/MediaCache.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace rorno::v2_4pc::cache {

    namespace {

        std::wstring ToHexLower(const unsigned char* data, size_t len) {
            static constexpr wchar_t kHex[] = L"0123456789abcdef";
            std::wstring out;
            out.reserve(len * 2);
            for (size_t i = 0; i < len; ++i) {
                const unsigned char b = data[i];
                out.push_back(kHex[(b >> 4) & 0x0F]);
                out.push_back(kHex[b & 0x0F]);
            }
            return out;
        }

        std::wstring Sha256HexWide(const std::wstring& input) {
            const int utf8Len = WideCharToMultiByte(
                CP_UTF8,
                0,
                input.c_str(),
                static_cast<int>(input.size()),
                nullptr,
                0,
                nullptr,
                nullptr
            );

            std::string utf8;
            if (utf8Len > 0) {
                utf8.resize(static_cast<size_t>(utf8Len));
                WideCharToMultiByte(
                    CP_UTF8,
                    0,
                    input.c_str(),
                    static_cast<int>(input.size()),
                    utf8.data(),
                    utf8Len,
                    nullptr,
                    nullptr
                );
            }

            std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
            unsigned int digestLen = 0;

            EVP_MD_CTX* ctx = EVP_MD_CTX_new();
            if (!ctx) {
                return L"";
            }

            bool ok = false;
            if (EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) == 1) {
                if (utf8.empty() || EVP_DigestUpdate(ctx, utf8.data(), utf8.size()) == 1) {
                    if (EVP_DigestFinal_ex(ctx, digest.data(), &digestLen) == 1) {
                        ok = true;
                    }
                }
            }

            EVP_MD_CTX_free(ctx);

            if (!ok) {
                return L"";
            }
            return ToHexLower(digest.data(), digestLen);
        }

        std::filesystem::path GetDefaultCacheDir() {
            wchar_t* localAppData = nullptr;
            size_t len = 0;
            if (_wdupenv_s(&localAppData, &len, L"LOCALAPPDATA") == 0 && localAppData != nullptr) {
                std::filesystem::path base(localAppData);
                free(localAppData);
                return base / L"Rorno" / L"MediaCache";
            }
            return std::filesystem::temp_directory_path() / L"Rorno" / L"MediaCache";
        }

    } // namespace

    MediaCache::MediaCache()
        : cacheDir_(GetDefaultCacheDir()), maxBytes_(512ULL * 1024ULL * 1024ULL) {
        std::error_code ec;
        std::filesystem::create_directories(cacheDir_, ec);
    }

    MediaCache::MediaCache(const std::filesystem::path& cacheDir, size_t maxBytes)
        : cacheDir_(cacheDir), maxBytes_(maxBytes) {
        std::error_code ec;
        std::filesystem::create_directories(cacheDir_, ec);
    }

    std::filesystem::path MediaCache::KeyToPath(const std::wstring& key) const {
        const std::wstring hash = Sha256HexWide(key);
        if (hash.empty()) {
            return cacheDir_ / L"invalid.bin";
        }
        return cacheDir_ / (hash + L".bin");
    }

    bool MediaCache::Contains(const std::wstring& key) const {
        std::error_code ec;
        return std::filesystem::exists(KeyToPath(key), ec);
    }

    bool MediaCache::Read(const std::wstring& key, std::vector<unsigned char>& outData) const {
        const std::filesystem::path filePath = KeyToPath(key);
        std::ifstream ifs(filePath, std::ios::binary | std::ios::ate);
        if (!ifs.is_open()) {
            return false;
        }

        const std::streamsize size = ifs.tellg();
        if (size <= 0) {
            outData.clear();
            return size == 0;
        }

        outData.resize(static_cast<size_t>(size));
        ifs.seekg(0, std::ios::beg);
        if (!ifs.read(reinterpret_cast<char*>(outData.data()), size)) {
            outData.clear();
            return false;
        }

        std::error_code ec;
        std::filesystem::last_write_time(filePath, std::filesystem::file_time_type::clock::now(), ec);
        return true;
    }

    bool MediaCache::Write(const std::wstring& key, const void* data, size_t size) {
        if (!data && size > 0) {
            return false;
        }

        std::error_code ec;
        std::filesystem::create_directories(cacheDir_, ec);

        const std::filesystem::path targetPath = KeyToPath(key);
        const std::filesystem::path tempPath = targetPath.wstring() + L".tmp";

        {
            std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
            if (!ofs.is_open()) {
                return false;
            }
            if (size > 0) {
                ofs.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
            }
            if (!ofs.good()) {
                ofs.close();
                std::filesystem::remove(tempPath, ec);
                return false;
            }
        }

        if (!MoveFileExW(
            tempPath.c_str(),
            targetPath.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(tempPath, ec);
            return false;
        }

        PruneIfNeeded();
        return true;
    }

    void MediaCache::Clear() {
        std::error_code ec;
        if (std::filesystem::exists(cacheDir_, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(cacheDir_, ec)) {
                if (entry.is_regular_file(ec)) {
                    std::filesystem::remove(entry.path(), ec);
                }
            }
        }
    }

    void MediaCache::PruneIfNeeded() {
        if (maxBytes_ == 0) {
            return;
        }

        struct EntryInfo {
            std::filesystem::path path;
            uintmax_t size = 0;
            std::filesystem::file_time_type writeTime{};
        };

        std::error_code ec;
        if (!std::filesystem::exists(cacheDir_, ec)) {
            return;
        }

        std::vector<EntryInfo> entries;
        uintmax_t totalSize = 0;

        for (const auto& dirEntry : std::filesystem::directory_iterator(cacheDir_, ec)) {
            if (!dirEntry.is_regular_file(ec)) {
                continue;
            }
            const uintmax_t sz = dirEntry.file_size(ec);
            const auto wt = dirEntry.last_write_time(ec);
            if (!ec) {
                entries.push_back(EntryInfo{ dirEntry.path(), sz, wt });
                totalSize += sz;
            }
        }

        if (totalSize <= maxBytes_) {
            return;
        }

        std::sort(entries.begin(), entries.end(), [](const EntryInfo& a, const EntryInfo& b) {
            return a.writeTime < b.writeTime;
            });

        for (const auto& item : entries) {
            if (totalSize <= maxBytes_) {
                break;
            }
            if (std::filesystem::remove(item.path, ec) && !ec) {
                totalSize = (item.size <= totalSize) ? (totalSize - item.size) : 0;
            }
        }
    }

} // namespace rorno::v2_4pc::cache