// CINEMATIC MODE: a photo mode from the pause menu of a race. The race is paused already there, and the world is still
// drawn behind the menu each frame; this hides the menu and HUD and flies the camera freely about the car. Ported from
// Most Wanted's, with this image's addresses (found in this xbe, USA default.xbe SHA-1 428b5a70...):
//
// - the frame's render is 0x0AEA90 (the views' loop over the table below, then "World Render" and "Front End
//   Foreground"), called once a frame by the main loop 0x18A6A0 after the frame's dt (0x1890C0); Most Wanted's 0x0D8720
// - Camera::SetCameraMatrix is 0x055C80 (thiscall: the camera; the matrix, dt; ret 8). It copies the current key
//   (0xD0 bytes, 0x34 dwords, not Most Wanted's 0xE0) to the previous one at +0xD0, sets the matrix, position,
//   direction (+0x50) and target (+0x60 = position + direction * [+0xB0]) and the keys' velocities (+0x1E0 to +0x264,
//   the elapsed time at +0x274) over dt. Written into the camera's memory instead the velocities would stay the old
//   camera's. It does nothing while the dword 0x3E44B0 is set (a debug switch the game never writes)
// - the views: 0x3F5AC0 + n * 0x70 (n 0 to 0x15), the type at +4, the active byte at +8, its Camera at +0x40. The
//   projection 0x0A33F0 reads that camera's field of view (16 bit angle at +0xC4), as Most Wanted's. View 1 is the
//   player's, 3 the rear view mirror (its active byte 0x3F5C18 is read by the frame)
// - FEng, the menus and the HUD, draws in 0x144260 and 0x1442A0 only while the dword 0x3A2728 is set (read at those two
//   and by the update at 0x16D363, written nowhere): zero around the frame's render it hides them
// - game flow 0x428E34: 6 racing, which a pause keeps
//
// The camera key as in Most Wanted's (measured there, the offsets here read in this image's SetCameraMatrix and
// projection): +0x00 the world to view matrix, row vectors: column 0 the right axis, 1 the down axis, 2 forward; row 3
// -P . axes; +0x40 position, +0x50 direction, +0x60 target, +0x70 to +0xAF the shake's noise frequencies and
// amplitudes, +0xB0 the target distance, +0xBC and +0xC0 the near and far planes, +0xC4 the horizontal field of view.
// World up is taken as +Z, units metres, as there.
//
// Not found in this image: a precull (Most Wanted's per cell visible set): none is switched here, so a far camera may
// show what the game would cull from the car's place; LIVE (the race running under the camera), TAKE PHOTO and SAVE
// VIDEO (they need the host's video encoder, which this repo does not have yet). The pad is the camera's, as there: the
// game sees none, and none until it is let go after leaving, so the B that leaves is not the menu's too.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <imgui.h>

#include "common/aspect.h"
#include "common/capture.h"
#include "common/cinematic.h"
#include "common/menu.h"
#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "common/translations.h"
#include "core/input.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace game {

