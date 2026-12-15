// Need for Speed: Underground 2 (USA, title 4541005A) boots with the XDK it calls all on the host; no patch of its own
// code is needed for that.
//
// This file is the game layer the host calls at each present (src/d3d/d3d8.cpp's Swap) and from its touch and
// settings code. Add Underground 2's own hooks here: [[hook]] entries in config/game.toml, or X86_FUNC replacements of
// recompiled functions (X86_EXTERN_FUNC(__imp__sub_XXXXXXXX) is the original), with the address checked in this xbe.
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>

#include "app/app.h"
#include "common/fe_mouse.h"
#include "common/music.h"
#include "common/options.h"
#include "core/log.h"
#include "core/input.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace game {

// --- at each present, game thread -------------------------------------------------------------------------------

std::atomic<bool> g_replace_music{false};
std::atomic<uint32_t> g_music_level{0}, g_music_handle{0};
std::atomic<bool> g_own_banner{false};  // src/game/music.cpp lets the banner through only while this is set
input::Pad g_cinematic_pad{};
uint32_t g_cinematic_camera = 0;
float g_cinematic_position[3]{};
float g_cinematic_yaw = 0.0f, g_cinematic_pitch = 0.0f;

// the game's fonts are Latin-1
static std::string MusicLatin1(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        uint8_t c = uint8_t(text[i]);
        if (c < 0x80) {
            out += char(c);
        } else if ((c & 0xE0) == 0xC0 && i + 1 < text.size()) {
            uint32_t cp = (c & 0x1Fu) << 6 | (uint8_t(text[++i]) & 0x3Fu);
            out += cp < 0x100 ? char(cp) : '?';
        } else {
            while (i + 1 < text.size() && (uint8_t(text[i + 1]) & 0xC0) == 0x80) i++;
            out += '?';
        }
    }
    return out;
}

// text for the game, kept for good: one copy of each string
static uint32_t MusicText(const std::string& text) {
    static std::unordered_map<std::string, uint32_t> copies;
    uint32_t& va = copies[text];
    if (!va) {
        std::string latin = MusicLatin1(text);
        va = mem::AllocSystem(uint32_t(latin.size() + 1));
        if (va) std::memcpy(kernel::HostPtr(va), latin.c_str(), latin.size() + 1);
    }
    return va;
}

// A song's entry in EA Trax's table (0x3924C0, 16 bytes each: title, artist, album, genre), for the banner, 0xC6830 (its callers
// 0x88AAF, 0x88B95, 0x88C8F pass &table[song] as a new EA Trax song starts). One entry for each song, kept
static uint32_t MusicEntry(const music::Song& song) {
    static std::unordered_map<std::string, uint32_t> entries;
    uint32_t& va = entries[song.title + '\n' + song.artist + '\n' + song.album];
    if (!va) {
        va = mem::AllocSystem(16);
        if (va) {
            kernel::W32(va, MusicText(song.title));
            kernel::W32(va + 4, MusicText(song.artist));
            kernel::W32(va + 8, MusicText(song.album));
            kernel::W32(va + 12, MusicText(""));
        }
    }
    return va;
}

void MusicFrame(X86Context& ctx) {
    const Options& options = Opt();
    g_cinematic_pad = options.cinematic_mode ? input::Poll(0) : input::Pad{};
    uint32_t flow = kernel::R32(0x428E34);
    // Audio Options sliders: AOFEMusicVol then AOIGMusicVol (0xCE680); their callbacks
    // 0xB4940 / 0xB49F0 write these floats and pass the settings to 0x76A70.
    float level = kernel::G<float>(flow == 6 ? 0x406CF4 : 0x406CF0);
    if (!std::isfinite(level)) level = 0;
    // My Music starts at the main menu, not over the boot's logos, movies and memory card screens, and in a race once
    // its HUD is up, not over the loading screen and the opening camera
    static bool main_menu = false;
    main_menu |= FeOnPackage("UI_Main.fng");
    bool playing = main_menu && (flow == 3 || (flow == 6 && FeHudShown())) && !g_focus_paused;
    music::SetContext(playing, flow == 6, std::clamp(level, 0.0f, 1.0f));
    bool replace = music::HasSongs() && music::Source() == music::kMyMusic;
    uint32_t bus = kernel::R32(0x3E5AFC);
    bool changed = g_replace_music.exchange(replace) != replace;
    if (changed && g_music_handle.load() && bus && mem::IsCommitted(bus + 0x18) &&
        kernel::R32(bus + 0x18) == g_music_handle.load()) {
        // apply a source change immediately, even when the game's volume has not changed
        X86Context saved = ctx;
        kernel::CallGuest(ctx, 0x273C65, {g_music_handle.load(), 0xFFFFFFFFu, g_music_level.load()});
        ctx = saved;
    }
    // a My Music song began: its name on EA Trax's banner, as the game shows its own songs' (the game's own is held, music.cpp)
    music::Song song;
    if (replace && music::TakeStarted(&song)) {
        uint32_t entry = MusicEntry(song);
        if (entry) {
            X86Context saved = ctx;
            g_own_banner = true;
            kernel::CallGuest(ctx, 0xC6830, {entry});
            g_own_banner = false;
            ctx = saved;
        }
    }
}

