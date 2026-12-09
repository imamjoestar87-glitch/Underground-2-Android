// MAX DRIFT POINTS (game::Options::cheat_drift). 0x177FC0 stores the drift chain's value (float at esp+4, thiscall);
// with the cheat on, any positive value becomes 9,999,999. The first calls are logged ("drift:" lines)
#include <bit>
#include <cstdint>

#include "common/options.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"

X86_EXTERN_FUNC(__imp__sub_00177FC0);
X86_FUNC(sub_00177FC0) {
    if (game::Opt().cheat_drift) {
        static int calls = 0;
        uint32_t self = ctx.ecx;
        float in = std::bit_cast<float>(kernel::R32(ctx.esp + 4));
        if (in > 0.0f) {
            kernel::W32(ctx.esp + 4, std::bit_cast<uint32_t>(9999999.0f));
            if (calls < 60 || calls % 300 == 0)
                LOGR("drift: in %.2f obj %08X +1c %08X +20 %08X +24 %08X +28 %08X +54 %08X", in, self,
                     kernel::R32(self + 0x1C), kernel::R32(self + 0x20), kernel::R32(self + 0x24),
                     kernel::R32(self + 0x28), kernel::R32(self + 0x54));
            ++calls;
        }
    }
    __imp__sub_00177FC0(ctx, base);
}
