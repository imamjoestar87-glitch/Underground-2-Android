// The frame's time step. 0x1890C0 turns the time the frame really took (the 0x4ADA0 clock) into the dt the whole game runs on
// (0x428A0C, in 1/3600 s), and never lets it fall under a minimum: [0x428EE8], 1/60 s from 0x180AA0/0x180AC0 (NTSC), or the 1/50 s
// constant at 0x341750 while the mode at 0x3A4C50 is 0. The console was held to its 60 Hz vertical blank, so no frame took less;
// here a frame can, and every one above 60 fps still counted for a full 1/60 s, the game running fps/60 times too fast (the
// remainder 0x4289BC does not give the shortfall back). With no minimum the dt is the real time, and the 60 Hz sim ticks the
// game takes from it (0x184200) still step at 60 Hz, only on the frames they are due.
// It also never lets the dt over a maximum, [0x3A4C64] frames of 1/60 s (3, read nowhere else): the console never
// fell under 20 fps, but a phone does, and every slower frame lost the rest of its time, the game in slow motion.
// The maximum is raised to 1/10 s; a longer frame (a hitch, a load) is still cut there rather than jump the cars.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>

#include "common/slowmo.h"
#include "cpu/x86_ops.h"
#include "core/log.h"
#include "kernel/kernel.h"

X86_EXTERN_FUNC(__imp__sub_001890C0);
X86_FUNC(sub_001890C0) {
    constexpr uint32_t kMinDt = 0x428EE8, kMode = 0x3A4C50, kMaxFrames = 0x3A4C64;
    kernel::W32(kMinDt, 0);  // 0.0f
    kernel::G<float>(kMaxFrames) = 6.0f;  // 1/10 s
    // mode 0 takes its minimum from a constant instead: run it as the other, which differs only in the longest dt allowed
    uint32_t mode = kernel::R32(kMode);
    if (!mode) kernel::W32(kMode, 2);
    // slow motion: less of the frame's real time goes into the dt, so everything the dt feeds slows together. Only
    // in a race, and leaving one turns it off
    if (kernel::R32(0x428E34) != 6) game::g_slow_motion = false;
    const float real = std::bit_cast<float>(kernel::R32(ctx.esp + 4));
    const float want = game::g_slow_motion ? game::kSlowMoScale : 1.0f;
    float scale = game::g_time_scale;
    scale += (want - scale) * std::clamp(real * game::kSlowMoEase, 0.0f, 1.0f);
    if (std::fabs(want - scale) < 0.01f) scale = want;
    game::g_time_scale = scale;
    if (scale != 1.0f) kernel::W32(ctx.esp + 4, std::bit_cast<uint32_t>(real * scale));
    __imp__sub_001890C0(ctx, base);
    if (!mode) kernel::W32(kMode, 0);
    static uint32_t n = 0;
    if (logx::kVerbose && ++n % 120 == 0) LOGR("timing: dt %.5f", kernel::G<float>(0x428A0C));
}

// The player's steering, 0x2D560 (thiscall: the car's PlayerSteering; the pad's -1 to 1, the frame's dt, the player):
// the wheel turns toward the pad by a rate times that dt. In slow motion the dt is short, and the wheel crawled under
// the thumb, so this one gets the real time back: the world slows, the hands do not (as Most Wanted's speedbreaker
// feels). Only a human's controls call it. The car itself still turns at the world's pace, so the angle it hands back
// (ax, 65536 a turn) is also widened, up to 45 degrees: the game's own wheel state is left as it is
X86_EXTERN_FUNC(__imp__sub_0002D560);
X86_FUNC(sub_0002D560) {
    const float scale = game::g_time_scale;
    if (scale != 1.0f) {
        const float dt = std::bit_cast<float>(kernel::R32(ctx.esp + 8));
        kernel::W32(ctx.esp + 8, std::bit_cast<uint32_t>(dt / scale));
    }
    __imp__sub_0002D560(ctx, base);
    if (scale != 1.0f) {
        // eased with the time, so the wheel does not jump as the button is pressed
        const float blend = std::clamp((1.0f - scale) / (1.0f - game::kSlowMoScale), 0.0f, 1.0f);
        const int angle = static_cast<int16_t>(ctx.eax & 0xFFFF);
        const int limit = std::max(std::abs(angle), 8192);
        const int wide = std::clamp(static_cast<int>(angle * (1.0f + (game::kSlowMoSteer - 1.0f) * blend)), -limit, limit);
        ctx.eax = (ctx.eax & 0xFFFF0000u) | static_cast<uint16_t>(wide);
    }
}
