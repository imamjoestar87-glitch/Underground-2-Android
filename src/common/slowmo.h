#pragma once
#include <atomic>

// SLOW MOTION, the touch controls' SLOW button (native/touch.cpp): the race's time runs at kSlowMoScale while on
// (src/game/timing.cpp)
namespace game {

inline std::atomic<bool> g_slow_motion{false};
inline constexpr float kSlowMoScale = 0.5f;

}  // namespace game
