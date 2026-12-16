#pragma once
#include <string>
#include <vector>
#include "media/MediaType.hpp"

namespace rorno::v2_4pc::config {

enum class SortMode {
    Unknown,
    Popular,
    Newest,
    Oldest,
};

struct PostDescriptor {
    std::string id;
    std::string file_url;
    std::string preview_url;
    std::string sample_url;
    std::vector<std::string> tags;
    int rating = 0;
    double score = 0.0;
    std::string md5;
    int width = 0;
    int height = 0;
    int view_count = 0;
    media::MediaKind media_type = media::MediaKind::Unknown;
};

struct AppSettings {
    std::string last_query;
    std::string blacklist_raw;
    SortMode sort_mode = SortMode::Unknown;
    bool show_images = true;
    bool show_gifs = true;
    bool show_videos = true;
    int page_limit = 40;

    bool dark_mode = true;
    int background_r = 18, background_g = 18, background_b = 24;
    int accent_r = 120, accent_g = 120, accent_b = 255;
    std::string accent_color;
    double interface_scale = 1.0;

    std::string theme_name;
    std::string font_family;
    int font_size_pt = 10;

    std::string api_key;
    std::string user_id;
    int timeout_seconds = 30;

    bool cache_enabled = true;
    bool cache_previews = true;
    int max_cache_size_mb = 512;

    std::vector<std::string> blacklist;
    std::string download_dir;
    bool lock_on_startup = false;

    bool remember_window_size = true;
    int window_width = 1280, window_height = 800;
    bool window_maximized = false;

    static AppSettings load();
    void save() const;
    void reset();

    std::string file_path() const;

    template<typename T>
    T get(const std::string& key) const;
};

} // namespace rorno::v2_4pc::config