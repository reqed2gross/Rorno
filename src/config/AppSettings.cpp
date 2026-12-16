
#include "config/AppSettings.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <type_traits>

namespace rorno::v2_4pc::config {

    namespace {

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

        AppSettings load_from_ini(const std::string& path)
        {
            AppSettings settings;

            std::ifstream in(path);

            if (!in.is_open()) {
                return settings;
            }

            std::string line;

            while (std::getline(in, line)) {
                const auto eq = line.find('=');

                if (eq == std::string::npos) {
                    continue;
                }

                const std::string key = line.substr(0, eq);
                const std::string val = line.substr(eq + 1);

                if (key == "last_query") {
                    settings.last_query = val;
                }
                else if (key == "lock_on_startup") {
                    settings.lock_on_startup =
                        (val == "1" || val == "true");
                }
                else if (key == "page_limit") {
                    try {
                        settings.page_limit = std::stoi(val);
                    }
                    catch (...) {
                        settings.page_limit = 40;
                    }
                }
                else if (key == "api_key") {
                    settings.api_key = val;
                }
                else if (key == "user_id") {
                    settings.user_id = val;
                }
            }

            return settings;
        }

        void save_to_ini(
            const AppSettings& settings,
            const std::string& path
        )
        {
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

            out << "last_query=" << settings.last_query << '\n';

            out << "lock_on_startup="
                << (settings.lock_on_startup ? 1 : 0)
                << '\n';

            out << "page_limit=" << settings.page_limit << '\n';

            out << "api_key=" << settings.api_key << '\n';

            out << "user_id=" << settings.user_id << '\n';
        }

    } // namespace

    AppSettings AppSettings::load()
    {
        AppSettings temp;

        return load_from_ini(temp.file_path());
    }

    void AppSettings::save() const
    {
        save_to_ini(*this, file_path());
    }

    void AppSettings::reset()
    {
        *this = AppSettings{};
    }

    std::string AppSettings::file_path() const
    {
        const auto appdata = get_appdata_path();

        if (appdata.empty()) {
            return "Rorno.ini";
        }

        return (
            appdata / "Rorno" / "settings.ini"
            ).string();
    }

    template<typename T>
    T AppSettings::get(const std::string& key) const
    {
        if constexpr (std::is_same_v<T, std::string>) {

            if (key == "last_query") {
                return last_query;
            }

            if (key == "api_key") {
                return api_key;
            }

            if (key == "user_id") {
                return user_id;
            }

        }
        else if constexpr (std::is_same_v<T, int>) {

            if (key == "page_limit") {
                return page_limit;
            }

            if (key == "window_width") {
                return window_width;
            }

            if (key == "window_height") {
                return window_height;
            }

        }
        else if constexpr (std::is_same_v<T, bool>) {

            if (key == "lock_on_startup") {
                return lock_on_startup;
            }

            if (key == "dark_mode") {
                return dark_mode;
            }
        }

        return T{};
    }

    template std::string AppSettings::get<std::string>(
        const std::string&
    ) const;

    template int AppSettings::get<int>(
        const std::string&
    ) const;

    template bool AppSettings::get<bool>(
        const std::string&
    ) const;

} // namespace rorno::v2_4pc::config
