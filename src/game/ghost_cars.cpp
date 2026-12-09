// GHOST CARS (game::Options::cheat_ghost). 0x19EA20 is a car body's "do I collide with this one" (CarCollisionBody's
// vtable +0x54: thiscall, the other body on the stack, 0 or 1 in eax). A body's kind is the byte at +0x11, 0 for a car.
// The game itself answers 0 for a car once the byte +0x190 is cleared; here every pair of cars gets that answer while
// the cheat is on. Walls and world objects keep theirs
#include "common/options.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"

X86_EXTERN_FUNC(__imp__sub_0019EA20);
X86_FUNC(sub_0019EA20) {
    uint32_t other = kernel::R32(ctx.esp + 4);
    __imp__sub_0019EA20(ctx, base);
    if (game::Opt().cheat_ghost && other && (kernel::R32(other + 0x10) & 0xFF00) == 0) ctx.eax = 0;
}
