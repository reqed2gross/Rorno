#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rorno::native {

    enum class MediaKind {
        Image,
        Video,
        Gif,
        Audio,
        Unknown
    };

    struct PostItem {
        std::string id;
        std::string fileUrl;
        std::string previewUrl;
        std::string sampleUrl;
        std::string tags;
        std::string createdAt;
        int width = 0;
        int height = 0;
        int score = 0;
        long long viewCount = 0;
        bool isVideo = false;
        bool isGif = false;
        bool isAudio = false;

        MediaKind kind() const;
        std::string searchTypeKey() const;
        bool hasTag(const std::string& lowerTag) const;
    };

    struct AutocompleteSuggestion {
        std::string label;
        std::string value;
    };

    struct AppConfigData {
        std::string apiKey;
        std::string userId;
        std::string lastQuery = "cat";
        std::string blacklistRaw;
        std::string sortMode = "top"; // "top", "best", "viewed", "newest"
        bool allowPhoto = true;
        bool allowGif = true;
        bool allowVideo = true;
        bool allowAudio = true;
        int pageLimit = 40;
        int timeoutSeconds = 20;
        int windowWidth = 1280;
        int windowHeight = 800;
        bool windowMaximized = false;
        std::string downloadDir;
        std::string favoritesMediaDir;
        std::string storageDir;
        std::vector<std::string> searchHistory;
    };

    class RornoCore {
    public:
        explicit RornoCore(const std::string& storageDir = {});

        static std::string ensureDirectoryExists(const std::string& dirPath);
        std::string favoritesFilePath() const;
        std::string settingsFilePath() const;

        static std::string normalizeMediaUrl(const std::string& rawUrl);
        static MediaKind detectMediaKindFromUrl(const std::string& url);
        static std::string mediaKindToSearchType(MediaKind kind);

        static std::string sanitizeJsonPayload(const std::string& raw);
        static bool parsePostsJson(const std::string& rawPayload,
            std::vector<PostItem>& outPosts,
            std::string& outError);
        static bool parseAutocompleteJson(const std::string& rawPayload,
            std::vector<AutocompleteSuggestion>& outItems,
            std::string& outError);

        static bool httpGetUtf8(const std::string& url,
            int timeoutSeconds,
            std::string& outBody,
            int& outHttpStatus,
            std::string& outError);
        static bool httpDownloadToFile(const std::string& url,
            const std::string& targetPath,
            int timeoutSeconds,
            std::string& outError);

        bool fetchPosts(const std::string& tags,
            int page,
            int limit,
            const std::string& apiKey,
            const std::string& userId,
            int timeoutSeconds,
            std::vector<PostItem>& outPosts,
            std::string& outError) const;

        bool fetchTagSuggestions(const std::string& prefix,
            int timeoutSeconds,
            std::vector<AutocompleteSuggestion>& outSuggestions,
            std::string& outError) const;

        static std::vector<std::string> parseBlacklistTokens(const std::string& raw);
        static std::vector<PostItem> filterAndSortPosts(const std::vector<PostItem>& source,
            const std::vector<std::string>& blacklistTokens,
            bool allowPhoto,
            bool allowGif,
            bool allowVideo,
            bool allowAudio,
            const std::string& sortMode);

        bool isFavorite(const std::string& postId) const;
        size_t favoriteCount() const;
        std::vector<PostItem> favoritePosts() const;
        bool toggleFavoritePost(const PostItem& post, std::string& outError);
        bool setFavorite(const std::string& postId, bool fav, const PostItem* meta, std::string& outError);
        bool loadFavorites(std::string& outError);
        bool saveFavorites(std::string& outError) const;

        AppConfigData loadConfig() const;
        bool saveConfig(const AppConfigData& cfg, std::string& outError) const;
        static void addHistoryEntry(AppConfigData& cfg, const std::string& query);

        static std::string buildMediaFileName(const PostItem& post);
        bool savePostMedia(const PostItem& post,
            const std::string& destDirectory,
            int timeoutSeconds,
            std::string& outSavedPath,
            std::string& outError) const;

    private:
        std::string m_storageDir;
        std::vector<std::string> m_favoriteIds;
        std::vector<PostItem> m_favoriteMeta;
    };

} // namespace rorno::native