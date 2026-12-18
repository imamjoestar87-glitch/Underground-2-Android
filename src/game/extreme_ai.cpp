// EXTREME (Hard renamed and made harder), src/game/extreme_ai.cpp. Two pieces, both on AI skill 2 (the "Hard" slot; the skill
// is the dword at 0x3CC4B4 of the race: 0 easy, 1 medium, 2 hard):
//
// 1. Speed. 0x17F10 is the catch-up function (thiscall, stack args a, b, out1, out2, ret 0x10; one caller, 0x26D57). Its
//    caller turns the two outputs into the AI's speed factor: 1.0 + out1 + k * out2 (0x26D5C..0x26D65). out1 is an
//    offset added to 1.0, so adding kBonus to it makes every AI car that much faster than the game's own Hard. It runs
//    with the catch-up option off too (the function returns zeros then), so Extreme is on in both cases.
// 2. Label. The skill row's text comes from the string with the hash of "SKILL_HARD" (0xDBBCF37C, the game's string hash:
//    start -1, times 33 plus each character; 0xCBF10 picks it for skill 2). Its entry in the language table (count
//    [0x3FBC20], pairs (hash, text address) sorted by hash at [0x3FBC28]) is pointed at "EXTREME". The table is made again
//    for each language chunk, so the patch is done again when its address changes. It is checked before each row that shows
//    the skill draws its text: the Quick Race AI SKILL row (skill getter 0x113440) and the CAREER DIFFICULTY row (0xB5230).
//
// What is not proven: the bonus is not tuned. The first calls are logged ("extreme:" lines) to calibrate it from a log.
#include <bit>
#include <cstdint>
#include <cstring>

#include "common/options.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace {

constexpr uint32_t kRaceSkill = 0x3CC4B4;  // the race's AI skill
constexpr uint32_t kHardSkill = 2;
constexpr float kBonus = 0.05f;  // added to the AI's speed factor (1.0 is the game's normal pace)

constexpr uint32_t kTextCount = 0x3FBC20, kTextTable = 0x3FBC28, kSkillHardHash = 0xDBBCF37C;

uint32_t g_text = 0;           // "EXTREME" in memory of ours
uint32_t g_patched_table = 0;  // the language table the label went into

bool Readable(uint32_t va, uint32_t size) { return va && mem::IsCommitted(va) && mem::IsCommitted(va + size - 1); }

void PatchLabel() {
    uint32_t count = kernel::R32(kTextCount), table = kernel::R32(kTextTable);
    if (!table || !count || count > 0x10000 || table == g_patched_table) return;
    if (!Readable(table, count * 8)) return;
    if (!g_text) {
        g_text = mem::AllocSystem(8, 4);
        if (!g_text) return;
        std::memcpy(kernel::HostPtr(g_text), "EXTREME", 8);
    }
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (kernel::R32(table + mid * 8) < kSkillHardHash) lo = mid + 1; else hi = mid;
    }
    if (lo < count && kernel::R32(table + lo * 8) == kSkillHardHash) {
        kernel::W32(table + lo * 8 + 4, g_text);
        g_patched_table = table;
        LOGR("extreme: label patched (entry %u of %u)", lo, count);
    } else {
        g_patched_table = table;  // no such string in this table: do not look again
        LOGR("extreme: SKILL_HARD not in the language table");
    }
}

}  // namespace

// the skill getter (thiscall on the settings object): the menu calls it before it draws the skill row
X86_EXTERN_FUNC(__imp__sub_00113440);
X86_FUNC(sub_00113440) {
    PatchLabel();
    __imp__sub_00113440(ctx, base);
}

// the CAREER DIFFICULTY row (Pause Options > Gameplay, GOCareerDifficulty, vtable 0x34F060): 0xB5230 is its text update. The row
// keeps its level in the dword at 0x406EF0 (0 to 2), which the career copies to the race's skill (0x13ED71, 0x14C67E), and it
// never calls the getter above, so the label is patched here too, before the row's text is set
X86_EXTERN_FUNC(__imp__sub_000B5230);
X86_FUNC(sub_000B5230) {
    PatchLabel();
    __imp__sub_000B5230(ctx, base);
}

// the catch-up function: out1 is added to 1.0 for the AI's speed factor
X86_EXTERN_FUNC(__imp__sub_00017F10);
X86_FUNC(sub_00017F10) {
    uint32_t out1 = kernel::R32(ctx.esp + 0xC);  // read before the call: the callee pops its arguments
    __imp__sub_00017F10(ctx, base);
    // diagnostics, whatever the skill: is this reached in a race, with which skill and catch-up, and what comes out. out1 is on
    // the guest stack, which mem::IsCommitted may not know, so it is not checked (only for zero)
    uint32_t skill = kernel::R32(kRaceSkill), catchup = kernel::R32(0x3CC4B8);
    static uint32_t calls = 0;
    ++calls;
    float before = out1 ? std::bit_cast<float>(kernel::R32(out1)) : 0.0f;
    if (calls <= 12 || calls % 900 == 0)
        LOGR("extreme: 17F10 call %u skill %u catchup %u out1 %.4f", calls, skill, catchup, before);
    if (skill != kHardSkill || !out1) return;
    kernel::W32(out1, std::bit_cast<uint32_t>(before + kBonus));
}
