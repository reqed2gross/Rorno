#include "input/HotkeysManager.hpp"
#include <windows.h>

namespace rorno::v2_4pc::input {

bool HotkeysManager::matches_playback_key(int vk_code, const std::string&) {
    return vk_code == VK_SPACE || vk_code == VK_LEFT || vk_code == VK_RIGHT || vk_code == VK_F5 || vk_code == VK_ESCAPE;
}

std::string HotkeysManager::help_section_text() {
    return "Space: Play/Pause | Left/Right: Prev/Next | F5: Refresh | Esc: Back/Close";
}

} // namespace rorno::v2_4pc::input