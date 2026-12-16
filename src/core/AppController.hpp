#pragma once
#include <string>
#include <vector>
#include "config/AppSettings.hpp"

namespace rorno::v2_4pc::core {

class AppController {
public:
    static void load_credentials();
    static void search(const std::string& query, int page = 0);
    static const std::vector<config::PostDescriptor>& posts();
    static const std::string& last_error();

private:
    static std::vector<config::PostDescriptor> s_posts;
    static std::string s_last_error;
};

} // namespace rorno::v2_4pc::core