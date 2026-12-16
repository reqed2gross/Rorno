#include "animation/AnimationController.hpp"

namespace rorno::v2_4pc::animation {

std::chrono::steady_clock::time_point AnimationController::last_activity_time = std::chrono::steady_clock::now();

void AnimationController::update() {
    last_activity_time = std::chrono::steady_clock::now();
}

} // namespace rorno::v2_4pc::animation