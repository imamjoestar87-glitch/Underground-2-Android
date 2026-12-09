// MAX DRIFT POINTS (game::Options::cheat_drift), v2: only the human player's drift manager. 0x178250 is a drift
// manager's per-frame update (thiscall, dt at esp+4; manager+4 is its owner). It hands the chain's points to 0x177FC0
// (thiscall on the score object, a float at esp+4). While a human's manager is inside its update, any positive value
// going in becomes kPoints (10,000); the AI's managers (and calls outside an update) are left alone. The first decisions are
// logged ("drift:" lines) so a wrong guess about who the owner is can be corrected
#include <bit>
#include <cstdint>

#include "common/options.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace {

constexpr float kPoints = 10000.0f;      // what a positive chain value becomes for the human player
constexpr uint32_t kPlayers = 0x44940C;  // the two local players; a player's car at +4

bool g_human = false;

bool Readable(uint32_t va, uint32_t size) { return va && mem::IsCommitted(va) && mem::IsCommitted(va + size - 1); }

bool IsHumanOwner(uint32_t owner) {
    if (!Readable(owner, 8)) return false;
    for (uint32_t i = 0; i < 2; ++i) {
        uint32_t player = Readable(kPlayers + i * 4, 4) ? kernel::R32(kPlayers + i * 4) : 0;
        if (!Readable(player, 0x500)) continue;
        uint32_t car = kernel::R32(player + 4);
        if (owner == player || (car && (owner == car || kernel::R32(owner) == car || kernel::R32(owner + 4) == car)))
            return true;
        for (uint32_t off = 0; off < 0x500; off += 4)
            if (kernel::R32(player + off) == owner) return true;
    }
    return false;
}

}  // namespace

X86_EXTERN_FUNC(__imp__sub_00178250);
X86_FUNC(sub_00178250) {
    g_human = false;
    if (game::Opt().cheat_drift && ctx.ecx) {
        uint32_t mgr = ctx.ecx;
        uint32_t owner = Readable(mgr + 4, 4) ? kernel::R32(mgr + 4) : 0;
        g_human = IsHumanOwner(owner);
        LOG_FIRST(12, "drift: manager %08X owner %08X human %d", mgr, owner, g_human ? 1 : 0);
    }
    __imp__sub_00178250(ctx, base);
    g_human = false;
}

X86_EXTERN_FUNC(__imp__sub_00177FC0);
X86_FUNC(sub_00177FC0) {
    if (g_human && game::Opt().cheat_drift) {
        float in = std::bit_cast<float>(kernel::R32(ctx.esp + 4));
        if (in > 0.0f) kernel::W32(ctx.esp + 4, std::bit_cast<uint32_t>(kPoints));
    }
    __imp__sub_00177FC0(ctx, base);
}
