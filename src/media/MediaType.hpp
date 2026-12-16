#pragma once
#include <string>

namespace rorno::v2_4pc::media {

enum class MediaKind {
    Unknown,
    Image,
    Gif,
    Video,
};

MediaKind detect_media_kind(const std::string& url_or_ext);

} // namespace rorno::v2_4pc::media