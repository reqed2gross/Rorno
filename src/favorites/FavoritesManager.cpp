
#include "favorites/FavoritesManager.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace rorno::v2_4pc::favorites {

    namespace {

        std::vector<std::string> g_favorite_ids;

        std::filesystem::path get_appdata_path()
        {
            char* appdata = nullptr;
            size_t appdata_size = 0;

            const errno_t result = _dupenv_s(
                &appdata,
                &appdata_size,
                "APPDATA"
            );

            if (result != 0 || appdata == nullptr || appdata[0] == '\0') {
                std::free(appdata);
                return {};
            }

            std::filesystem::path path(appdata);

            std::free(appdata);

            return path;
        }

    } // namespace

    std::string FavoritesManager::file_path()
    {
        const auto appdata = get_appdata_path();

        if (appdata.empty()) {
            return "favorites.json";
        }

        return (
            appdata / "Rorno" / "favorites.json"
            ).string();
    }

    void FavoritesManager::load()
    {
        g_favorite_ids.clear();

        std::ifstream in(file_path());

        if (!in.is_open()) {
            return;
        }

        std::string line;

        while (std::getline(in, line)) {
            if (!line.empty()) {
                if (std::find(
                    g_favorite_ids.begin(),
                    g_favorite_ids.end(),
                    line
                ) == g_favorite_ids.end()) {
                    g_favorite_ids.push_back(line);
                }
            }
        }
    }

    void FavoritesManager::save()
    {
        const std::string path = file_path();

        std::error_code ec;

        const auto parent =
            std::filesystem::path(path).parent_path();

        if (!parent.empty()) {
            std::filesystem::create_directories(parent, ec);

            if (ec) {
                return;
            }
        }

        std::ofstream out(path, std::ios::trunc);

        if (!out.is_open()) {
            return;
        }

        for (const auto& id : g_favorite_ids) {
            out << id << '\n';
        }
    }

    bool FavoritesManager::is_favorite(
        const std::string& post_id
    )
    {
        return std::find(
            g_favorite_ids.begin(),
            g_favorite_ids.end(),
            post_id
        ) != g_favorite_ids.end();
    }

    void FavoritesManager::set_favorite(
        const std::string& post_id,
        bool favorite
    )
    {
        if (post_id.empty()) {
            return;
        }

        const auto it = std::find(
            g_favorite_ids.begin(),
            g_favorite_ids.end(),
            post_id
        );

        if (favorite) {

            if (it == g_favorite_ids.end()) {
                g_favorite_ids.push_back(post_id);
            }

        }
        else {

            if (it != g_favorite_ids.end()) {
                g_favorite_ids.erase(it);
            }
        }

        save();
    }

    void FavoritesManager::toggle_favorite(
        const std::string& post_id
    )
    {
        set_favorite(post_id, !is_favorite(post_id));
    }

    void FavoritesManager::toggle_favorite_post(
        config::PostDescriptor& post
    )
    {
        toggle_favorite(post.id);
    }

    void FavoritesManager::set_post_meta(
        const std::string&,
        const std::string&,
        const std::string&
    )
    {}

    std::vector<std::string> FavoritesManager::all_favorites()
    {
        return g_favorite_ids;
    }

    std::vector<std::string> FavoritesManager::ids_missing_meta()
    {
        return {};
    }

    std::vector<config::PostDescriptor>
        FavoritesManager::favorite_posts()
    {
        return {};
    }

} // namespace rorno::v2_4pc::favorites