// GameFlowManager's state (0x428E34, the object at 0x428E10): GAMEFLOW_STATE_* in the order of their names at
// 0x359BD4, 3 the front end, 6 racing (set by BeginGameFlowRacing, 0x182206), loading between; the frame's own
// present (0x0AEDA1) reads it too. The touch screen's race controls show while it is 6
constexpr uint32_t kGameFlowState = 0x428E34, kGameFlowRacing = 6;
bool Racing() { return kernel::R32(kGameFlowState) == kGameFlowRacing; }

// Cheats, at each present on the game thread. MAX CASH: the career's cash is the int at 0x405364 (the profile's working
// copy): the shop's buy (0x12E5C0, 0x15C0C0) takes the price off it, clamped at 0, the affordability checks (0x163691,
// 0x173048, ...) compare against it and the screens print it (0xC3D31). Only the front end and a race (the flow's
// states 3 and 6) have a profile loaded
constexpr uint32_t kCareerCash = 0x405364, kMaxCash = 9999999;
// UNLOCK ALL: the byte at 0x3FBCB4 is EA's unlock-all switch (UnlockAllThings on the PC), 0 on the disc and written
// nowhere: each unlock check (0x112FC0, 0x121F40, 0x136FE0, 0x137060, 0x1370F0, 0x140C60, 0x140CD0, 0x147D35, the car
// lot 0x13CBFF, 0x13CCC8, the parts 0x16A19C, the new game 0x154A1F, ...) answers unlocked while it is set. Nothing of
// it is saved: off again, the game's own unlocks come back
constexpr uint32_t kUnlockAll = 0x3FBCB4;

void ApplyCheats() {
    const Options& o = Opt();
    uint32_t flow = kernel::R32(kGameFlowState);
    if (o.cheat_cash && (flow == 3 || flow == kGameFlowRacing) && mem::IsCommitted(kCareerCash) &&
        kernel::R32(kCareerCash) != kMaxCash)
        kernel::W32(kCareerCash, kMaxCash);
    static bool unlocked = false;  // set by us, to put back when the cheat goes off
    if (o.cheat_unlock_all) {
        kernel::G<uint8_t>(kUnlockAll) = 1;
        unlocked = true;
    } else if (unlocked) {
        kernel::G<uint8_t>(kUnlockAll) = 0;
        unlocked = false;
    }
}

