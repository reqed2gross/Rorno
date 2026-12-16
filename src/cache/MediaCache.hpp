#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace rorno::v2_4pc::cache {

    class MediaCache {
    public:
        MediaCache();
        MediaCache(const std::filesystem::path& cacheDir, size_t maxBytes);

        [[nodiscard]] bool Contains(const std::wstring& key) const;
        [[nodiscard]] bool Read(const std::wstring& key, std::vector<unsigned char>& outData) const;
        [[nodiscard]] bool Write(const std::wstring& key, const void* data, size_t size);
        void Clear();

    private:
        [[nodiscard]] std::filesystem::path KeyToPath(const std::wstring& key) const;
        void PruneIfNeeded();

        std::filesystem::path cacheDir_;
        size_t maxBytes_ = 512ULL * 1024ULL * 1024ULL;
    };

} // namespace rorno::v2_4pc::cache