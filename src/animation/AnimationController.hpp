#pragma once
#include <chrono>

namespace rorno::v2_4pc::animation {

class AnimationController {
public:
    static std::chrono::steady_clock::time_point last_activity_time;
    static void update();
};

} // namespace rorno::v2_4pc::animation