namespace {

constexpr uint32_t kViews = 0x3F5AC0, kViewSize = 0x70, kPlayerView = 1, kMirrorView = 3;
constexpr uint32_t kViewCamera = 0x40, kViewActive = 0x8;
constexpr uint32_t kCamPosition = 0x40, kCamTarget = 0x60, kCamNoise = 0x70, kCamNoiseEnd = 0xB0, kCamFov = 0xC4;
// the current and previous keys, the velocities and the elapsed time (+0x274) SetCameraMatrix writes: saved, given back
constexpr uint32_t kCamSaved = 0x280;
constexpr uint32_t kSetCameraMatrix = 0x55C80;
constexpr uint32_t kDrawFEng = 0x3A2728;

struct Vec {
    float x = 0, y = 0, z = 0;
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec Cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(Vec a) { return std::sqrt(Dot(a, a)); }
Vec Normal(Vec a) {
    float l = Length(a);
    return l > 1e-6f ? a * (1.0f / l) : Vec{1, 0, 0};
}

constexpr float kPi = 3.14159265f;
constexpr float kFovUnit = 65536.0f / 360.0f;  // the field of view as the Camera keeps it: 65536 a whole turn
constexpr float kFovMin = 8.0f, kFovMax = 110.0f;
// how far from the car the camera may go (the world is streamed about it), and not under its road
constexpr float kRange = 25.0f, kAboveCar = -0.35f;
constexpr float kPitchLimit = 88.0f * kPi / 180.0f, kRollLimit = 60.0f * kPi / 180.0f;
constexpr float kMoveSpeed = 7.0f, kFastScale = 4.0f, kLookSpeed = 110.0f, kZoomSpeed = 40.0f, kRollSpeed = 45.0f;
constexpr float kMoveEase = 6.0f, kLookEase = 10.0f, kZoomEase = 8.0f;
constexpr float kDeadZone = 0.16f;

struct Fly {
    Vec pos;
    float yaw = 0, pitch = 0, roll = 0, fov = 70;
    Vec vel;
    float yaw_rate = 0, pitch_rate = 0, roll_rate = 0, fov_rate = 0;
};

std::mutex g_lock;  // g_pad, between the pad filter's thread and the game thread
std::atomic<bool> g_request{false};
std::atomic<bool> g_active{false};
std::atomic<bool> g_drain{false};  // left: the game sees no pad until all of it is let go
std::atomic<double> g_drain_until{0};
uint32_t g_camera = 0;
uint8_t g_saved[kCamSaved];
uint32_t g_matrix = 0;
Fly g_start, g_fly;
Vec g_origin;
input::Pad g_pad;
uint16_t g_prev_buttons = 0;
uint8_t g_prev_analog[8] = {};
bool g_first_pad = true;
std::chrono::steady_clock::time_point g_last;

// the menu: D-pad up and down pick an item, A does it, B closes it (hidden, B leaves); a click or touch does it too
enum Item { kAddKey, kUndoKey, kClearKeys, kPlayPath, kSaveVideo, kPathSpeed, kResetCamera, kPhoto, kHideMenu, kExit, kItems };
std::atomic<bool> g_menu{true};
std::atomic<int> g_sel{kAddKey};
std::atomic<int> g_tap{-1};  // an item clicked; with kTapLeft or kTapRight, the speed's arrows
constexpr int kTapLeft = 0x100, kTapRight = 0x200;
std::atomic<float> g_menu_rect[4] = {0, 0, 0, 0};
constexpr float kSpeeds[] = {0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f};
std::atomic<bool> g_recording{false};  // the path plays a fixed step a frame into a video
constexpr float kRecFps = 30.0f;

// keyframes: the menu adds the camera as it is, takes the last back or all of them, and plays them as one path
struct Key {
    Vec pos;
    float yaw = 0, pitch = 0, roll = 0, fov = 70;
};
constexpr float kPathMetres = 6.0f, kPathTurn = 50.0f * kPi / 180.0f, kSegmentMin = 0.8f;
std::vector<Key> g_keys;
std::vector<float> g_segments;
std::atomic<int> g_key_count{0};
std::atomic<bool> g_playing{false};
float g_play_t = 0;
std::atomic<float> g_play_speed{1};

double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

float F(uint32_t va) { return kernel::G<float>(va); }
Vec V(uint32_t va) { return {F(va), F(va + 4), F(va + 8)}; }
void SetF(uint32_t va, float f) { kernel::G<float>(va) = f; }
void SetV(uint32_t va, Vec v, float w) {
    SetF(va, v.x);
    SetF(va + 4, v.y);
    SetF(va + 8, v.z);
    SetF(va + 12, w);
}

uint32_t PlayerCamera() {
    uint32_t view = kViews + kPlayerView * kViewSize;
    if (!mem::IsCommitted(view + kViewCamera + 3)) return 0;
    uint32_t cam = kernel::R32(view + kViewCamera);
    return cam && mem::IsCommitted(cam) && mem::IsCommitted(cam + kCamSaved - 1) ? cam : 0;
}

float Stick(int16_t v) {
    float f = std::clamp(float(v) / 32767.0f, -1.0f, 1.0f);
    float a = std::fabs(f);
    if (a < kDeadZone) return 0;
    a = (a - kDeadZone) / (1 - kDeadZone);
    return std::copysign(a * a, f);
}
float Trigger(uint8_t v) { return v > 24 ? float(v - 24) / 231.0f : 0.0f; }

// the camera's axes: forward from the yaw and pitch, right level with the ground, then the roll about forward
void Axes(const Fly& f, Vec& right, Vec& down, Vec& fwd) {
    float cp = std::cos(f.pitch);
    fwd = {cp * std::cos(f.yaw), cp * std::sin(f.yaw), std::sin(f.pitch)};
    Vec r0 = Normal(Cross(fwd, {0, 0, 1}));
    Vec u0 = Cross(r0, fwd);
    float cr = std::cos(f.roll), sr = std::sin(f.roll);
    right = r0 * cr + u0 * sr;
    Vec up = u0 * cr - r0 * sr;
    down = up * -1.0f;
}

// the fly's world to view matrix handed to the game's SetCameraMatrix, as a camera mover hands its own
void WriteCamera(X86Context& ctx, uint32_t cam, const Fly& f, float dt) {
    if (!g_matrix) g_matrix = mem::AllocSystem(64);
    if (!g_matrix) return;
    Vec r, d, fw;
    Axes(f, r, d, fw);
    const Vec cols[3] = {r, d, fw};
    for (int row = 0; row < 3; row++) {
        for (int col = 0; col < 3; col++) {
            const Vec& c = cols[col];
            SetF(g_matrix + uint32_t(row * 16 + col * 4), row == 0 ? c.x : row == 1 ? c.y : c.z);
        }
        SetF(g_matrix + uint32_t(row * 16 + 12), 0);
    }
    SetF(g_matrix + 0x30, -Dot(f.pos, r));
    SetF(g_matrix + 0x34, -Dot(f.pos, d));
    SetF(g_matrix + 0x38, -Dot(f.pos, fw));
    SetF(g_matrix + 0x3C, 1);
    // no shake (its amplitudes) and the zoom, in the current key it keeps
    for (uint32_t o = kCamNoise + 0x10; o < kCamNoiseEnd; o += 0x20) SetV(cam + o, {}, 0);
    kernel::G<uint16_t>(cam + kCamFov) = uint16_t(std::lround(f.fov * kFovUnit));
    float step = std::max(dt, 1.0f / 240);
    uint32_t bits;
    std::memcpy(&bits, &step, 4);
    uint32_t ecx = ctx.ecx;
    ctx.ecx = cam;
    kernel::CallGuest(ctx, kSetCameraMatrix, {g_matrix, bits});
    ctx.ecx = ecx;
}

// the game's camera as a Fly: forward is the direction, the roll measured from the level right axis
Fly ReadCamera(uint32_t cam) {
    Fly f;
    f.pos = V(cam + kCamPosition);
    Vec fw = Normal({F(cam + 8), F(cam + 0x18), F(cam + 0x28)});
    f.yaw = std::atan2(fw.y, fw.x);
    f.pitch = std::asin(std::clamp(fw.z, -1.0f, 1.0f));
    Vec r0 = Normal(Cross(fw, {0, 0, 1}));
    Vec u0 = Cross(r0, fw);
    Vec right = Normal({F(cam), F(cam + 0x10), F(cam + 0x20)});
    f.roll = std::atan2(Dot(right, u0), Dot(right, r0));
    f.fov = std::clamp(float(kernel::G<uint16_t>(cam + kCamFov)) / kFovUnit, kFovMin, kFovMax);
    return f;
}

float Ease(float cur, float want, float rate, float dt) { return cur + (want - cur) * (1 - std::exp(-rate * dt)); }

// ---- the keyframes' path: a Catmull-Rom curve through them, eased in and out over the whole of it

Key KeyOf(const Fly& f) { return {f.pos, f.yaw, f.pitch, f.roll, f.fov}; }

float CatmullRom(float a, float b, float c, float d, float s) {
    return 0.5f * (2 * b + (c - a) * s + (2 * a - 5 * b + 4 * c - d) * s * s + (3 * b - a - 3 * c + d) * s * s * s);
}

float PathSeconds() {
    float t = 0;
    for (float d : g_segments) t += d;
    return t;
}

// the segments' times, from how far each moves and turns; a key's yaw within half a turn of the one before
void PreparePath() {
    for (size_t i = 1; i < g_keys.size(); i++) {
        float& y = g_keys[i].yaw;
        while (y - g_keys[i - 1].yaw > kPi) y -= 2 * kPi;
        while (y - g_keys[i - 1].yaw < -kPi) y += 2 * kPi;
    }
    g_segments.clear();
    for (size_t i = 0; i + 1 < g_keys.size(); i++) {
        const Key &a = g_keys[i], &b = g_keys[i + 1];
        float turn = std::max({std::fabs(b.yaw - a.yaw), std::fabs(b.pitch - a.pitch), std::fabs(b.roll - a.roll)});
        g_segments.push_back(std::max({kSegmentMin, Length(b.pos - a.pos) / kPathMetres, turn / kPathTurn}));
    }
}

Key PathAt(float t) {
    float total = PathSeconds();
    float x = total > 0 ? std::clamp(t / total, 0.0f, 1.0f) : 1.0f;
    float u = (0.5f - 0.5f * std::cos(kPi * x)) * total;  // eased: it starts and stops gently
    size_t i = 0;
    while (i + 1 < g_segments.size() && u > g_segments[i]) u -= g_segments[i++];
    float s = g_segments.empty() ? 0.0f : std::clamp(u / g_segments[i], 0.0f, 1.0f);
    size_t n = g_keys.size();
    const Key &k0 = g_keys[i ? i - 1 : 0], &k1 = g_keys[i], &k2 = g_keys[std::min(i + 1, n - 1)],
              &k3 = g_keys[std::min(i + 2, n - 1)];
    auto cr = [s](float a, float b, float c, float d) { return CatmullRom(a, b, c, d, s); };
    Key k;
    k.pos = {cr(k0.pos.x, k1.pos.x, k2.pos.x, k3.pos.x), cr(k0.pos.y, k1.pos.y, k2.pos.y, k3.pos.y),
             cr(k0.pos.z, k1.pos.z, k2.pos.z, k3.pos.z)};
    k.yaw = cr(k0.yaw, k1.yaw, k2.yaw, k3.yaw);
    k.pitch = std::clamp(cr(k0.pitch, k1.pitch, k2.pitch, k3.pitch), -kPitchLimit, kPitchLimit);
    k.roll = std::clamp(cr(k0.roll, k1.roll, k2.roll, k3.roll), -kRollLimit, kRollLimit);
    k.fov = std::clamp(cr(k0.fov, k1.fov, k2.fov, k3.fov), kFovMin, kFovMax);
    return k;
}

void SetFly(const Key& k) {
    g_fly.pos = k.pos;
    g_fly.yaw = k.yaw;
    g_fly.pitch = k.pitch;
    g_fly.roll = k.roll;
    g_fly.fov = k.fov;
    g_fly.vel = {};
    g_fly.yaw_rate = g_fly.pitch_rate = g_fly.roll_rate = g_fly.fov_rate = 0;
}

void Enter() {
    uint32_t cam = PlayerCamera();
    if (!cam || !Racing()) {
        LOGR("cinematic: not entered, camera %08X racing %d", cam, Racing());
        return;
    }
    std::lock_guard lock(g_lock);
    g_camera = cam;
    std::memcpy(g_saved, kernel::HostPtr(cam), kCamSaved);
    g_start = g_fly = ReadCamera(cam);
    // the range is about the game camera's target (about the car's roof, as Most Wanted's chase camera's)
    g_origin = V(cam + kCamTarget) - Vec{0, 0, 0.7f};
    g_first_pad = true;
    g_last = std::chrono::steady_clock::now();
    g_active = true;
    g_playing = false;
    g_menu = true;
    LOGR("cinematic: on, camera %08X", cam);
}

// why: logged when it was not the player's leaving (the race ended or the camera changed under it)
void Leave(const char* why) {
    if (!g_active) return;
    if (g_camera && mem::IsCommitted(g_camera) && mem::IsCommitted(g_camera + kCamSaved - 1))
        std::memcpy(kernel::HostPtr(g_camera), g_saved, kCamSaved);
    g_active = false;
    g_playing = false;
    if (g_recording.exchange(false)) capture::VideoFinish();
    g_drain_until = Now() + 1.5;
    g_drain = true;
    if (why) LOGR("cinematic: off, %s", why);
}

// a menu item done: dir 0 its A or a click, -1 or 1 the speed's arrows. True to leave
bool Act(int item, int dir) {
    switch (item) {
        case kAddKey: g_keys.push_back(KeyOf(g_fly)); break;
        case kUndoKey:
            if (!g_keys.empty()) g_keys.pop_back();
            break;
        case kClearKeys: g_keys.clear(); break;
        case kPlayPath:
            if (g_keys.size() >= 2) {
                PreparePath();
                g_play_t = 0;
                g_playing = true;
            }
            break;
        case kSaveVideo:
            if (g_keys.size() >= 2 && !capture::Recording() && capture::VideoBegin()) {
                PreparePath();
                g_play_t = 0;
                g_recording = true;
                g_playing = true;
            }
            break;
        case kPathSpeed: {  // A steps up and wraps round; the arrows step either way
            constexpr int n = int(std::size(kSpeeds));
            int i = 0;
            for (int k = 0; k < n; k++)
                if (std::fabs(kSpeeds[k] - g_play_speed) < std::fabs(kSpeeds[i] - g_play_speed)) i = k;
            i = dir == 0 ? (i + 1) % n : std::clamp(i + dir, 0, n - 1);
            g_play_speed = kSpeeds[i];
            break;
        }
        case kResetCamera: SetFly(KeyOf(g_start)); break;
        case kPhoto: capture::RequestPhoto(); break;
        case kHideMenu: g_menu = false; break;
        case kExit: return true;
        default: break;
    }
    return false;
}

bool Pressed(int analog) { return !g_first_pad && g_pad.analog[analog] > 0x40 && g_prev_analog[analog] <= 0x40; }

// game thread, at the frame's start: the pad to the camera, eased, kept in range, set
void Step(X86Context& ctx) {
    auto now = std::chrono::steady_clock::now();
    float dt = std::clamp(std::chrono::duration<float>(now - g_last).count(), 0.0f, 0.1f);
    g_last = now;
    std::lock_guard lock(g_lock);
    if (!Racing() || PlayerCamera() != g_camera) {  // the race ended under it: its camera is not ours to give back
        g_camera = 0;
        Leave(Racing() ? "the camera changed" : "the race ended");
        return;
    }
    const input::Pad& p = g_pad;
    if (g_first_pad) {
        // nothing is a press until every button is up once: the menu's A that entered is held a frame or two later
        g_prev_buttons = p.buttons;
        std::memcpy(g_prev_analog, p.analog, 8);
        bool held = p.buttons || std::any_of(std::begin(p.analog), std::end(p.analog), [](uint8_t a) { return a > 0x40; });
        if (!held) g_first_pad = false;
    }
    const bool settled = !g_first_pad;
    auto edge = [&](uint16_t bit) { return settled && (p.buttons & bit) && !(g_prev_buttons & bit); };
    const bool keys = input::KeyboardActive();
    bool leave = false;
    if (edge(0x10)) {  // Start: the menu shown or hidden; while the path plays, it stops and the menu is back
        if (g_playing) g_playing = false, g_menu = true;
        else g_menu = !g_menu.load();
    }
    int tap = g_tap.exchange(-1);
    if (g_playing) {
        if (Pressed(1)) g_playing = false;  // B stops it where it is
    } else if (g_menu) {
        int sel = g_sel;
        if (edge(0x01)) sel = (sel + kItems - 1) % kItems;  // D-pad up and down; Back steps down too
        if (edge(0x02)) sel = (sel + 1) % kItems;
        if (edge(0x20)) sel = (sel + 1) % kItems;
        g_sel = sel;
        if (Pressed(0)) leave |= Act(sel, 0);
        if (tap >= 0) {
            g_sel = tap & 0xFF;
            leave |= Act(tap & 0xFF, tap & kTapLeft ? -1 : tap & kTapRight ? 1 : 0);
        }
        if (Pressed(1)) g_menu = false;
    } else {
        leave = Pressed(1);  // B, the menu hidden: out
    }
    if (!g_playing && g_recording.exchange(false)) capture::VideoFinish();  // B or Start stopped it: what it has is kept
    g_key_count = int(g_keys.size());
    g_prev_buttons = p.buttons;
    std::memcpy(g_prev_analog, p.analog, 8);
    if (leave) {
        Leave(nullptr);
        return;
    }
    if (g_playing) {
        // RT faster, LT slower, a quarter to four times
        const bool rec = g_recording;
        const float step = rec ? 1.0f / kRecFps : dt;  // a video's frame is a fixed step of the path
        if (!rec)
            g_play_speed = std::clamp(
            g_play_speed.load() * std::exp((Trigger(p.analog[7]) - Trigger(p.analog[6])) * dt * 1.2f), 0.25f, 4.0f);
        g_play_t += step * g_play_speed;
        SetFly(PathAt(g_play_t));
        if (g_play_t >= PathSeconds()) g_playing = false;  // stays on the last key
        if (rec) {
            capture::VideoRequestFrame();  // the frame about to be presented is one of the video
            if (!g_playing) {              // the last of them
                g_recording = false;
                capture::VideoFinish();
            }
        }
        WriteCamera(ctx, g_camera, g_fly, step);
        return;
    }

    Fly& f = g_fly;
    // the look slows as it zooms in, so a long lens aims as finely as a wide one
    float zoom = f.fov / 70.0f;
    float look = kLookSpeed * kPi / 180.0f * std::clamp(zoom, 0.15f, 1.2f);
    // the D-pad: on a controller the roll; from the keyboard the look too while the menu is hidden
    float dpad_x = (p.buttons & 0x08 ? 1.0f : 0.0f) - (p.buttons & 0x04 ? 1.0f : 0.0f);
    float dpad_y = (p.buttons & 0x01 ? 1.0f : 0.0f) - (p.buttons & 0x02 ? 1.0f : 0.0f);
    const bool arrows_look = keys && !g_menu;
    float look_x = std::clamp(Stick(p.rx) + (arrows_look ? dpad_x : 0.0f), -1.0f, 1.0f);
    float look_y = std::clamp(Stick(p.ry) + (arrows_look ? dpad_y : 0.0f), -1.0f, 1.0f);
    f.yaw_rate = Ease(f.yaw_rate, -look_x * look, kLookEase, dt);
    f.pitch_rate = Ease(f.pitch_rate, look_y * look, kLookEase, dt);
    float roll_in = keys ? 0.0f : dpad_x;
    f.roll_rate = Ease(f.roll_rate, roll_in * kRollSpeed * kPi / 180.0f, kLookEase, dt);
    float zoom_in = Trigger(p.analog[7]) - Trigger(p.analog[6]);  // RT in, LT out
    f.fov_rate = Ease(f.fov_rate, -zoom_in * kZoomSpeed * std::clamp(zoom, 0.3f, 1.0f), kZoomEase, dt);

    f.yaw += f.yaw_rate * dt;
    f.pitch = std::clamp(f.pitch + f.pitch_rate * dt, -kPitchLimit, kPitchLimit);
    f.roll += f.roll_rate * dt;
    if (p.buttons & 0x80) {  // right thumb: the roll back to level
        f.roll = Ease(f.roll, 0, 8.0f, dt);
        f.roll_rate = 0;
    }
    f.roll = std::clamp(f.roll, -kRollLimit, kRollLimit);
    f.fov = std::clamp(f.fov + f.fov_rate * dt, kFovMin, kFovMax);
    if (f.fov == kFovMin || f.fov == kFovMax) f.fov_rate = 0;

    // moves level, as a dolly: forward the view's heading, the strafe across it, and straight up and down on the
    // shoulders (white down, black up)
    Vec ahead{std::cos(f.yaw), std::sin(f.yaw), 0};
    Vec level_right = Normal(Cross(ahead, {0, 0, 1}));
    float vertical = Trigger(p.analog[4]) - Trigger(p.analog[5]);
    float speed = kMoveSpeed * (p.buttons & 0x40 ? kFastScale : 1.0f);
    Vec want = (ahead * Stick(p.ly) + level_right * Stick(p.lx) + Vec{0, 0, 1} * vertical) * speed;
    f.vel = {Ease(f.vel.x, want.x, kMoveEase, dt), Ease(f.vel.y, want.y, kMoveEase, dt),
             Ease(f.vel.z, want.z, kMoveEase, dt)};
    Vec pos = f.pos + f.vel * dt;
    // in range: a sphere about the car, not below its road
    Vec off = pos - g_origin;
    float len = Length(off);
    if (len > kRange) {
        pos = g_origin + off * (kRange / len);
        Vec n = off * (1 / len);
        f.vel = f.vel - n * std::max(0.0f, Dot(f.vel, n));
    }
    if (pos.z < g_origin.z + kAboveCar) {
        pos.z = g_origin.z + kAboveCar;
        f.vel.z = std::max(0.0f, f.vel.z);
    }
    f.pos = pos;
    WriteCamera(ctx, g_camera, f, dt);
}

}  // namespace

void CinematicRequest(bool) { g_request = true; }
bool CinematicActive() { return g_active; }
bool CinematicClean() { return g_active && (!g_menu || g_playing); }

// the pad filter, before the game sees it: true while the pad is the camera's (or still held after leaving)
bool CinematicPad(int port, const input::Pad& pad) {
    if (port != 0) return g_active || g_drain;
    {
        // kept always, so it is the pad as it is when the camera takes it, not one from its last time
        std::lock_guard lock(g_lock);
        g_pad = pad;
    }
    if (g_active) return true;
    if (g_drain) {
        // let go: the buttons up, the sticks in their dead zone (a real one never rests at 0), or a time out
        constexpr int kRest = 8000;
        auto moved = [](int16_t v) { return v > kRest || v < -kRest; };
        bool held = pad.buttons || moved(pad.lx) || moved(pad.ly) || moved(pad.rx) || moved(pad.ry) ||
                    std::any_of(std::begin(pad.analog), std::end(pad.analog), [](uint8_t a) { return a > 0x30; });
        if (!held || Now() > g_drain_until) g_drain = false;
        return g_drain;
    }
    return false;
}

// the menu at the left in amber, and under it the camera's own controls; nothing while hidden or while the path
// plays, so the picture is the game's alone. Its place is kept for the touch controls
void DrawCinematicHud() {
    if (g_active && !app::MenuOpen()) {
        std::string toast = capture::Toast();  // a photo or video saved, a few seconds, over the picture's bottom
        if (g_recording) {
            char rec[48];
            std::snprintf(rec, sizeof rec, "RECORDING %d%%   B: STOP",
                          int(100.0f * float(g_play_t) / std::max(PathSeconds(), 0.01f)));
            toast = rec;
        }
        if (!toast.empty()) {
            const ImVec2 screen = ImGui::GetIO().DisplaySize;
            const float px = screen.y / 480.0f * 15.0f;
            const std::string text = app::Ui(toast);
            const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(px, FLT_MAX, 0, text.c_str());
            const ImVec2 at((screen.x - size.x) / 2, screen.y * 0.86f);
            ImDrawList* t = ImGui::GetForegroundDrawList();
            t->AddRectFilled(ImVec2(at.x - px, at.y - px * 0.5f), ImVec2(at.x + size.x + px, at.y + size.y + px * 0.5f),
                             IM_COL32(22, 16, 8, 200), px * 0.3f);
            t->AddText(ImGui::GetFont(), px, at, IM_COL32(236, 156, 40, 255), text.c_str());
        }
    }
    const bool shown = g_active && g_menu && !g_playing && !app::MenuOpen();
    if (!shown) {
        g_menu_rect[2] = 0;
        return;
    }
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* font = ImGui::GetFont();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 screen = io.DisplaySize;
    const float u = screen.y / 480.0f;  // the front end's units, 480 down the screen
    auto col = [](int r, int g, int b, int a) { return IM_COL32(r, g, b, a); };
    const ImU32 amber = col(236, 156, 40, 255), bar = col(196, 124, 28, 165), panel = col(22, 16, 8, 190),
                cream = col(255, 238, 208, 255), dim = col(150, 135, 110, 200), pick = col(196, 124, 28, 150);
    auto width = [font](float px, const std::string& s) { return font->CalcTextSizeA(px, FLT_MAX, 0, s.c_str()).x; };

    const int keys = g_key_count, sel = g_sel;
    char speed[16];
    std::snprintf(speed, sizeof speed, "%gx", double(g_play_speed.load()));
    struct Row {
        const char* label;
        std::string value;
        bool enabled;
    };
    const Row rows[kItems] = {
        {"ADD KEYFRAME", "", true},
        {"UNDO KEYFRAME", "", keys > 0},
        {"CLEAR KEYFRAMES", std::to_string(keys), keys > 0},
        {"PLAY PATH", "", keys >= 2},
        {"SAVE VIDEO", "", keys >= 2 && !capture::Recording()},
        {"PATH SPEED", speed, true},
        {"RESET CAMERA", "", true},
        {"TAKE PHOTO", "", true},
        {"HIDE MENU", "", true},
        {"EXIT", "", true},
    };
    const float label_px = 13 * u, pad = 12 * u, title_h = 26 * u, row_h = 21 * u, arrow = 9 * u;
    float w = 180 * u;
    for (const Row& r : rows) w = std::max(w, width(label_px, app::Ui(r.label)) + width(label_px, r.value) + 2 * arrow + pad * 3);
    const std::string title = app::Ui("CINEMATIC MODE");
    w = std::max(w, width(16 * u, title) + 20 * u + pad * 3);
    const float h = title_h + row_h * float(kItems) + 8 * u;
    // a margin in from the picture's own edge: the presenter letterboxes the frame to the game's aspect
    const float aspect = Aspect(), view_w = std::min(screen.x, screen.y * aspect), view_h = view_w / aspect;
    const float view_x = (screen.x - view_w) / 2, view_y = (screen.y - view_h) / 2;
    const ImVec2 p0(view_x + 34 * u, view_y + std::max(16 * u, (view_h - h - 70 * u) / 2)), p1(p0.x + w, p0.y + h);
    const float split = p0.y + title_h;
    g_menu_rect[0] = p0.x - 6 * u, g_menu_rect[1] = p0.y - 6 * u, g_menu_rect[3] = p1.y + 6 * u;
    g_menu_rect[2] = p1.x + 6 * u;

    dl->AddRectFilled(p0, ImVec2(p1.x, split), bar);
    dl->AddLine(ImVec2(p0.x, split), ImVec2(p1.x, split), amber, 1.2f * u);
    {
        const float px = 16 * u, tx = p0.x + pad, ty = p0.y + (title_h - px) / 2;
        dl->AddText(font, px, ImVec2(tx + u, ty + u), col(0, 0, 0, 160), title.c_str());
        dl->AddText(font, px, ImVec2(tx, ty), cream, title.c_str());
    }
    dl->AddRectFilled(ImVec2(p0.x, split), p1, panel);

    const ImVec2 m = io.MousePos;
    const bool mouse = io.MouseSource == ImGuiMouseSource_Mouse;
    for (int i = 0; i < kItems; i++) {
        const Row& r = rows[i];
        ImVec2 a(p0.x, split + 4 * u + row_h * float(i)), b(p1.x, a.y + row_h);
        bool over = m.x >= a.x && m.x < b.x && m.y >= a.y && m.y < b.y;
        if (over && mouse && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) g_sel = i;
        if (over && ImGui::IsMouseClicked(0)) {
            int tap = i;
            const bool arrows = i == kPathSpeed;
            if (arrows && m.x < b.x - pad - arrow - width(label_px, r.value) - arrow / 2) tap |= kTapLeft;
            else if (arrows && m.x > b.x - pad - arrow) tap |= kTapRight;
            g_tap = tap;
        }
        const float cy = (a.y + b.y) / 2;
        if (i == sel) {
            dl->AddRectFilled(ImVec2(a.x + 3 * u, a.y + u), ImVec2(b.x - 3 * u, b.y - u), pick, 2 * u);
            dl->AddTriangleFilled(ImVec2(a.x + 6 * u, cy - 4 * u), ImVec2(a.x + 6 * u, cy + 4 * u),
                                  ImVec2(a.x + 11 * u, cy), cream);
        }
        const std::string label = app::Ui(r.label);
        dl->AddText(font, label_px, ImVec2(a.x + pad + 4 * u, cy - label_px / 2), r.enabled ? cream : dim, label.c_str());
        if (!r.value.empty()) {
            float vx = b.x - pad - width(label_px, r.value);
            if (i == kPathSpeed) {  // its arrows either side
                vx -= arrow;
                float lx = vx - arrow, rx = b.x - pad - arrow * 0.6f;
                dl->AddTriangleFilled(ImVec2(lx + arrow * 0.7f, cy - 4 * u), ImVec2(lx + arrow * 0.7f, cy + 4 * u),
                                      ImVec2(lx, cy), amber);
                dl->AddTriangleFilled(ImVec2(rx, cy - 4 * u), ImVec2(rx, cy + 4 * u), ImVec2(rx + arrow * 0.7f, cy), amber);
            }
            dl->AddText(font, label_px, ImVec2(vx, cy - label_px / 2), r.enabled ? (i == sel ? cream : amber) : dim,
                        r.value.c_str());
        }
    }
    // the corner brackets about it, as about the pause menu
    {
        const float o = 4 * u, l = 11 * u, bt = 1.6f * u;
        for (int i = 0; i < 4; i++) {
            float sx = i & 1 ? 1.0f : -1.0f, sy = i & 2 ? 1.0f : -1.0f;
            ImVec2 c(i & 1 ? p1.x + o : p0.x - o, i & 2 ? p1.y + o : p0.y - o);
            dl->AddLine(c, ImVec2(c.x - sx * l, c.y), cream, bt);
            dl->AddLine(c, ImVec2(c.x, c.y - sy * l), cream, bt);
        }
    }
    // under it, the camera's controls, which stay on the pad
    static const char* const kHints[] = {"L STICK MOVE    R STICK LOOK", "LT / RT ZOOM    LB / RB HEIGHT",
                                         "D-PAD L/R ROLL    R3 LEVEL    L3 FAST", "D-PAD UP/DOWN, BACK: ITEM    A: SELECT",
                                         "START: HIDE    B: CLOSE"};
    const float hint_px = 11 * u, line_h = 17 * u;
    const ImVec2 h0(p0.x, p1.y + 10 * u), h1(p0.x + w, h0.y + line_h * float(std::size(kHints)) + 8 * u);
    dl->AddRectFilled(h0, h1, col(10, 8, 4, 150), 3 * u);
    for (size_t i = 0; i < std::size(kHints); i++) {
        const std::string t = app::Ui(kHints[i]);
        dl->AddText(font, hint_px, ImVec2(h0.x + pad, h0.y + 4 * u + line_h * float(i) + (line_h - hint_px) / 2), cream,
                    t.c_str());
    }
}

bool CinematicMenuHit(float x, float y) {
    return g_menu_rect[2] > 0 && x >= g_menu_rect[0] && x < g_menu_rect[2] && y >= g_menu_rect[1] && y < g_menu_rect[3];
}

}  // namespace game

// the frame's render: the request taken, the camera stepped and set before any view's projection. While it is on,
// FEng's draws (menus, HUD) and the rear view mirror are off for the frame
X86_EXTERN_FUNC(__imp__sub_000AEA90);
X86_FUNC(sub_000AEA90) {
    using namespace game;
    if (g_request.exchange(false) && !g_active) Enter();
    if (!g_active) return __imp__sub_000AEA90(ctx, base);
    Step(ctx);
    if (!g_active) return __imp__sub_000AEA90(ctx, base);
    const uint32_t mirror = kViews + kMirrorView * kViewSize + kViewActive;
    const uint32_t draw = kernel::R32(kDrawFEng);
    const uint8_t mirror_on = kernel::G<uint8_t>(mirror);
    kernel::W32(kDrawFEng, 0);
    kernel::G<uint8_t>(mirror) = 0;
    __imp__sub_000AEA90(ctx, base);
    kernel::W32(kDrawFEng, draw);
    kernel::G<uint8_t>(mirror) = mirror_on;
}
