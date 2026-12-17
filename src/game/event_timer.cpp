// FREEZE EVENT TIMER (CHEATS): a job with a time limit (magazine and DVD covers, unique parts, special events) is
// started by 0x111E50, which copies the limit to the career's countdown (+0x18, seconds); 0x1210A0 takes each
// frame's time off it in free roam. With the cheat on the frame's time is given back, so it stays where it is

#include <cstdint>

#include "common/options.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"

X86_EXTERN_FUNC(__imp__sub_001210A0);
X86_FUNC(sub_001210A0) {
    const uint32_t left = ctx.ecx + 0x18;  // read before the call, which may change ecx
    const uint32_t before = kernel::R32(left);
    __imp__sub_001210A0(ctx, base);
    if (game::Opt().cheat_freeze_timer) kernel::W32(left, before);
}
