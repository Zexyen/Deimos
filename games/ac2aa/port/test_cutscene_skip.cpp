/*
 * Unit tests for games/ac2aa/port/cutscene_skip.cpp (SLUS_202.49).
 *
 * Build & run:
 *   clang++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iengine/host/include -Iengine/runtime/include \
 *       games/ac2aa/port/cutscene_skip.cpp \
 *       games/ac2aa/port/test_cutscene_skip.cpp -o /tmp/test_cutscene_skip && /tmp/test_cutscene_skip
 */

#include "cutscene_skip.h"
#include "high_fps.h"
#include "widescreen.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>

#include "ps2host/host.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2rt/generated.h"
#include "ps2rt/lifted.h"

namespace {

constexpr u32 kGpBase = 0x004DEA70u;
constexpr u32 kGpVif1TerrainPtr = 0xFFFFA810u;

constexpr u32 kGameStateBase = 0x002FD2F0u;
constexpr u32 kInputLocked = kGameStateBase + 0x11Cu;
constexpr u32 kMissionState = kGameStateBase + 0x11Du;
constexpr u32 kFadeCounter = kGameStateBase + 0x11Eu;
constexpr u32 kFadeStep = kGameStateBase + 0x120u;
constexpr u32 kMissionExit = kGameStateBase + 0x122u;
constexpr u32 kMissionEndFlag = kGameStateBase + 0x126u;
constexpr u32 kGameMode = kGameStateBase + 0x132u;

constexpr u32 kHudStartBanner = 0x0043EEE0u;
constexpr u32 kMessageBoxBase = 0x00459E00u;
constexpr u32 kMessageVoiceSlot = kMessageBoxBase + 0x10Cu;

constexpr u32 kRaMissionVsync = 0x00108480u;
constexpr u32 kRaMissionGsSetup = 0x001084B4u;
constexpr u32 kRaMissionTerrainBuild = 0x001084E8u;
constexpr u32 kRaMissionPadUpdate = 0x00108530u;
constexpr u32 kRaMissionPauseCheck = 0x00108638u;
constexpr u32 kRaMissionSoundTick = 0x001087E4u;
constexpr u32 kRaMissionBgmPoll = 0x001087ECu;
constexpr u32 kRaMissionSceneRender = 0x00108820u;
constexpr u32 kRaMissionHudRender = 0x001088DCu;
constexpr u32 kRaMissionMsgRender = 0x00108920u;

constexpr u32 kAddrVsyncSwap = 0x0010AE08u;
constexpr u32 kAddrGsSetup = 0x001113F8u;
constexpr u32 kAddrTerrainBuild = 0x00134170u;
constexpr u32 kAddrPadUpdate = 0x002AC610u;
constexpr u32 kAddrPauseCheck = 0x001089F8u;
constexpr u32 kAddrSoundTick = 0x0019EAA0u;
constexpr u32 kAddrBgmPoll = 0x0019F2A0u;
constexpr u32 kAddrSceneRender = 0x00130BD8u;
constexpr u32 kAddrHudRender = 0x00116628u;
constexpr u32 kAddrMsgRender = 0x001A16D0u;
constexpr u32 kAddrQueueDialogMsg = 0x001A1508u;
constexpr u32 kAddrAllocSfxVoice = 0x0019FA40u;
constexpr u32 kAddrOpBgmFadeOut = 0x001BDA20u;

constexpr u32 kButtonsAddr = 0x00600000u;
constexpr u32 kInvPrevAddr = 0x00600010u;
constexpr u32 kBgmFadeSlotAddr = 0x00600100u;

ps2host::Memory g_mem;
std::map<u32, ps2host::GuestFunction> g_overrides;
std::atomic<bool> g_stop_requested{false};
bool g_pc_menu_open = false;

int g_vsync_calls = 0;
int g_gs_setup_calls = 0;
int g_terrain_calls = 0;
int g_pad_calls = 0;
int g_pause_calls = 0;
u32 g_pause_buttons_seen = 0;
int g_sound_calls = 0;
int g_bgm_poll_calls = 0;
int g_scene_calls = 0;
int g_hud_calls = 0;
int g_msg_calls = 0;
int g_queue_dialog_calls = 0;
int g_alloc_sfx_calls = 0;
int g_op_bgm_fade_calls = 0;
int g_stop_voice_calls = 0;
u32 g_stop_voice_arg0 = 0xFFFFFFFFu;
int g_clear_msg_calls = 0;
int g_bgm_stop_calls = 0;
int g_high_fps_cutscene_start_calls = 0;

int g_failures = 0;

void Check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

lifted::Context MakeCtx(u32 ra) {
    lifted::Context c{};
    c.r[28] = kGpBase;
    c.r[29] = 0x01EFF000u;
    c.r[31] = ra;
    return c;
}

void ResetCounts() {
    g_vsync_calls = 0;
    g_gs_setup_calls = 0;
    g_terrain_calls = 0;
    g_pad_calls = 0;
    g_pause_calls = 0;
    g_pause_buttons_seen = 0;
    g_sound_calls = 0;
    g_bgm_poll_calls = 0;
    g_scene_calls = 0;
    g_hud_calls = 0;
    g_msg_calls = 0;
    g_queue_dialog_calls = 0;
    g_alloc_sfx_calls = 0;
    g_op_bgm_fade_calls = 0;
    g_stop_voice_calls = 0;
    g_stop_voice_arg0 = 0xFFFFFFFFu;
    g_clear_msg_calls = 0;
    g_bgm_stop_calls = 0;
    g_high_fps_cutscene_start_calls = 0;
}

void ResetState() {
    ResetCounts();
    g_pc_menu_open = false;
    g_mem.Write(kGameMode, 0u, 1);
    g_mem.Write(kMissionExit, 0u, 1);
    g_mem.Write(kMissionEndFlag, 0u, 1);
    g_mem.Write(kMissionState, 0u, 1);
    g_mem.Write(kFadeCounter, 0u, 2);
    g_mem.Write(kFadeStep, 0u, 1);
    g_mem.Write(kInputLocked, 0u, 1);
    g_mem.Write(kHudStartBanner, 0u, 1);
    g_mem.Write(kMessageVoiceSlot, 0u, 4);
    g_mem.Write(kButtonsAddr, 0u, 4);
    g_mem.Write(kInvPrevAddr, 0xFFFFFFFFu, 4);

    // Leave mission loop once to reset internal cutscene_skip state cleanly.
    auto leave = MakeCtx(0x00101234u);
    g_overrides.at(kAddrVsyncSwap)(leave);
    ResetCounts();
}

void CallPause(u32 buttons, u32 inv_prev) {
    g_mem.Write(kButtonsAddr, buttons, 4);
    g_mem.Write(kInvPrevAddr, inv_prev, 4);
    auto c = MakeCtx(kRaMissionPauseCheck);
    c.r[4] = kButtonsAddr;
    c.r[5] = kInvPrevAddr;
    g_overrides.at(kAddrPauseCheck)(c);
}

void TestCutsceneSkipEndToEnd() {
    ResetState();
    // Active scripted cutscene with voice slot 4 playing.
    g_mem.Write(kInputLocked, 1u, 1);
    g_mem.Write(kMessageVoiceSlot, 4u, 4);

    // Rising edge of Start (0x8) during cutscene stops voice, clears msg box,
    // suppresses Start into F_001089F8, and queues skip for the next VSync.
    CallPause(0x8u, 0xFFFFFFFFu);
    Check(g_stop_voice_calls == 1 && g_stop_voice_arg0 == 3u, "Start press stops voice slot (slot-1)");
    Check(g_clear_msg_calls == 1, "Start press clears dialogue message box");
    Check(g_pause_calls == 1 && (g_pause_buttons_seen & 0x8u) == 0u, "Start masked from F_001089F8 on trigger frame");
    Check(g_mem.Read(kButtonsAddr, 4) == 0x8u, "buttons buffer restored after F_001089F8");
    Check(!ac2::CutsceneSkipActive(), "skip does not activate until next VSync boundary");

    // Dialogue queued before next VSync is already suppressed.
    {
        auto dc = MakeCtx(0x001BC8F0u);
        g_overrides.at(kAddrQueueDialogMsg)(dc);
        Check(g_queue_dialog_calls == 0, "dialogue queued after skip request is suppressed");
    }

    // Next mission VSync enters headless fast-forward without calling F_0010AE08.
    {
        auto vc = MakeCtx(kRaMissionVsync);
        g_overrides.at(kAddrVsyncSwap)(vc);
        Check(ac2::CutsceneSkipActive(), "skip activates at next mission VSync");
        Check(g_vsync_calls == 0, "VSync swap skipped during fast-forward");
        Check(g_high_fps_cutscene_start_calls == 1, "HighFpsOnCutsceneSkipStart notified on skip entry");
    }

    // All rendering, pad, sound, dialogue, and SFX hooks are bypassed while skipping.
    g_mem.Write(kGpBase + kGpVif1TerrainPtr, 0x12345678u, 4);
    {
        auto c = MakeCtx(kRaMissionGsSetup);
        g_overrides.at(kAddrGsSetup)(c);
        c = MakeCtx(kRaMissionTerrainBuild);
        g_overrides.at(kAddrTerrainBuild)(c);
        c = MakeCtx(kRaMissionPadUpdate);
        g_overrides.at(kAddrPadUpdate)(c);
        c = MakeCtx(kRaMissionSoundTick);
        g_overrides.at(kAddrSoundTick)(c);
        c = MakeCtx(kRaMissionBgmPoll);
        g_overrides.at(kAddrBgmPoll)(c);
        c = MakeCtx(kRaMissionSceneRender);
        g_overrides.at(kAddrSceneRender)(c);
        c = MakeCtx(kRaMissionHudRender);
        g_overrides.at(kAddrHudRender)(c);
        c = MakeCtx(kRaMissionMsgRender);
        g_overrides.at(kAddrMsgRender)(c);
        c = MakeCtx(0x001BC8F0u);
        g_overrides.at(kAddrQueueDialogMsg)(c);
        c = MakeCtx(0x00190000u);
        g_overrides.at(kAddrAllocSfxVoice)(c);
        Check(c.r[2] == 0x52ull, "AllocSfxVoice returns 0x52 (no channel) while skipping");
    }
    Check(g_gs_setup_calls == 0 && g_terrain_calls == 0 && g_pad_calls == 0 && g_sound_calls == 0 &&
              g_bgm_poll_calls == 0 && g_scene_calls == 0 && g_hud_calls == 0 && g_msg_calls == 0 &&
              g_queue_dialog_calls == 0 && g_alloc_sfx_calls == 0,
          "all render/pad/audio/dialog/sfx calls omitted while skipping");
    Check(g_mem.Read(kGpBase + kGpVif1TerrainPtr, 4) == 0u, "terrain VIF1 chain pointer cleared while skipping");

    // Cutscene ends (player input unlocked): next VSync exits fast-forward and resumes rendering.
    g_mem.Write(kInputLocked, 0u, 1);
    {
        auto vc = MakeCtx(kRaMissionVsync);
        g_overrides.at(kAddrVsyncSwap)(vc);
        Check(!ac2::CutsceneSkipActive(), "skip exits when input_locked becomes 0");
        Check(g_vsync_calls == 1, "normal VSync swap resumes on exit frame");
    }

    // While Start is still held after skip ends, PauseCheck continues masking Start.
    g_pause_calls = 0;
    g_pause_buttons_seen = 0xFFFFFFFFu;
    CallPause(0x8u, 0xFFFFFFFFu);
    Check(g_pause_calls == 1 && (g_pause_buttons_seen & 0x8u) == 0u,
          "Start remains suppressed until released after cutscene ends");

    // Release Start, then press again: normal pause menu now sees Start.
    CallPause(0x0u, 0xFFFFFFF7u);
    g_pause_buttons_seen = 0u;
    CallPause(0x8u, 0xFFFFFFFFu);
    Check((g_pause_buttons_seen & 0x8u) == 0x8u, "Start reaches pause check again after release");
}

void TestFadeStateMachineMatchesAc2aa() {
    ResetState();
    g_mem.Write(kInputLocked, 1u, 1);
    CallPause(0x8u, 0xFFFFFFFFu);
    auto vc = MakeCtx(kRaMissionVsync);
    g_overrides.at(kAddrVsyncSwap)(vc);
    Check(ac2::CutsceneSkipActive(), "fade test entered skipping mode");

    // AC2:AA state 2 (fade-in): advances counter by step and clears state to 0 at 0xFF.
    g_mem.Write(kMissionState, 2u, 1);
    g_mem.Write(kFadeCounter, 250u, 2);
    g_mem.Write(kFadeStep, 8u, 1);
    auto fc = MakeCtx(0x0010886Cu);
    Check(ac2::CutsceneSkipOnFadeRender(fc), "state 2 handled during skip");
    Check(g_mem.Read(kMissionState, 1) == 0u && g_mem.Read(kFadeCounter, 2) == 0xFFu,
          "AC2:AA state 2 clears mission_state to 0 and clamps counter to 0xFF");

    // AC2:AA state 1 (fade-out): clamps counter to 0xFF and keeps state at 1.
    g_mem.Write(kMissionState, 1u, 1);
    g_mem.Write(kFadeCounter, 250u, 2);
    g_mem.Write(kFadeStep, 8u, 1);
    Check(ac2::CutsceneSkipOnFadeRender(fc), "state 1 handled during skip");
    Check(g_mem.Read(kMissionState, 1) == 1u && g_mem.Read(kFadeCounter, 2) == 0xFFu,
          "AC2:AA state 1 keeps mission_state=1 and clamps counter to 0xFF");

    // AC2:AA state 6 (white fade): clamps counter to 0xFF and keeps state at 6.
    g_mem.Write(kMissionState, 6u, 1);
    g_mem.Write(kFadeCounter, 240u, 2);
    g_mem.Write(kFadeStep, 20u, 1);
    Check(ac2::CutsceneSkipOnFadeRender(fc), "state 6 handled during skip");
    Check(g_mem.Read(kMissionState, 1) == 6u && g_mem.Read(kFadeCounter, 2) == 0xFFu,
          "AC2:AA state 6 keeps mission_state=6 and clamps counter to 0xFF");

    // State 0 resets fade counter to 0.
    g_mem.Write(kMissionState, 0u, 1);
    g_mem.Write(kFadeCounter, 123u, 2);
    Check(ac2::CutsceneSkipOnFadeRender(fc), "state 0 handled during skip");
    Check(g_mem.Read(kFadeCounter, 2) == 0u, "state 0 clears fade counter to 0");

    // Mission-ending state 3 falls through to F_00130C60.
    g_mem.Write(kMissionState, 3u, 1);
    Check(!ac2::CutsceneSkipOnFadeRender(fc), "mission-ending state 3 falls through to F_00130C60");
}

void TestOp55BgmFadeOutAndBannerExclusions() {
    ResetState();
    // Arena/VS countdown banner (0x0043EEE0 != 0) must not trigger cutscene skip.
    g_mem.Write(kInputLocked, 1u, 1);
    g_mem.Write(kHudStartBanner, 1u, 1);
    CallPause(0x8u, 0xFFFFFFFFu);
    auto vc = MakeCtx(kRaMissionVsync);
    g_overrides.at(kAddrVsyncSwap)(vc);
    Check(!ac2::CutsceneSkipActive(), "Arena/VS start banner does not trigger cutscene skip");

    // Clear banner, enter skip, and verify OP_55 BGM fade-out completes on exact frame 60.
    g_mem.Write(kHudStartBanner, 0u, 1);
    CallPause(0x8u, 0xFFFFFFFFu);
    g_overrides.at(kAddrVsyncSwap)(vc);
    Check(ac2::CutsceneSkipActive(), "entered skipping mode for OP_55 test");

    g_mem.Write(kBgmFadeSlotAddr + 0x00u, 1u, 4);
    g_mem.Write(kBgmFadeSlotAddr + 0x84u, 0u, 4);
    g_mem.Write(kBgmFadeSlotAddr + 0x8Cu, 0u, 4);
    for (int i = 0; i < 59; ++i) {
        auto bc = MakeCtx(0x001BAE00u);
        bc.r[4] = kBgmFadeSlotAddr;
        g_overrides.at(kAddrOpBgmFadeOut)(bc);
    }
    Check(g_bgm_stop_calls == 0 && g_mem.Read(kBgmFadeSlotAddr, 4) == 1u,
          "OP_55 keeps slot active for first 59 frames without stopping BGM");
    {
        auto bc = MakeCtx(0x001BAE00u);
        bc.r[4] = kBgmFadeSlotAddr;
        g_overrides.at(kAddrOpBgmFadeOut)(bc);
    }
    Check(g_bgm_stop_calls == 1 && g_mem.Read(kBgmFadeSlotAddr, 4) == 0u && g_op_bgm_fade_calls == 0,
          "OP_55 stops BGM via F_0019F428 and clears slot on frame 60");
}

}  // namespace

