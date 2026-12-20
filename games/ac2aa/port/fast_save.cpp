/*
 * Armored Core 2: Another Age: fast memory card save/load operations.
 *
 * AC2:AA's save/load menus (F_001C15F0 / F_001C1CE0 and their siblings, which
 * call it from 0x001C1224..0x001C4714) drive From Software's memory card
 * wrapper (F_002B3198, AC2's F_0027D7E8) one state transition per 60 Hz video
 * frame. Both the checksummed save writer (F_002B07B8, op 5) and the raw file
 * writer (F_002B17D8, op 7) split every transfer into 1 KB (0x3FF / 0x400)
 * chunks taking 3 frames each (prepare chunk -> sceMcWrite -> sceMcSync),
 * turning a save on an instantaneous host filesystem into hundreds of video
 * frames, and slowing save-slot scanning/loading (F_002B1040, op 6) per slot
 * as well. The wrapper and all 11 op handlers are the AC2 code recompiled at
 * new addresses (see docs/FINDINGS.md).
 *
 * Because ps2host's mcserv completes every RPC synchronously during SifSetDma
 * and delivers the SIF0 RPC-end interrupt on the next lifted::Tick() (the very
 * first statement of F_002B3198), pumping F_002B3198 until the active operation
 * finishes lets each file write/read complete in a single frame while executing
 * 100% of the game's original checksum, alignment, retry, and error-handling
 * code. The outer save state machine still steps its states across frames,
 * allowing the "Saving data..." dialog's open animation to finish cleanly.
 *
 * Set AC2AA_FAST_SAVE=0 (or AC2_FAST_SAVE=0) in the environment to restore
 * original 1-step-per-frame PS2 memory card pacing.
 */

#include "fast_save.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "ps2host/host.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"

extern void F_002B3198(lifted::Context& c);

namespace ac2 {
namespace {

constexpr u32 kAddrMcStep = 0x002B3198u;

// From Software's memory card wrapper state block (0x01D50000 + 0xFFFFE0B8; AC2: 0x01D6A200).
constexpr u32 kMcStateBase = 0x01D4E0B8u;
constexpr u32 kMcOpOffset = 0x88u;        // active op (0 = idle, 3..13 = active)
constexpr u32 kMcStateOffset = 0x8Cu;     // primary state index (0..102)
constexpr u32 kMcSubStateOffset = 0x90u;  // inner GetInfo helper state (F_002B0260)
constexpr u32 kMcRetryOffset = 0x9Cu;     // per-step retry counter (0..2)

// Largest transfer is the emblem icon (~37 KB in AC2 -> ~136 state steps);
// 2048 comfortably covers any valid transfer while guaranteeing bounded work.
constexpr int kMaxStepsPerCall = 2048;

// If an operation makes zero state progress across this many consecutive steps
// (e.g. a delayed non-mcserv IOP reply is ahead in the SIF queue), yield back
// to the game loop so normal scheduling advances the clock.
constexpr int kMaxStalledSteps = 2;

struct McProgress {
    s32 op;
    s32 state;
    s32 substate;
    s32 retry;

    bool operator==(const McProgress& other) const {
        return op == other.op && state == other.state &&
               substate == other.substate && retry == other.retry;
    }
};

McProgress ReadMcProgress(ps2host::Memory& mem) {
    return {
        s32(mem.Read(kMcStateBase + kMcOpOffset, 4)),
        s32(mem.Read(kMcStateBase + kMcStateOffset, 4)),
        s32(mem.Read(kMcStateBase + kMcSubStateOffset, 4)),
        s32(mem.Read(kMcStateBase + kMcRetryOffset, 4)),
    };
}

bool g_in_mc_step = false;

void McStepOverride(lifted::Context& c) {
    if (g_in_mc_step) {
        F_002B3198(c);
        return;
    }

    g_in_mc_step = true;
    const u64 saved_ra = c.r[31];
    ps2host::Memory& mem = ps2host::GuestMemory();

    int stalled = 0;
    for (int iter = 0; iter < kMaxStepsPerCall; ++iter) {
        const McProgress before = ReadMcProgress(mem);
        c.r[31] = saved_ra;
        F_002B3198(c);

        // Return value in $v0: <= 0 means the MC op finished (0) or errored (< 0).
        if (s32(c.r[2]) <= 0) break;
        if (ps2host::StopRequested().load(std::memory_order_relaxed)) break;

        const McProgress after = ReadMcProgress(mem);
        if (after == before) {
            if (++stalled >= kMaxStalledSteps) break;
        } else {
            stalled = 0;
        }
    }

    c.r[31] = saved_ra;
    g_in_mc_step = false;
}

}  // namespace

void RegisterFastSaveOverrides() {
    for (const char* name : {"AC2AA_FAST_SAVE", "AC2_FAST_SAVE"}) {
        const char* env = std::getenv(name);
        if (env && std::strcmp(env, "0") == 0) return;
    }

    ps2host::Override(
        kAddrMcStep, McStepOverride,
        "AC2:AA fast memory card I/O: step MC state machine to completion without 1 KB/3-frame stalls");
}

}  // namespace ac2
