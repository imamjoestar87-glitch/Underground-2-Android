#pragma once
#include <atomic>

// SLOW MOTION, the touch controls' SLOW button (native/touch.cpp): the race's time runs at kSlowMoScale while on
// (src/game/timing.cpp), and the sound plays at the same rate (src/sound/mixer.cpp)
namespace game {

inline std::atomic<bool> g_slow_motion{false};
// the scale in use, on its way between 1 and kSlowMoScale: the game thread's to set, the audio thread reads it
inline std::atomic<float> g_time_scale{1.0f};
inline constexpr float kSlowMoScale = 0.3f;
inline constexpr float kSlowMoSteer = 1.6f;  // the steering angle in full slow motion, times the game's
inline constexpr float kSlowMoEase = 10.0f;  // a second: most of the way there in a quarter of one

}  // namespace game