namespace generated {
u8* ram_base = nullptr;
u8* scratchpad_base = nullptr;
bool ram_watched = false;
}  // namespace generated

namespace ps2host {

Memory::Memory() : rdram_(kRdramSize, 0u) {
    generated::ram_base = rdram_.data();
    generated::scratchpad_base = scratchpad_.data();
}

u8* Memory::Translate(u32 address, u32 size) {
    const u32 off = address & 0x01FFFFFFu;
    return off + size <= rdram_.size() ? rdram_.data() + off : nullptr;
}

u64 Memory::Read(u32 address, u32 size) {
    const u8* p = Translate(address, size);
    if (!p) return 0;
    u64 v = 0;
    std::memcpy(&v, p, size);
    return v;
}

void Memory::Write(u32 address, u64 value, u32 size) {
    if (u8* p = Translate(address, size)) std::memcpy(p, &value, size);
}

Memory& GuestMemory() { return g_mem; }
void Override(u32 address, GuestFunction fn, const char*) { g_overrides[address] = fn; }
std::atomic<bool>& StopRequested() { return g_stop_requested; }
bool WindowClosed() { return false; }
bool PcMenuOpen() { return g_pc_menu_open; }
void KeepWindowAnswering() {}

}  // namespace ps2host

namespace ac2 {
void WidescreenOnFrame() {}
void HighFpsOnVsyncSwap(lifted::Context&, bool, bool) {}
void HighFpsAfterVsyncSwap(lifted::Context&, bool, bool) {}
bool HighFpsShouldSkipStep() { return false; }
bool HighFpsOnTerrainBuild(lifted::Context&) { return false; }
bool HighFpsOnSceneRender(lifted::Context&) { return false; }
bool HighFpsOnHudRender(lifted::Context&) { return false; }
bool HighFpsOnMsgRender(lifted::Context&) { return false; }
void HighFpsOnCutsceneSkipStart() { ++g_high_fps_cutscene_start_calls; }
}  // namespace ac2

