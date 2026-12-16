#include "core/AppController.hpp"
#include "network/Rule34ApiClient.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

namespace rorno::v2_4pc::core {

    namespace {

        std::string ReadEnvOrEmpty(const char* name) {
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

    } // namespace

    std::vector<config::PostDescriptor> AppController::s_posts{};
    std::string AppController::s_last_error{};

    void AppController::load_credentials() {
        config::AppSettings settings = config::AppSettings::load();
        bool changed = false;

        if (settings.api_key.empty()) {
            const std::string envKey = ReadEnvOrEmpty("RORNO_API_KEY");
            if (!envKey.empty()) {
                settings.api_key = envKey;
                changed = true;
            }
        }
        if (settings.user_id.empty()) {
            const std::string envUserId = ReadEnvOrEmpty("RORNO_USER_ID");
            if (!envUserId.empty()) {
                settings.user_id = envUserId;
                changed = true;
            }
        }
        if (changed) {
            settings.save();
        }
    }

    void AppController::search(const std::string& query, int page) {
        s_last_error.clear();

        config::AppSettings settings = config::AppSettings::load();
        if (settings.api_key.empty()) {
            settings.api_key = ReadEnvOrEmpty("RORNO_API_KEY");
        }
        if (settings.user_id.empty()) {
            settings.user_id = ReadEnvOrEmpty("RORNO_USER_ID");
        }

        const std::string effectiveQuery = query.empty()
            ? (settings.last_query.empty() ? std::string("cat") : settings.last_query)
            : query;
        const int limit = settings.page_limit > 0 ? settings.page_limit : 20;

        network::FetchResult fetch = network::Rule34ApiClient::fetch_posts(effectiveQuery, std::max(0, page), limit);
        if (!fetch.ok) {
            s_last_error = fetch.error_text.empty() ? "Ошибка загрузки постов" : fetch.error_text;
            return;
        }

        s_posts = std::move(fetch.posts);

        settings.last_query = effectiveQuery;
        settings.save();
    }

    const std::vector<config::PostDescriptor>& AppController::posts() {
        return s_posts;
    }

    const std::string& AppController::last_error() {
        return s_last_error;
    }

} // namespace rorno::v2_4pc::core