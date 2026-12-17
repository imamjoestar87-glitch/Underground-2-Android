#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>

struct X86Context;

// the game's own settings, in the settings file through app::kGame.options
namespace game {

// the languages, saved by these codes: English, French, German, Italian, Spanish, Indonesian, Dutch, Swedish, Danish,
// Portuguese. The disc has the game's text in all of them but Indonesian and Portuguese, which src/game/language.cpp
// translates from the English
inline constexpr const char* kLanguages[] = {"int", "fra", "deu", "ita", "esp", "ind", "nld", "swe", "dan", "por"};
inline bool KnownLanguage(const std::string& code) {
    return std::find(std::begin(kLanguages), std::end(kLanguages), code) != std::end(kLanguages);
}

// SSAA renders at twice the height, the presenter averages it down
inline constexpr uint32_t kAaOff = 0, kAaFxaa = 1, kAaSsaa = 2;

struct Options {
    bool fps_counter = false;
    uint32_t fps_style = 1;     // the counter: 0 the rate alone, 1 the detailed panel (src/common/menu.cpp)
    uint32_t fps_position = 0;  // the counter's place, src/common/menu.cpp's kFpsPositionNames
    uint32_t fps_x = 0, fps_y = 0;  // CUSTOM's: the box's top left, ten thousandths of the screen (fps_place.h)
    bool fps_usage = true;      // the counter's CPU and GPU load
    bool fps_temps = true;      // the counter's CPU, GPU and battery temperatures
    uint32_t screen_filter = 0;  // the present's look: 0 none, 1 sharpen, 2 vivid, 3 scanlines, 4 CRT
    uint32_t anti_aliasing = 0;  // kAaOff, kAaFxaa or kAaSsaa
    uint32_t aspect_ratio = 0;  // the frame's shape in hundredths (133 is 4:3), 0 the whole screen; common/aspect.h
    bool hdr = false;  // HDR10 output, native/vulkan.cpp, where the display offers it
    bool bloom = true;  // GLOW: the bloom added over the frame (the lights' glow), src/game/effects.cpp skips it when off
    bool motion_blur = true;  // the speed and nitrous motion blur, src/game/effects.cpp skips it when off
    bool fog = true;    // the distance fog, native/vulkan.cpp draws without it when off
    bool rain = true;       // the falling rain and its drops on the screen, src/game/effects.cpp skips them when off
    bool particles = true;  // the particle effects (smoke, sparks, spray), src/game/effects.cpp spawns none when off but the world's markers
    bool road_reflections = true;  // the wet road's reflection, src/game/effects.cpp; native/vulkan.cpp binds black
    bool shader_preload = false;  // native/vulkan.cpp makes earlier runs' shaders and pipelines at the start
    bool vibration = true;  // the phone vibrates as a controller's motors would, while no controller is on port 0
    uint32_t audio_output = 0;  // audio::kOutputAuto, kOutputStereo, kOutputSurround or kOutputMono
    // cheats, src/game/game.cpp's ApplyCheats
    bool cheat_cash = false;  // the career's cash kept at its largest
    bool cheat_nitrous = false;  // the players' nitrous never runs out, src/game/nitrous.cpp
    bool cheat_ghost = false;  // cars pass through each other, src/game/ghost_cars.cpp
    bool cheat_drift = false;       // drift chain value boost (capped), src/game/drift_points.cpp
    bool cheat_freeze_timer = false;  // the countdown of a timed career event stands still
    bool cheat_unlock_all = false;  // every car, track and part unlocked while it is on (the game's own switch)
    bool cheat_drag_shift = false;  // the player shifts up at the shift light in drag races, src/game/drag_shift.cpp
    std::string language = "int";  // one of kLanguages
    std::map<std::string, std::string> keys;  // action id to key names, absent is the default
    std::map<std::string, std::string> pad;   // action id to a controller's input, absent is SDL's mapping
};
Options& Opt();
// the language setting as this run started, the language the game boots in
const std::string& BootLanguage();
bool LanguageAvailable(const std::string& code);  // src/game/game.cpp: the LANGUAGE row offers it
inline std::atomic<bool> g_focus_paused{false};  // the game thread waits while the app is in the background
inline std::atomic<uint32_t> g_focus_pauses{0};  // focus pauses ended so far
void WaitWhileUnfocused();  // native/game_host.cpp: game thread, before the present
bool Racing();    // src/game/game.cpp, any thread: the game flow is in a race (free roam too), not loading or the front end
void MusicFrame(X86Context& ctx);  // src/game/game.cpp: game thread, at each present
void ApplyCheats();                // src/game/game.cpp: game thread, at each present
void DragShiftFrame(X86Context& ctx);  // src/game/drag_shift.cpp: game thread, at each present
void EffectsFrame();                   // src/game/effects.cpp: game thread, at each present
// the road reflection's target data (virtual), views 4 and 5; src/game/effects.cpp, each present, for native/vulkan.cpp
inline std::atomic<uint32_t> g_road_reflection[2]{};
// src/game/android_options.cpp: game thread, at each present: our options rows redrawn once the UI applied a change
void OptionsFrame(X86Context& ctx);

}  // namespace game