void F_0010AE08(lifted::Context&) { ++g_vsync_calls; }
void F_001113F8(lifted::Context&) { ++g_gs_setup_calls; }
void F_00134170(lifted::Context&) { ++g_terrain_calls; }
void F_002AC610(lifted::Context&) { ++g_pad_calls; }
void F_001089F8(lifted::Context& c) {
    ++g_pause_calls;
    g_pause_buttons_seen = u32(g_mem.Read(u32(c.r[4]), 4));
}
void F_0019EAA0(lifted::Context&) { ++g_sound_calls; }
void F_0019F2A0(lifted::Context&) { ++g_bgm_poll_calls; }
void F_00130BD8(lifted::Context&) { ++g_scene_calls; }
void F_00116628(lifted::Context&) { ++g_hud_calls; }
void F_001A16D0(lifted::Context&) { ++g_msg_calls; }
void F_001A1508(lifted::Context&) { ++g_queue_dialog_calls; }
void F_0019FA40(lifted::Context&) { ++g_alloc_sfx_calls; }
void F_001BDA20(lifted::Context&) { ++g_op_bgm_fade_calls; }
void F_001A0248(lifted::Context& c) {
    ++g_stop_voice_calls;
    g_stop_voice_arg0 = u32(c.r[4]);
}
void F_001A1680(lifted::Context&) { ++g_clear_msg_calls; }
void F_0019F428(lifted::Context&) { ++g_bgm_stop_calls; }

int main() {
    ac2::RegisterCutsceneSkipOverrides();
    TestCutsceneSkipEndToEnd();
    TestFadeStateMachineMatchesAc2aa();
    TestOp55BgmFadeOutAndBannerExclusions();

    if (g_failures > 0) {
        std::fprintf(stderr, "%d test(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("All AC2:AA cutscene_skip tests passed.\n");
    return 0;
}
