#pragma once
#include <string>

namespace rorno::v2_4pc::input {

class HotkeysManager {
public:
    static bool matches_playback_key(int vk_code, const std::string& layout);
    static std::string help_section_text();
};

} // namespace rorno::v2_4pc::input