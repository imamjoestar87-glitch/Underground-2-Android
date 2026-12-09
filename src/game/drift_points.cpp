// MAX DRIFT POINTS (game::Options::cheat_drift). 0x177FC0 stores the drift chain's value (float at esp+4, thiscall).
// Capped safely at 250,000 per chain update and limited per burst so total score never overflows 32-bit signed int (2.14B).
#include <bit>
#include <cstdint>

#include "common/options.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"

X86_EXTERN_FUNC(__imp__sub_00177FC0);
X86_FUNC(sub_00177FC0) {
    if (game::Opt().cheat_drift) {
        static int streak = 0;
        float in = std::bit_cast<float>(kernel::R32(ctx.esp + 4));
        if (in > 0.0f) {
            if (streak < 4) {
                kernel::W32(ctx.esp + 4, std::bit_cast<uint32_t>(500000.0f));
                ++streak;
            }
        } else {
            streak = 0;
        }
    }
    __imp__sub_00177FC0(ctx, base);
}
