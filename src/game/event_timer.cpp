// FREEZE EVENT TIMER (CHEATS): a timed SMS event (magazine and DVD covers, unique parts, special events) is started
// by 0x1406E0, which copies the job's limit (+0x10, seconds: the one its message names) to the event's countdown
// (+0x4) and sets its state (+0x11C) to 1; 0x112330 then takes each frame's time off it in free roam and fails the
// event at zero. With the cheat on, the frame's time is put on beforehand, so it stays where it is and never gets
// there

#include <bit>
#include <cstdint>

#include "common/options.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"

X86_EXTERN_FUNC(__imp__sub_00112330);
X86_FUNC(sub_00112330) {
    if (game::Opt().cheat_freeze_timer && kernel::R32(ctx.ecx + 0x8) != 0 && kernel::R32(ctx.ecx + 0x11C) == 1) {
        const float dt = std::bit_cast<float>(kernel::R32(0x4289C8));
        const float left = std::bit_cast<float>(kernel::R32(ctx.ecx + 0x4));
        kernel::W32(ctx.ecx + 0x4, std::bit_cast<uint32_t>(left + dt));
    }
    __imp__sub_00112330(ctx, base);
}
