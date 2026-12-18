// EXTREME AI (the "Hard" slot made harder, the label left as it is), src/game/extreme_ai.cpp. On AI skill 2 (the skill is the
// dword at 0x3CC4B4 of the race: 0 easy, 1 medium, 2 hard; the career copies its CAREER DIFFICULTY, 0x406EF0, to it):
//
// 0x17F10 is the catch-up function (thiscall, stack args a, b, out1, out2, ret 0x10; one caller, 0x26D57). Its caller turns the two
// outputs into the AI's speed factor: 1.0 + out1 + k * out2 (0x26D5C..0x26D65). out1 is an offset added to 1.0, so adding
// kBonus to it makes every AI car that much faster than the game's own Hard. The function runs with the catch-up option off
// too (it returns zeros then), so this works in both cases.
//
// What is not proven: that the factor is a direct multiplier of the cars' top speed. The calls are logged ("extreme:" lines: the
// first 12, then one in 900) to check from a log. Seen in a Street X race: out1 0.0000 to 0.0019 with skill 2, catchup 1
#include <bit>
#include <cstdint>

#include "common/options.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"

namespace {

constexpr uint32_t kRaceSkill = 0x3CC4B4;  // the race's AI skill
constexpr uint32_t kHardSkill = 2;
constexpr uint32_t kCatchUp = 0x3CC4B8;
// added to the AI's speed factor (1.0 is the game's normal pace): 0.30 is +30%. Tune: 0.15 hard, 0.30 insane
constexpr float kBonus = 0.30f;

}  // namespace

// the catch-up function: out1 is added to 1.0 for the AI's speed factor
X86_EXTERN_FUNC(__imp__sub_00017F10);
X86_FUNC(sub_00017F10) {
    uint32_t out1 = kernel::R32(ctx.esp + 0xC);  // read before the call: the callee pops its arguments
    __imp__sub_00017F10(ctx, base);
    // out1 is on the guest stack, which mem::IsCommitted may not know, so it is only checked for zero
    uint32_t skill = kernel::R32(kRaceSkill);
    static uint32_t calls = 0;
    ++calls;
    float before = out1 ? std::bit_cast<float>(kernel::R32(out1)) : 0.0f;
    if (calls <= 12 || calls % 900 == 0)
        LOGR("extreme: 17F10 call %u skill %u catchup %u out1 %.4f", calls, skill, kernel::R32(kCatchUp), before);
    if (skill != kHardSkill || !out1) return;
    kernel::W32(out1, std::bit_cast<uint32_t>(before + kBonus));
}
