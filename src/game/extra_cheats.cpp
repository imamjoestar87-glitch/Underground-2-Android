// 10 STAR VISUAL (game::Opt().cheat_max_stars) & MAX DRIFT SCORE (game::Opt().cheat_drift_score)
#include <cstdint>
#include "common/options.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace {

constexpr uint32_t kPlayers = 0x44940C;
constexpr uint32_t kStarRatingPtr = 0x3FBDF0;  // [ptr + 0x10] == 5, [ptr + 4] = half-stars (20 = 10.00), [ptr + 8] = visual pts
constexpr uint32_t kDriftDriverFlag = 0x460;   // byte non-zero on active DriftDriver instance (0x15BA0)

bool Readable(uint32_t va, uint32_t size) {
    return va && mem::IsCommitted(va) && mem::IsCommitted(va + size - 1);
}

bool IsPlayerDriftDriver(uint32_t self) {
    if (!Readable(self, 0x480)) return false;
    uint32_t p1 = Readable(kPlayers, 4) ? kernel::R32(kPlayers) : 0;
    if (!Readable(p1, 0x500)) return false;
    // Cek apakah DriftDriver terhubung langsung di player struct atau milik human driver
    for (uint32_t off = 0; off < 0x500; off += 4) {
        if (kernel::R32(p1 + off) == self) return true;
    }
    uint32_t car = kernel::R32(p1 + 4);
    if (Readable(car, 0x500)) {
        for (uint32_t off = 0; off < 0x500; off += 4) {
            if (kernel::R32(car + off) == self) return true;
        }
    }
    return kernel::G<uint8_t>(self + kDriftDriverFlag) != 0;
}

}  // namespace

namespace game {

void ApplyExtraCheats() {
    if (!Opt().cheat_max_stars) return;
    if (!Readable(kStarRatingPtr, 4)) return;
    uint32_t rating = kernel::R32(kStarRatingPtr);
    if (!Readable(rating, 0x14)) return;
    if (kernel::R32(rating + 0x10) == 5) {
        if (kernel::R32(rating + 4) < 20) kernel::W32(rating + 4, 20);      // 20 half-stars = 10.00 stars
        if (kernel::R32(rating + 8) < 10000) kernel::W32(rating + 8, 10000); // high visual points
    }
}

}  // namespace game

// DriftDriver::GetScore getter at 0x15B60: fld dword [ecx + 0x22c]; ret
X86_EXTERN_FUNC(__imp__sub_00015B60);
X86_FUNC(sub_00015B60) {
    uint32_t self = ctx.ecx;
    __imp__sub_00015B60(ctx, base);
    if (!game::Opt().cheat_drift_score || !self) return;
    if (IsPlayerDriftDriver(self)) {
        kernel::W32(self + 0x22C, 0x4B18967F);  // 9999999.0f in IEEE-754
        ctx.st[ctx.top] = x87_prec(ctx, 9999999.0);
    }
}