// Free Roam camera override. XBE evidence: view 0 active flag +8, camera pointer +0x40;
// camera update 0x55C80 stores a homogeneous eye position at camera+0x60 (w=1), and
// projection reads the 16-bit FOV at camera+0xC4. Direction/up at +0x40/+0x50 remain
// a working interpretation and must be checked in a live game session.
void CinematicCameraUpdate(uint32_t camera) {
    const Options& options = Opt();
    const bool free_roam = kernel::R32(0x428E34) == 6 &&
                           mem::IsCommitted(0x3CC470) && kernel::R32(0x3CC470) == 0;
    if (!options.cinematic_mode || !free_roam || !mem::IsCommitted(0x3F5AC0 + 0x48)) {
        g_cinematic_camera = 0;
        return;
    }
    if (!kernel::G<uint8_t>(0x3F5AC0 + 8)) { g_cinematic_camera = 0; return; }
    const uint32_t active_camera = kernel::R32(0x3F5AC0 + 0x40);
    if (!camera || camera != active_camera || !mem::IsCommitted(camera + 0xC8)) return;
    if (g_cinematic_camera != camera) {
        g_cinematic_camera = camera;
        float fx = kernel::G<float>(camera + 0x40), fy = kernel::G<float>(camera + 0x44), fz = kernel::G<float>(camera + 0x48);
        const float length = std::sqrt(fx * fx + fy * fy + fz * fz);
        if (std::isfinite(length) && length > 0.001f) {
            fx /= length; fy /= length; fz /= length;
            g_cinematic_yaw = std::atan2(fx, fz);
            g_cinematic_pitch = std::asin(std::clamp(fy, -1.0f, 1.0f));
        } else { g_cinematic_yaw = 0.0f; g_cinematic_pitch = 0.0f; }
        for (int i = 0; i < 3; i++) {
            const float p = kernel::G<float>(camera + 0x60 + uint32_t(i) * 4);
            g_cinematic_position[i] = std::isfinite(p) ? p : 0.0f;
        }
    }
    float dt = kernel::G<float>(camera + 0x274);
    if (!std::isfinite(dt) || dt <= 0.0f || dt > 0.1f) dt = 1.0f / 60.0f;
    const input::Pad& pad = g_cinematic_pad;
    if (pad.connected) {
        constexpr float kAxis = 1.0f / 32767.0f;
        const float lx = std::clamp(float(pad.lx) * kAxis, -1.0f, 1.0f);
        const float ly = std::clamp(float(pad.ly) * kAxis, -1.0f, 1.0f);
        const float rx = std::clamp(float(pad.rx) * kAxis, -1.0f, 1.0f);
        const float ry = std::clamp(float(pad.ry) * kAxis, -1.0f, 1.0f);
        g_cinematic_yaw += rx * 1.8f * dt;
        g_cinematic_pitch = std::clamp(g_cinematic_pitch + ry * 1.35f * dt, -1.48f, 1.48f);
        const float sy = std::sin(g_cinematic_yaw), cy = std::cos(g_cinematic_yaw);
        const float sp = std::sin(g_cinematic_pitch), cp = std::cos(g_cinematic_pitch);
        const float fx = sy * cp, fy = sp, fz = cy * cp;
        const float right_x = cy, right_z = -sy;
        float vertical = (pad.buttons & (1u << 0) ? 1.0f : 0.0f) - (pad.buttons & (1u << 1) ? 1.0f : 0.0f);
        vertical += (float(pad.analog[7]) - float(pad.analog[6])) / 255.0f;
        const float speed = (pad.analog[7] > 200 ? 30.0f : 12.0f) * dt;
        g_cinematic_position[0] += (fx * ly + right_x * lx) * speed;
        g_cinematic_position[1] += (fy * ly + vertical) * speed;
        g_cinematic_position[2] += (fz * ly + right_z * lx) * speed;
        kernel::G<float>(camera + 0x40) = fx;
        kernel::G<float>(camera + 0x44) = fy;
        kernel::G<float>(camera + 0x48) = fz;
        kernel::G<float>(camera + 0x4C) = 0.0f;
        kernel::G<float>(camera + 0x50) = -sy * sp;
        kernel::G<float>(camera + 0x54) = cp;
        kernel::G<float>(camera + 0x58) = -cy * sp;
        kernel::G<float>(camera + 0x5C) = 0.0f;
    }
    for (int i = 0; i < 3; i++) kernel::G<float>(camera + 0x60 + uint32_t(i) * 4) = g_cinematic_position[i];
    kernel::G<float>(camera + 0x6C) = 1.0f;
}
// every language of the disc is offered (src/game/language.cpp picks the game's), and Indonesian, which translates the
// host's own panels and, from language.cpp, the game's text
bool LanguageAvailable(const std::string& code) { return KnownLanguage(code); }

}  // namespace game

using namespace game;
X86_EXTERN_FUNC(__imp__sub_00055C80);
X86_FUNC(sub_00055C80) {
    const uint32_t camera = ctx.ecx;
    __imp__sub_00055C80(ctx, base);
    game::CinematicCameraUpdate(camera);
}

namespace app {

// the console's XC_LANGUAGE the game reads at boot: English, for Indonesian too, which the disc lacks
uint32_t ConsoleLanguage() { return 1; }

}  // namespace app
