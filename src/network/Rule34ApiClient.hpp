// Rule34ApiClient.hpp
#pragma once

#include <windows.h>
#include <winhttp.h>
#include <string>
#include <vector>
#include "config/AppSettings.hpp"

namespace rorno::v2_4pc::network {

    struct FetchResult {
        bool ok = false;
        std::string error_text;
        std::vector<config::PostDescriptor> posts;
    };

    class Rule34ApiClient {
    public:
        static FetchResult fetch_posts(const std::string& query, int page, int limit);
    };

} // namespace rorno::v2_4pc::network