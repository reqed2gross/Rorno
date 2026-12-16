#pragma once
#include <string>
#include <vector>
#include "config/AppSettings.hpp"

namespace rorno::v2_4pc::favorites {

class FavoritesManager {
public:
    static bool is_favorite(const std::string& post_id);
    static void set_favorite(const std::string& post_id, bool favorite);
    static void toggle_favorite(const std::string& post_id);
    static void toggle_favorite_post(config::PostDescriptor& post);
    static void set_post_meta(const std::string& post_id, const std::string& meta_key, const std::string& value);
    static std::vector<std::string> all_favorites();
    static std::vector<std::string> ids_missing_meta();
    static std::vector<config::PostDescriptor> favorite_posts();

    static void load();
    static void save();
    static std::string file_path();
};

} // namespace rorno::v2_4pc::favorites