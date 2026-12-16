#pragma once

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
        std::string theme = "obsidian"; // obsidian, nordic, violet, emerald, paper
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

} // namespace rorno::native