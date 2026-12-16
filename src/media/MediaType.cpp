#include "media/MediaType.hpp"
#include <algorithm>
#include <cctype>

namespace rorno::v2_4pc::media {

MediaKind detect_media_kind(const std::string& url_or_ext) {
    std::string lower = url_or_ext;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    const auto qpos = lower.find('?');
    if (qpos != std::string::npos) {
        lower.erase(qpos);
    }

    auto ends_with = [&lower](const char* suffix) -> bool {
        const std::string s(suffix);
        return lower.size() >= s.size() &&
               lower.compare(lower.size() - s.size(), s.size(), s) == 0;
    };

    if (ends_with(".mp4") || ends_with(".webm") || ends_with(".mov")) {
        return MediaKind::Video;
    }
    if (ends_with(".gif")) {
        return MediaKind::Gif;
    }
    if (ends_with(".jpg") || ends_with(".jpeg") || ends_with(".png") || ends_with(".webp")) {
        return MediaKind::Image;
    }
    return MediaKind::Unknown;
}

} // namespace rorno::v2_4pc::media