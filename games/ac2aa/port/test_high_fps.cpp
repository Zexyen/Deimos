/*
 * Unit tests for games/ac2aa/port/high_fps.cpp (SLUS_202.49):
 *   - Non-step subtitle rendering (HighFpsOnMsgRender) dispatches 0x001A0BF0
 *     and 0x001A08C0 via lifted::Call so widescreen overrides run identically
 *     on step and non-step frames while preserving counter/state.
 *   - Object sort (F_00133E30), VU1 camera upload (F_0010EEC0 on gp[-0x57F8]),
 *     and primary VIF1 build (F_00134170(a0, a1)) are deferred until
 *     HighFpsOnSceneRender after PlaceSceneBetween(t), so ACs, 24 AC part
 *     tables, scene/prop/enemy objects, and RenderView/RenderViewProj use
 *     interpolated poses at picture time t before VIF1 kicks, and canonical
 *     RAM is restored right after SceneRender (F_00130BD8).
 *   - Booster flame scaled matrices (*(entry+0x20) for flags & 0x80) and
 *     particle TRS (+0x80/+0x90/+0xA0) interpolate smoothly and restore.
 *   - Post-SceneRender world markers (F_00123C10), fade state machine
 *     (F_00130C60), and FCS/lock-on reticles (F_00163128 across all three
 *     reticle modes F_00163618, F_00164098, F_00163298) interpolate cleanly,
 *     keep 60 Hz smoothing/fade timers exact, and restore canonical RAM.
 *   - Fullscreen distortion stages 72/74 redraw on non-step frames with their
 *     decay ramp preserved, VRAM-scrolling stages stay 60 Hz, and iLink/co-op
 *     (game_mode 1 or 5) and non-mission callers fall back to 60 Hz.
 *
 * Build & run:
 *   clang++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iengine/host/include -Iengine/runtime/include \
 *       games/ac2aa/port/cutscene_skip.cpp \
 *       games/ac2aa/port/high_fps.cpp \
 *       games/ac2aa/port/test_high_fps.cpp -o /tmp/test_high_fps && /tmp/test_high_fps
 */

#include "cutscene_skip.h"
#include "high_fps.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "ps2host/high_fps.h"
#include "ps2host/host.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2rt/generated.h"
#include "ps2rt/lifted.h"

void F_00125D60(lifted::Context& c);

namespace {

constexpr u32 kGpBase = 0x004B0000u;
constexpr u32 kGpStageId = 0xFFFFA764u;
constexpr u32 kGpFreezeCounter = 0xFFFFA79Cu;
constexpr u32 kGpVif1CamPtr = 0xFFFFA808u;
constexpr u32 kGpVif1TerrainPtr = 0xFFFFA810u;
constexpr u32 kGpAcCount = 0xFFFFA83Cu;
constexpr u32 kGpActivePlayer = 0xFFFFA844u;
constexpr u32 kGpSceneObjsPtr = 0xFFFFA854u;
constexpr u32 kGpPropObjsPtr = 0xFFFFA858u;
constexpr u32 kGpEnemyObjsPtr = 0xFFFFA85Cu;
constexpr u32 kGpMapHeaderPtr = 0xFFFFA928u;
constexpr u32 kGpParticleCount = 0xFFFFA9ACu;

constexpr u32 kStageHookTableAddr = 0x0044B8C0u;
constexpr u32 kStageDistortAmpAddr = 0x0044BC80u;
constexpr u32 kAddrStage72Distort = 0x0016A0A0u;
constexpr u32 kAddrStage74Distort = 0x0016A428u;
constexpr u32 kAddrStageVramScroll = 0x00168600u;

constexpr u32 kProjMatrixAddr = 0x002FBF80u;
constexpr u32 kRenderViewAddr = 0x002FC100u;
constexpr u32 kViewMatrixAddr = 0x002FC180u;
constexpr u32 kInvViewRotAddr = 0x002FC200u;
constexpr u32 kViewProjMatrixAddr = 0x002FC380u;
constexpr u32 kRenderViewProjAddr = 0x002FC500u;

constexpr u32 kGameStateBase = 0x002FD2F0u;
constexpr u32 kMissionStateAddr = kGameStateBase + 0x11Du;
constexpr u32 kGameModeAddr = kGameStateBase + 0x132u;
constexpr u32 kReplayStateAddr = kGameStateBase + 0x133u;
constexpr u32 kMsgHideFlagAddr = kGameStateBase + 0x135u;
constexpr u32 kGameStateSplitFlagAddr = kGameStateBase + 0x154u;
constexpr u32 kMessageShowFlagAddr = 0x0031A993u;
constexpr u32 kMessageBoxBase = 0x00459E00u;

constexpr u32 kAcArrayBase = 0x00306F40u;
constexpr u32 kAcStructStride = 0x3CA0u;
constexpr u32 kAcObjAddr = 0x0031B380u;
constexpr u32 kAcPart0Addr = 0x00332580u;
constexpr u32 kAcPart23Addr = 0x00332580u + 23u * 0x180u;
constexpr u32 kParticleListAddr = 0x0043D500u;
constexpr u32 kParticle0Addr = 0x00342900u;
constexpr u32 kParticle1Addr = 0x00342A80u;
constexpr u32 kParticle2Addr = 0x00342C00u;
constexpr u32 kBoosterMat0Addr = kAcArrayBase + 0x2470u;
constexpr u32 kBoosterMat1Addr = kAcArrayBase + 0x24E0u;
constexpr u32 kAcBoneBase = 0x00500000u;
constexpr u32 kAcPartBoneBase = 0x00502000u;
constexpr u32 kAcPart23BoneBase = 0x00504000u;
constexpr u32 kPropObjBase = 0x00510000u;
constexpr u32 kMapHeaderAddr = 0x00520000u;
constexpr u32 kVif1CamSentinel = 0x00600800u;
constexpr u32 kTerrainChainSentinel = 0x00601000u;

constexpr u32 kRaMissionVsync = 0x00108480u;
constexpr u32 kRaMissionVif1Cam = 0x001084DCu;
constexpr u32 kRaMissionTerrainBuild = 0x001084E8u;
constexpr u32 kRaMissionDynObjBuild = 0x00108504u;
constexpr u32 kRaMissionSceneRender = 0x00108820u;
constexpr u32 kRaMissionWorldMarkers = 0x00108864u;
constexpr u32 kRaMissionFadeRender = 0x0010886Cu;
constexpr u32 kRaMissionFcsRender = 0x0010889Cu;
constexpr u32 kRaMissionMsgRender = 0x00108920u;
constexpr u32 kRaScenePostAcGsState = 0x00113690u;
constexpr u32 kRaSceneRenderPostAc = 0x00130C48u;
constexpr u32 kRaAcUpdateWeapons = 0x0013F0D0u;
constexpr u32 kRaLockReticleProject0 = 0x00163688u;
constexpr u32 kRaLockReticleProject1 = 0x00164110u;
constexpr u32 kRaLockReticleProject2 = 0x00163340u;

constexpr u32 kAddrVsyncSwap = 0x0010AE08u;
constexpr u32 kAddrVif1Kick = 0x0010EEC0u;
constexpr u32 kAddrGsDrawState = 0x00111668u;
constexpr u32 kAddrScenePostAc = 0x00113380u;
constexpr u32 kAddrWorldMarkers = 0x00123C10u;
constexpr u32 kAddrSceneRender = 0x00130BD8u;
constexpr u32 kAddrFadeRender = 0x00130C60u;
constexpr u32 kAddrDynObjBuild = 0x00133E30u;
constexpr u32 kAddrTerrainBuild = 0x00134170u;
constexpr u32 kAddrAcPartUpdateA = 0x0013FE58u;
constexpr u32 kAddrAcBoneBuild = 0x00144828u;
constexpr u32 kAddrAcWeapons = 0x00150CF8u;
constexpr u32 kAddrFcsRender = 0x00163128u;
constexpr u32 kAddrMsgTextDraw = 0x001A08C0u;
constexpr u32 kAddrMsgBoxDraw = 0x001A0BF0u;
constexpr u32 kAddrMsgRender = 0x001A16D0u;

ps2host::Memory g_mem;
std::map<u32, ps2host::GuestFunction> g_overrides;
std::atomic<bool> g_stop_requested{false};

bool g_high_fps_active = false;
int g_next_steps = 1;
float g_picture_time = 1.0f;
int g_leave_calls = 0;

struct DispatchRecord {
    u32 target = 0;
    u32 ra = 0;
    u64 a0 = 0;
    u64 a1 = 0;
    u64 a2 = 0;
    u64 a3 = 0;
};
std::vector<DispatchRecord> g_dispatches;

int g_dynobj_build_calls = 0;
int g_terrain_build_calls = 0;
u64 g_terrain_a0_seen = 0;
u64 g_terrain_a1_seen = 0;
int g_vif1_cam_kick_calls = 0;
int g_vif1_terrain_kick_calls = 0;
float g_rview_tx_at_vif1_cam = -1.0f;
float g_rvp_tx_at_vif1_cam = -1.0f;
float g_ac_bone_x_at_terrain_build = -1.0f;
float g_part_bone_x_at_terrain_build = -1.0f;
float g_part23_bone_x_at_terrain_build = -1.0f;
float g_prop_x_at_terrain_build = -1.0f;
float g_ac_pos_x_at_terrain_build = -1.0f;
float g_rvp_tx_at_terrain_build = -1.0f;
float g_ac_bone00_x_at_vif1_kick = -1.0f;
float g_part_bone00_x_at_vif1_kick = -1.0f;
int g_scene_render_calls = 0;
int g_msg_render_orig_calls = 0;
int g_msg_box_override_calls = 0;
int g_msg_text_override_calls = 0;

// Captured state during F_00130BD8 (SceneRender) for booster tests.
bool g_enable_booster_probe = false;
float g_booster0_tx_at_render = -1.0f;
float g_booster0_sx_at_render = -1.0f;
float g_booster0_sz_at_render = -1.0f;
float g_booster1_tx_at_render = -1.0f;
float g_booster1_sz_at_render = -1.0f;
float g_part2_rot_x_at_render = 0.0f;
float g_part2_scale_x_at_render = 0.0f;

// Captured state during F_00163128 (post-SceneRender FCS/lock-on) & F_00123C10 (world markers).
int g_lock_reticle_mode = 0;
float g_ac_struct_pos_x_at_fcs = -1.0f;
float g_ac_pitch_at_fcs = 0.0f;
float g_ac_yaw_at_fcs = 0.0f;
float g_fcs_aim_yaw_at_fcs = 0.0f;
float g_slot0_pos_x_at_fcs = -1.0f;
u32 g_freeze_at_lock_reticle_draw = 99u;
s32 g_lock_reticle_drawn_x = -1;
s32 g_lock_reticle_drawn_y = -1;
int g_lock_reticle_draw_calls = 0;
float g_marker_rvp_tx_seen = -1.0f;
float g_marker_ac_pos_x_seen = -1.0f;
int g_fade_render_calls = 0;

int g_stage72_calls = 0;
int g_stage74_calls = 0;
int g_vram_scroll_calls = 0;

// Single-player F_00113380 / F_00150CF8 bone-sync simulation state.
bool g_simulate_sp_ac_post_pass = false;
int g_113380_ac_loop_runs = 0;
int g_113380_particle_draw_runs = 0;
u32 g_ac_count_at_particle_draw = 0;
int g_ac_bone_build_calls = 0;
int g_ac_part_update_calls = 0;
float g_ac_bone_x_at_weapons = -1.0f;

void WriteFloat(u32 addr, float v) {
    u8* p = g_mem.Translate(addr, 4);
    std::memcpy(p, &v, 4);
}

float ReadFloat(u32 addr) {
    float f = 0.0f;
    std::memcpy(&f, g_mem.Translate(addr, 4), 4);
    return f;
}

void MockStage72Distort(lifted::Context&) {
    ++g_stage72_calls;
    WriteFloat(kStageDistortAmpAddr + 0u, ReadFloat(kStageDistortAmpAddr + 0u) * 0.9f);
    WriteFloat(kStageDistortAmpAddr + 4u, ReadFloat(kStageDistortAmpAddr + 4u) * 0.9f);
}

void MockStage74Distort(lifted::Context&) {
    ++g_stage74_calls;
    WriteFloat(kStageDistortAmpAddr + 0u, ReadFloat(kStageDistortAmpAddr + 0u) * 0.9f);
    WriteFloat(kStageDistortAmpAddr + 4u, ReadFloat(kStageDistortAmpAddr + 4u) * 0.9f);
}

void MockStageVramScroll(lifted::Context&) { ++g_vram_scroll_calls; }

void MockMsgBoxOverride(lifted::Context&) { ++g_msg_box_override_calls; }
void MockMsgTextOverride(lifted::Context&) { ++g_msg_text_override_calls; }

void WriteScaledMat4(u32 addr, float sx, float sy, float sz, float yaw, float tx, float ty, float tz) {
    const float cy = std::cos(yaw);
    const float syaw = std::sin(yaw);
    float m[16] = {
        cy * sx,  0.0f, -syaw * sx, 0.0f,
        0.0f,     sy,    0.0f,      0.0f,
        syaw * sz, 0.0f, cy * sz,   0.0f,
        tx,       ty,    tz,        1.0f,
    };
    u8* p = g_mem.Translate(addr, 64);
    std::memcpy(p, m, 64);
}

void WriteIdentityMat4(u32 addr, float tx, float ty, float tz) {
    float m[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        tx,   ty,   tz,   1.0f,
    };
    u8* p = g_mem.Translate(addr, 64);
    std::memcpy(p, m, 64);
}

void WriteVec3(u32 addr, float x, float y, float z) {
    float v[3] = {x, y, z};
    u8* p = g_mem.Translate(addr, 12);
    std::memcpy(p, v, 12);
}

float RowLen3(u32 mat_addr, int row) {
    const float x = ReadFloat(mat_addr + u32(row * 16 + 0));
    const float y = ReadFloat(mat_addr + u32(row * 16 + 4));
    const float z = ReadFloat(mat_addr + u32(row * 16 + 8));
    return std::sqrt(x * x + y * y + z * z);
}

void CopyMat4(u32 dst, u32 src) {
    std::memcpy(g_mem.Translate(dst, 64), g_mem.Translate(src, 64), 64);
}

lifted::Context MakeCtx(u32 ra) {
    lifted::Context c{};
    c.r[28] = kGpBase;
    c.r[29] = 0x01EFF000u;
    c.r[31] = ra;
    return c;
}

int g_failures = 0;
bool g_interrupt_taken = false;
bool g_taken_before_wait = false;

void Check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void CheckNear(float got, float want, float eps, const char* msg) {
    if (!(std::fabs(got - want) <= eps)) {
        std::fprintf(stderr, "FAIL: %s (got %.4f, want %.4f)\n", msg, got, want);
        ++g_failures;
    }
}

void RunMockLockReticle(lifted::Context& c, u32 project_ra) {
    ++g_lock_reticle_draw_calls;
    const u32 gp = u32(c.r[28]);
    const u32 slot = u32(c.r[4]);
    const u32 freeze = u32(g_mem.Read(gp + kGpFreezeCounter, 4));
    g_freeze_at_lock_reticle_draw = freeze;

    const u32 scratch_out = 0x00602000u;
    lifted::Context pc = c;
    pc.r[4] = slot + 0x30u;
    pc.r[5] = scratch_out;
    pc.r[31] = project_ra;
    F_00125D60(pc);
    ac2::HighFpsOnLockReticleProject(project_ra, slot + 0x30u, scratch_out);

    s32 draw_x = s32(g_mem.Read(scratch_out + 0x0u, 4)) & ~0xF;
    s32 draw_y = s32(g_mem.Read(scratch_out + 0x4u, 4)) & ~0xF;
    if (freeze == 0u) {
        auto step_smooth = [](s32 prev, s32 raw) -> s32 {
            const s32 d = (raw - prev) >> 2;
            return (d == 0) ? raw : s32(float(prev) + float(d));
        };
        draw_x = step_smooth(s32(g_mem.Read(slot + 0x70u, 4)), draw_x);
        draw_y = step_smooth(s32(g_mem.Read(slot + 0x74u, 4)), draw_y);
        g_mem.Write(slot + 0x70u, u32(draw_x), 4);
        g_mem.Write(slot + 0x74u, u32(draw_y), 4);
    }
    g_lock_reticle_drawn_x = draw_x;
    g_lock_reticle_drawn_y = draw_y;
}

}  // namespace

// Minimal ps2host / generated / lifted stubs.
namespace generated {
u8* ram_base = nullptr;
u8* scratchpad_base = nullptr;
bool ram_watched = false;
}  // namespace generated

namespace lifted {
void Call(Context& c, u32 target) {
    g_dispatches.push_back(DispatchRecord{target, u32(c.r[31]), c.r[4], c.r[5], c.r[6], c.r[7]});
    auto it = g_overrides.find(target);
    if (it != g_overrides.end()) {
        it->second(c);
    }
}
void BudgetSpent(Context& c, u32) {
    c.attention = 0;
    g_interrupt_taken = true;
}
}  // namespace lifted

namespace ps2host {

Memory::Memory() : rdram_(kRdramSize, 0u) {
    generated::ram_base = rdram_.data();
    generated::scratchpad_base = scratchpad_.data();
}

u8* Memory::Translate(u32 address, u32 size) {
    if (address >= 0x70000000u && address < 0x70004000u) {
        const u32 off = address - 0x70000000u;
        return off + size <= scratchpad_.size() ? scratchpad_.data() + off : nullptr;
    }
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
void AddIdleLoop(u32) {}
InterruptWait::InterruptWait() { g_taken_before_wait = g_interrupt_taken; }
InterruptWait::~InterruptWait() = default;
std::atomic<bool>& StopRequested() { return g_stop_requested; }
bool WindowClosed() { return false; }
bool g_pc_menu_open = false;
int g_high_fps_steps_calls = 0;

bool PcMenuOpen() { return g_pc_menu_open; }
void KeepWindowAnswering() {}

void HighFpsConfigure(const HighFpsGame&) {}
bool HighFpsFrameSteps(u32, unsigned) { return true; }
void HighFpsStepped() {}
void HighFpsPicture() {}
int HighFpsSteps(unsigned, int) {
    ++g_high_fps_steps_calls;
    return g_next_steps;
}
void HighFpsBlank() {}
void HighFpsLeave(const char*) {
    g_high_fps_active = false;
    ++g_leave_calls;
}
bool HighFpsActive() { return g_high_fps_active; }
float HighFpsPictureTime() { return g_picture_time; }

}  // namespace ps2host

namespace ac2 {
void WidescreenOnFrame() {}
}  // namespace ac2

// Lifted guest function stubs for SLUS_202.49.
void F_00102BD0(lifted::Context&) {}
void F_001089F8(lifted::Context&) {}
void F_0010AE08(lifted::Context&) {}
void F_001113F8(lifted::Context&) {}
void F_00111668(lifted::Context&) {}
void F_00113380(lifted::Context& c) {
    const u32 gp = u32(c.r[28]);
    const s32 ac_count = s32(g_mem.Read(gp + kGpAcCount, 4));
    if (ac_count > 0) {
        ++g_113380_ac_loop_runs;
        for (s32 i = 0; i < ac_count; ++i) {
            const u32 ac = kAcArrayBase + u32(i) * kAcStructStride;
            const u32 ac_obj = u32(g_mem.Read(ac + 0xC44u, 4));
            if (ac_obj == 0u) continue;
            std::memcpy(g_mem.Translate(ac_obj + 0x10u, 16), g_mem.Translate(ac + 0x50u, 16), 16);
            std::memcpy(g_mem.Translate(ac_obj + 0x20u, 16), g_mem.Translate(ac + 0x60u, 16), 16);
            if (s8(g_mem.Read(kGameStateSplitFlagAddr, 1)) == 0) {
                lifted::Context sub = c;
                sub.r[4] = ac_obj;
                lifted::Call(sub, kAddrAcBoneBuild, 0x001135D0u);
                if (s16(g_mem.Read(ac + 0x762u, 2)) != 0) {
                    sub.r[4] = ac;
                    sub.r[5] = 0ull;
                    lifted::Call(sub, kAddrAcPartUpdateA, 0x00113608u);
                }
            }
        }
    }
    lifted::Context gs = c;
    lifted::Call(gs, kAddrGsDrawState, kRaScenePostAcGsState);
    ++g_113380_particle_draw_runs;
    g_ac_count_at_particle_draw = u32(g_mem.Read(gp + kGpAcCount, 4));
}
void F_00150CF8(lifted::Context&) { g_ac_bone_x_at_weapons = ReadFloat(kAcBoneBase + 0x40u + 0x30u); }
void F_0019F428(lifted::Context&) {}
void F_0019FA40(lifted::Context&) {}
void F_001A0248(lifted::Context&) {}
void F_001A1508(lifted::Context&) {}
void F_001A1680(lifted::Context&) {}
void F_001BDA20(lifted::Context&) {}
void F_0010EEC0(lifted::Context& c) {
    const u32 ptr = u32(c.r[4]);
    if (ptr == kVif1CamSentinel) {
        ++g_vif1_cam_kick_calls;
        g_rview_tx_at_vif1_cam = ReadFloat(kRenderViewAddr + 0x30u);
        g_rvp_tx_at_vif1_cam = ReadFloat(kRenderViewProjAddr + 0x30u);
    } else if (ptr == kTerrainChainSentinel) {
        ++g_vif1_terrain_kick_calls;
        g_ac_bone00_x_at_vif1_kick = ReadFloat(kAcBoneBase + 0x30u);
        g_part_bone00_x_at_vif1_kick = ReadFloat(kAcPartBoneBase + 0x30u);
    }
}
void F_00116628(lifted::Context&) {}
void F_00123C10(lifted::Context&) {
    g_marker_rvp_tx_seen = ReadFloat(kRenderViewProjAddr + 0x30u);
    g_marker_ac_pos_x_seen = ReadFloat(kAcObjAddr + 0x10u);
}
void F_00125D60(lifted::Context& c) {
    const u32 pos_ptr = u32(c.r[4]);
    const u32 out_ptr = u32(c.r[5]);
    float pos[4];
    std::memcpy(pos, g_mem.Translate(pos_ptr, 16), 16);
    float vp[16];
    std::memcpy(vp, g_mem.Translate(kRenderViewProjAddr, 64), 64);
    float clip[4];
    for (int col = 0; col < 4; ++col) {
        clip[col] = pos[0] * vp[col] + pos[1] * vp[4 + col] + pos[2] * vp[8 + col] + pos[3] * vp[12 + col];
    }
    const float q = 1.0f / clip[3];
    g_mem.Write(out_ptr + 0x0u, u32(s32(clip[0] * q * 16.0f)), 4);
    g_mem.Write(out_ptr + 0x4u, u32(s32(clip[1] * q * 16.0f)), 4);
    g_mem.Write(out_ptr + 0x8u, u32(s32(clip[2] * q * 16.0f)), 4);
}
void F_00130BD8(lifted::Context& c) {
    ++g_scene_render_calls;
    if (g_enable_booster_probe) {
        g_booster0_tx_at_render = ReadFloat(kBoosterMat0Addr + 0x30u);
        g_booster0_sx_at_render = RowLen3(kBoosterMat0Addr, 0);
        g_booster0_sz_at_render = RowLen3(kBoosterMat0Addr, 2);
        g_booster1_tx_at_render = ReadFloat(kBoosterMat1Addr + 0x30u);
        g_booster1_sz_at_render = RowLen3(kBoosterMat1Addr, 2);
        g_part2_rot_x_at_render = ReadFloat(kParticle2Addr + 0x90u);
        g_part2_scale_x_at_render = ReadFloat(kParticle2Addr + 0xA0u);
    }
    if (g_simulate_sp_ac_post_pass) {
        lifted::Context sub = c;
        lifted::Call(sub, kAddrScenePostAc, kRaSceneRenderPostAc);
    }
}
void F_00130C60(lifted::Context&) {
    ++g_fade_render_calls;
    const u16 ctr = u16(g_mem.Read(kMissionStateAddr + 1u, 2));
    g_mem.Write(kMissionStateAddr + 1u, ctr + 1u, 2);
    g_mem.Write(kMissionStateAddr + 5u, 1u, 1);  // +0x122 exit flag
    g_mem.Write(kReplayStateAddr + 0u, 2u, 1);   // +0x133
    g_mem.Write(kReplayStateAddr + 1u, 3u, 1);   // +0x134
}
void F_00133E30(lifted::Context&) { ++g_dynobj_build_calls; }
void F_00134170(lifted::Context& c) {
    ++g_terrain_build_calls;
    g_terrain_a0_seen = c.r[4];
    g_terrain_a1_seen = c.r[5];
    g_ac_bone_x_at_terrain_build = ReadFloat(kAcBoneBase + 0x40u + 0x30u);
    g_part_bone_x_at_terrain_build = ReadFloat(kAcPartBoneBase + 0x40u + 0x30u);
    g_part23_bone_x_at_terrain_build = ReadFloat(kAcPart23BoneBase + 0x40u + 0x30u);
    g_prop_x_at_terrain_build = ReadFloat(kPropObjBase + 0x10u);
    g_ac_pos_x_at_terrain_build = ReadFloat(kAcObjAddr + 0x10u);
    g_rvp_tx_at_terrain_build = ReadFloat(kRenderViewProjAddr + 0x30u);
    CopyMat4(kAcBoneBase, kAcBoneBase + 0x40u);
    CopyMat4(kAcPartBoneBase, kAcPartBoneBase + 0x40u);
    g_mem.Write(u32(c.r[28]) + kGpVif1TerrainPtr, kTerrainChainSentinel, 4);
}
void F_00163618(lifted::Context& c) { RunMockLockReticle(c, kRaLockReticleProject0); }
void F_00164098(lifted::Context& c) { RunMockLockReticle(c, kRaLockReticleProject1); }
void F_00163298(lifted::Context& c) { RunMockLockReticle(c, kRaLockReticleProject2); }
void F_00163128(lifted::Context& c) {
    const u32 ac = kAcArrayBase + u32(c.r[4]) * kAcStructStride;
    g_ac_struct_pos_x_at_fcs = ReadFloat(ac + 0x50u);
    g_ac_pitch_at_fcs = ReadFloat(ac + 0x30u);
    g_ac_yaw_at_fcs = ReadFloat(ac + 0x64u);
    g_fcs_aim_yaw_at_fcs = ReadFloat(ac + 0x108u);
    g_slot0_pos_x_at_fcs = ReadFloat(ac + 0x130u + 0x30u);

    lifted::Context lc = c;
    lc.r[4] = ac + 0x130u;
    lc.r[5] = 1u;
    lc.r[6] = 0u;
    auto fn = (g_lock_reticle_mode == 0)   ? F_00163618
              : (g_lock_reticle_mode == 1) ? F_00164098
                                           : F_00163298;
    if (!ac2::HighFpsOnLockReticleFunc(lc, fn)) {
        fn(lc);
    }
}
void F_0019EAA0(lifted::Context&) {}
void F_0019F2A0(lifted::Context&) {}
void F_001A16D0(lifted::Context&) { ++g_msg_render_orig_calls; }
void F_002AC610(lifted::Context&) {}
void F_002BACF8(lifted::Context&) {}

void F_00125D60(lifted::Context& c);

namespace {

void SetupAcAndCamera(float cam_tx, float ac_x, float part_x, float prop_x = 0.0f) {
    g_mem.Write(kGameModeAddr, 0u, 1);
    // Projection = identity so ViewProj == View.
    WriteIdentityMat4(kProjMatrixAddr, 0.0f, 0.0f, 0.0f);
    // View matrix: row 3 = (-eye_x, 0, 0, 1), so eye_x = -cam_tx.
    WriteIdentityMat4(kViewMatrixAddr, cam_tx, 0.0f, 0.0f);
    WriteIdentityMat4(kInvViewRotAddr, 0.0f, 0.0f, 0.0f);
    WriteIdentityMat4(kViewProjMatrixAddr, cam_tx, 0.0f, 0.0f);

    g_mem.Write(kGpBase + kGpVif1CamPtr, kVif1CamSentinel, 4);
    g_mem.Write(kGpBase + kGpAcCount, 1u, 4);
    g_mem.Write(kGpBase + kGpActivePlayer, 0u, 4);

    // Map header with 0 scene objs, 1 prop obj, 0 enemy objs.
    g_mem.Write(kGpBase + kGpMapHeaderPtr, kMapHeaderAddr, 4);
    g_mem.Write(kMapHeaderAddr + 0u, 0u, 2);
    g_mem.Write(kMapHeaderAddr + 2u, 1u, 2);
    g_mem.Write(kMapHeaderAddr + 4u, 0u, 2);
    g_mem.Write(kGpBase + kGpSceneObjsPtr, 0u, 4);
    g_mem.Write(kGpBase + kGpPropObjsPtr, kPropObjBase, 4);
    g_mem.Write(kGpBase + kGpEnemyObjsPtr, 0u, 4);
    WriteIdentityMat4(kPropObjBase + 0x40u, prop_x, 0.0f, 0.0f);
    WriteVec3(kPropObjBase + 0x10u, prop_x, 0.0f, 0.0f);

    // AC object at 0x0031B380 with 1 bone at kAcBoneBase.
    g_mem.Write(kAcObjAddr + 0x04u, 1u, 2);
    g_mem.Write(kAcObjAddr + 0xA0u, kAcBoneBase, 4);
    WriteVec3(kAcObjAddr + 0x10u, ac_x, 0.0f, 0.0f);
    WriteIdentityMat4(kAcBoneBase + 0x40u, ac_x, 0.0f, 0.0f);

    // AC part 0 (0x00332580) and part 23 (24th entry, 6*4 ACs).
    g_mem.Write(kAcPart0Addr + 0x04u, 1u, 2);
    g_mem.Write(kAcPart0Addr + 0xA0u, kAcPartBoneBase, 4);
    WriteIdentityMat4(kAcPartBoneBase + 0x40u, part_x, 0.0f, 0.0f);

    g_mem.Write(kAcPart23Addr + 0x04u, 1u, 2);
    g_mem.Write(kAcPart23Addr + 0xA0u, kAcPart23BoneBase, 4);
    WriteIdentityMat4(kAcPart23BoneBase + 0x40u, part_x + 5.0f, 0.0f, 0.0f);
}

void RunMissionFrame(bool active_high_fps, int steps, float t, float next_cam_tx, float next_ac_x, float next_part_x,
                     float next_prop_x = 0.0f) {
    g_high_fps_active = active_high_fps;
    g_next_steps = steps;
    g_picture_time = t;

    // 1. VsyncSwap (0x00108480)
    {
        auto c = MakeCtx(kRaMissionVsync);
        g_overrides.at(kAddrVsyncSwap)(c);
    }

    // 2. Game copies ViewProj -> RenderViewProj and View -> RenderView
    CopyMat4(kRenderViewProjAddr, kViewProjMatrixAddr);
    CopyMat4(kRenderViewAddr, kViewMatrixAddr);

    // 3. VU1 camera upload (0x001084DC)
    {
        auto c = MakeCtx(kRaMissionVif1Cam);
        c.r[4] = g_mem.Read(kGpBase + kGpVif1CamPtr, 4);
        g_overrides.at(kAddrVif1Kick)(c);
    }

    // 4. Terrain/AC/enemy build (0x001084E8) + immediate kick if pointer != 0
    {
        auto c = MakeCtx(kRaMissionTerrainBuild);
        c.r[4] = 1ull;
        c.r[5] = 2ull;  // active camera/player arg
        g_overrides.at(kAddrTerrainBuild)(c);
        const u32 chain = u32(g_mem.Read(kGpBase + kGpVif1TerrainPtr, 4));
        if (chain != 0u) {
            c.r[4] = chain;
            F_0010EEC0(c);
        }
    }

    // 5. Object depth-sort (0x00108504)
    {
        auto c = MakeCtx(kRaMissionDynObjBuild);
        g_overrides.at(kAddrDynObjBuild)(c);
    }

    // 6. Simulation step (runs only when gp + kGpFreezeCounter == 0)
    if (g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u) {
        SetupAcAndCamera(next_cam_tx, next_ac_x, next_part_x, next_prop_x);
    }

    // 7. SceneRender (0x00108820)
    {
        auto c = MakeCtx(kRaMissionSceneRender);
        c.r[4] = (g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u) ? 1u : 0u;
        g_overrides.at(kAddrSceneRender)(c);
    }
}

void LeaveMission() {
    auto leave_ctx = MakeCtx(0x00101234u);
    g_overrides.at(kAddrVsyncSwap)(leave_ctx);
}

void TestSubtitleDispatchesThroughOverrides() {
    g_msg_box_override_calls = 0;
    g_msg_text_override_calls = 0;
    g_overrides[kAddrMsgBoxDraw] = MockMsgBoxOverride;
    g_overrides[kAddrMsgTextDraw] = MockMsgTextOverride;

    SetupAcAndCamera(0.0f, 0.0f, 0.0f);
    RunMissionFrame(true, 0, 0.5f, 0.0f, 0.0f, 0.0f);
    Check(ac2::HighFpsShouldSkipStep(), "non-step frame sets HighFpsShouldSkipStep()");

    // Configure an active MESSAGE box in state 2 (box + text visible).
    g_mem.Write(kMsgHideFlagAddr, 0u, 1);
    g_mem.Write(kMessageShowFlagAddr, 1u, 1);
    g_mem.Write(kMessageBoxBase + 0xF8u, 2u, 2);   // state = 2
    g_mem.Write(kMessageBoxBase + 0xFCu, 42u, 4);  // counter = 42

    g_dispatches.clear();
    g_msg_render_orig_calls = 0;
    {
        auto c = MakeCtx(kRaMissionMsgRender);
        g_overrides.at(kAddrMsgRender)(c);
    }

    Check(g_msg_render_orig_calls == 0, "non-step MsgRender does not advance F_001A16D0 state");
    Check(g_mem.Read(kMessageBoxBase + 0xFCu, 4) == 42u, "non-step MsgRender preserves subtitle counter");
    Check(g_msg_box_override_calls == 1, "non-step state 2 invokes MsgBoxDraw override (0x001A0BF0)");
    Check(g_msg_text_override_calls == 1, "non-step state 2 invokes MsgTextDraw override (0x001A08C0)");
    Check(g_dispatches.size() == 2, "state 2 dispatches exactly 2 lifted::Call targets");
    if (g_dispatches.size() == 2) {
        Check(g_dispatches[0].target == kAddrMsgBoxDraw && g_dispatches[0].ra == 0x001A1874u &&
                  g_dispatches[0].a0 == 0x3E7u,
              "state 2 box call passes a0 = 0x3E7 and ra = 0x001A1874");
        Check(g_dispatches[1].target == kAddrMsgTextDraw && g_dispatches[1].ra == 0x001A1888u &&
                  g_dispatches[1].a0 == 0xAAu && g_dispatches[1].a1 == 0xA7u &&
                  g_dispatches[1].a2 == kMessageBoxBase && g_dispatches[1].a3 == 42u,
              "state 2 text call passes (0xAA, 0xA7, 0x00459E00, counter)");
    }

    // Verify state 1 (opening) and state 3 (closing).
    g_mem.Write(kMessageBoxBase + 0xF8u, 1u, 2);
    g_mem.Write(kMessageBoxBase + 0xFCu, 7u, 4);
    g_dispatches.clear();
    {
        auto c = MakeCtx(kRaMissionMsgRender);
        g_overrides.at(kAddrMsgRender)(c);
    }
    Check(g_msg_box_override_calls == 2 && g_msg_text_override_calls == 1,
          "state 1 dispatches only MsgBoxDraw override");
    Check(g_dispatches.size() == 1 && g_dispatches[0].target == kAddrMsgBoxDraw && g_dispatches[0].ra == 0x001A1794u &&
              g_dispatches[0].a0 == 7u,
          "state 1 passes current counter and ra = 0x001A1794");

    g_mem.Write(kMessageBoxBase + 0xF8u, 3u, 2);
    g_mem.Write(kMessageBoxBase + 0xFCu, 11u, 4);
    g_dispatches.clear();
    {
        auto c = MakeCtx(kRaMissionMsgRender);
        g_overrides.at(kAddrMsgRender)(c);
    }
    Check(g_msg_box_override_calls == 3 && g_msg_text_override_calls == 1,
          "state 3 dispatches only MsgBoxDraw override");
    Check(g_dispatches.size() == 1 && g_dispatches[0].target == kAddrMsgBoxDraw && g_dispatches[0].ra == 0x001A18D0u &&
              g_dispatches[0].a0 == 11u,
          "state 3 passes current counter and ra = 0x001A18D0");

    LeaveMission();
}

void TestAcAndPartBonesInterpolatedBeforeVif1Kick() {
    g_dynobj_build_calls = 0;
    g_terrain_build_calls = 0;
    g_vif1_cam_kick_calls = 0;
    g_vif1_terrain_kick_calls = 0;
    g_scene_render_calls = 0;

    SetupAcAndCamera(0.0f, 0.0f, 0.0f, 0.0f);

    // Step 1: advance canonical state to cam = -10, ac = 10, part = 20, prop = 30.
    RunMissionFrame(true, 1, 1.0f, -10.0f, 10.0f, 20.0f, 30.0f);
    Check(g_dynobj_build_calls == 1, "step 1 runs deferred F_00133E30 once");
    Check(g_vif1_cam_kick_calls == 1, "step 1 kicks deferred VU1 camera VIF1 once");
    Check(g_terrain_build_calls == 1, "step 1 runs deferred F_00134170 once");
    Check(g_terrain_a0_seen == 1ull && g_terrain_a1_seen == 2ull, "step 1 forwards F_00134170(a0, a1)");
    Check(g_vif1_terrain_kick_calls == 1, "step 1 kicks terrain VIF1 once");
    CheckNear(g_ac_bone00_x_at_vif1_kick, 10.0f, 1e-3f, "step 1 AC bone+0x00 matches step 1 pose");
    CheckNear(g_rview_tx_at_vif1_cam, -10.0f, 1e-3f, "step 1 RenderView 0x002FC100 aligned with View");
    CheckNear(g_rvp_tx_at_vif1_cam, -10.0f, 1e-3f, "step 1 RenderViewProj 0x002FC500 aligned with ViewProj");

    // Step 2 (STEP picture at t = 0.25): cam -12, ac 12, part 22, prop 34.
    RunMissionFrame(true, 1, 0.25f, -12.0f, 12.0f, 22.0f, 34.0f);
    Check(g_dynobj_build_calls == 2, "step 2 runs deferred F_00133E30 once");
    Check(g_vif1_cam_kick_calls == 2, "step 2 kicks deferred VU1 camera VIF1 once");
    Check(g_terrain_build_calls == 2, "step 2 runs deferred F_00134170 once");
    Check(g_vif1_terrain_kick_calls == 2, "step 2 kicks terrain VIF1 once");
    CheckNear(g_rview_tx_at_vif1_cam, -10.5f, 1e-3f, "step 2 VU1 cam upload sees interpolated RenderView (t=0.25)");
    CheckNear(g_rvp_tx_at_vif1_cam, -10.5f, 1e-3f, "step 2 VU1 cam upload sees interpolated RenderViewProj (t=0.25)");
    CheckNear(g_ac_bone_x_at_terrain_build, 10.5f, 1e-3f, "step 2 F_00134170 sees interpolated AC bone+0x40 (t=0.25)");
    CheckNear(g_part_bone_x_at_terrain_build, 20.5f, 1e-3f, "step 2 F_00134170 sees interpolated AC part 0 bone+0x40");
    CheckNear(g_part23_bone_x_at_terrain_build, 25.5f, 1e-3f, "step 2 F_00134170 sees interpolated AC part 23 bone+0x40");
    CheckNear(g_prop_x_at_terrain_build, 31.0f, 1e-3f, "step 2 F_00134170 sees interpolated prop array pos+0x10");
    CheckNear(g_ac_pos_x_at_terrain_build, 10.5f, 1e-3f, "step 2 F_00134170 sees interpolated AC pos+0x10");
    CheckNear(g_rvp_tx_at_terrain_build, -10.5f, 1e-3f, "step 2 F_00134170 sees interpolated camera 0x002FC500");
    CheckNear(g_ac_bone00_x_at_vif1_kick, 10.5f, 1e-3f, "step 2 VIF1 kick renders interpolated AC bone+0x00 (t=0.25)");
    CheckNear(g_part_bone00_x_at_vif1_kick, 20.5f, 1e-3f, "step 2 VIF1 kick renders interpolated part bone+0x00");
    // Canonical RAM must be restored right after SceneRender.
    CheckNear(ReadFloat(kRenderViewAddr + 0x30u), -10.0f, 1e-3f, "step 2 restores pre-place RenderView");
    CheckNear(ReadFloat(kViewMatrixAddr + 0x30u), -12.0f, 1e-3f, "step 2 restores canonical View");
    CheckNear(ReadFloat(kAcBoneBase + 0x40u + 0x30u), 12.0f, 1e-3f, "step 2 restores canonical AC bone+0x40");
    CheckNear(ReadFloat(kAcPart23BoneBase + 0x40u + 0x30u), 27.0f, 1e-3f, "step 2 restores canonical part 23 bone+0x40");
    CheckNear(ReadFloat(kPropObjBase + 0x10u), 34.0f, 1e-3f, "step 2 restores canonical prop pos+0x10");

    // Frame 3 (NON-STEP picture at t = 0.75): canonical stays at cam=-12, ac=12, part=22, prop=34.
    RunMissionFrame(true, 0, 0.75f, -999.0f, 999.0f, 999.0f, 999.0f);
    Check(g_vif1_cam_kick_calls == 3, "non-step frame kicks deferred VU1 camera VIF1 once");
    Check(g_terrain_build_calls == 3, "non-step frame runs deferred F_00134170 once");
    Check(g_vif1_terrain_kick_calls == 3, "non-step frame kicks terrain VIF1 once");
    Check(g_scene_render_calls == 3, "SceneRender ran once per frame");
    CheckNear(g_rview_tx_at_vif1_cam, -11.5f, 1e-3f, "non-step VU1 cam upload sees interpolated RenderView (t=0.75)");
    CheckNear(g_ac_bone00_x_at_vif1_kick, 11.5f, 1e-3f, "non-step VIF1 kick renders interpolated AC bone+0x00 (t=0.75)");
    CheckNear(g_part_bone00_x_at_vif1_kick, 21.5f, 1e-3f, "non-step VIF1 kick renders interpolated part bone+0x00");
    CheckNear(g_prop_x_at_terrain_build, 33.0f, 1e-3f, "non-step F_00134170 sees interpolated prop pos+0x10 (t=0.75)");
    CheckNear(ReadFloat(kAcBoneBase + 0x40u + 0x30u), 12.0f, 1e-3f, "non-step restores canonical AC bone+0x40");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 12.0f, 1e-3f, "non-step restores canonical AC pos+0x10");

    LeaveMission();
}

void TestBoosterFlameMatrixInterpolatedAndRestored() {
    g_enable_booster_probe = true;

    auto setup_boosters = [](float cam_tx, float ac_x, float sx0, float sz0, float yaw0, float sz1, float rot2,
                             float scale2) {
        SetupAcAndCamera(cam_tx, ac_x, ac_x);

        g_mem.Write(kGpBase + kGpParticleCount, 3u, 4);
        g_mem.Write(kParticleListAddr + 0x0u, kParticle0Addr, 4);
        g_mem.Write(kParticleListAddr + 0x4u, kParticle1Addr, 4);
        g_mem.Write(kParticleListAddr + 0x8u, kParticle2Addr, 4);

        g_mem.Write(kParticle0Addr + 0x00u, 10u, 2);
        g_mem.Write(kParticle0Addr + 0x0Cu, 0x81u, 1);
        g_mem.Write(kParticle0Addr + 0x20u, kBoosterMat0Addr, 4);
        WriteScaledMat4(kBoosterMat0Addr, sx0, 2.0f, sz0, yaw0, ac_x, 1.0f, 0.0f);

        g_mem.Write(kParticle1Addr + 0x00u, 11u, 2);
        g_mem.Write(kParticle1Addr + 0x0Cu, 0x81u, 1);
        g_mem.Write(kParticle1Addr + 0x20u, kBoosterMat1Addr, 4);
        WriteScaledMat4(kBoosterMat1Addr, sz1 > 0.0f ? 1.0f : 0.0f, sz1 > 0.0f ? 1.0f : 0.0f, sz1, 0.0f, ac_x, 0.5f,
                        0.0f);

        g_mem.Write(kParticle2Addr + 0x00u, 12u, 2);
        g_mem.Write(kParticle2Addr + 0x0Cu, 0x01u, 1);
        WriteVec3(kParticle2Addr + 0x80u, ac_x, 0.0f, 0.0f);
        WriteVec3(kParticle2Addr + 0x90u, rot2, 0.0f, 0.0f);
        WriteVec3(kParticle2Addr + 0xA0u, scale2, 1.0f, 1.0f);
    };

    auto run_step = [&](bool step, float t, float cam_tx, float ac_x, float sx0, float sz0, float yaw0, float sz1,
                        float rot2, float scale2) {
        g_high_fps_active = true;
        g_next_steps = step ? 1 : 0;
        g_picture_time = t;
        {
            auto c = MakeCtx(kRaMissionVsync);
            g_overrides.at(kAddrVsyncSwap)(c);
        }
        CopyMat4(kRenderViewProjAddr, kViewProjMatrixAddr);
        CopyMat4(kRenderViewAddr, kViewMatrixAddr);
        {
            auto c = MakeCtx(kRaMissionTerrainBuild);
            c.r[4] = 1ull;
            c.r[5] = 0ull;
            g_overrides.at(kAddrTerrainBuild)(c);
        }
        if (g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u) {
            setup_boosters(cam_tx, ac_x, sx0, sz0, yaw0, sz1, rot2, scale2);
        }
        {
            auto c = MakeCtx(kRaMissionSceneRender);
            c.r[4] = (g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u) ? 1u : 0u;
            g_overrides.at(kAddrSceneRender)(c);
        }
    };

    setup_boosters(0.0f, 0.0f, 1.0f, 4.0f, 0.0f, 0.0f, 3.0f, 1.0f);
    run_step(true, 1.0f, -10.0f, 10.0f, 1.0f, 4.0f, 0.0f, 0.0f, 3.0f, 1.0f);

    run_step(true, 0.25f, -12.0f, 12.0f, 2.0f, 8.0f, 0.4f, 4.0f, -3.0f, 5.0f);
    CheckNear(g_booster0_tx_at_render, 10.5f, 1e-3f, "step 2 booster0 translation interpolated (t=0.25)");
    CheckNear(g_booster0_sx_at_render, 1.25f, 1e-3f, "step 2 booster0 X scale interpolated (t=0.25)");
    CheckNear(g_booster0_sz_at_render, 5.0f, 1e-3f, "step 2 booster0 Z scale interpolated (t=0.25)");
    CheckNear(g_booster1_tx_at_render, 10.5f, 1e-3f, "step 2 igniting booster1 translation interpolated (t=0.25)");
    CheckNear(g_booster1_sz_at_render, 1.0f, 1e-3f, "step 2 igniting booster1 Z scale interpolated from 0 (t=0.25)");
    CheckNear(g_part2_scale_x_at_render, 2.0f, 1e-3f, "step 2 particle2 scale interpolated (t=0.25)");
    Check(g_part2_rot_x_at_render > 3.0f && g_part2_rot_x_at_render < 3.15f,
          "step 2 particle2 angle wraps shortest path across pi");
    CheckNear(ReadFloat(kBoosterMat0Addr + 0x30u), 12.0f, 1e-3f, "step 2 restores canonical booster0 tx");
    CheckNear(RowLen3(kBoosterMat0Addr, 2), 8.0f, 1e-3f, "step 2 restores canonical booster0 sz");
    CheckNear(ReadFloat(kParticle2Addr + 0xA0u), 5.0f, 1e-3f, "step 2 restores canonical particle2 scale");

    run_step(false, 0.75f, -999.0f, 999.0f, 99.0f, 99.0f, 0.0f, 99.0f, 0.0f, 99.0f);
    CheckNear(g_booster0_tx_at_render, 11.5f, 1e-3f, "non-step booster0 translation interpolated (t=0.75)");
    CheckNear(g_booster0_sx_at_render, 1.75f, 1e-3f, "non-step booster0 X scale interpolated (t=0.75)");
    CheckNear(g_booster0_sz_at_render, 7.0f, 1e-3f, "non-step booster0 Z scale interpolated (t=0.75)");
    CheckNear(g_booster1_tx_at_render, 11.5f, 1e-3f, "non-step igniting booster1 translation interpolated (t=0.75)");
    CheckNear(g_booster1_sz_at_render, 3.0f, 1e-3f, "non-step igniting booster1 Z scale interpolated (t=0.75)");
    CheckNear(ReadFloat(kBoosterMat0Addr + 0x30u), 12.0f, 1e-3f, "non-step restores canonical booster0 tx");

    g_enable_booster_probe = false;
    g_mem.Write(kGpBase + kGpParticleCount, 0u, 4);
    LeaveMission();
}

void TestLockOnBoxAndReticleSmoothAcrossAllThreeModes() {
    g_enable_booster_probe = false;
    g_lock_reticle_draw_calls = 0;

    auto setup_lockon_step = [](float cam_tx, float ac_x, float pitch, float yaw, float aim_yaw, float target_x,
                                bool init_smooth) {
        g_mem.Write(kGameModeAddr, 0u, 1);
        WriteIdentityMat4(kProjMatrixAddr, 2048.0f, 2048.0f, 100.0f);
        WriteIdentityMat4(kViewMatrixAddr, cam_tx, 0.0f, 0.0f);
        WriteIdentityMat4(kInvViewRotAddr, 0.0f, 0.0f, 0.0f);
        WriteIdentityMat4(kViewProjMatrixAddr, cam_tx + 2048.0f, 2048.0f, 100.0f);

        g_mem.Write(kGpBase + kGpAcCount, 1u, 4);
        g_mem.Write(kGpBase + kGpActivePlayer, 0u, 4);
        g_mem.Write(kGpBase + kGpMapHeaderPtr, 0u, 4);
        g_mem.Write(kGpBase + kGpParticleCount, 0u, 4);

        WriteVec3(kAcArrayBase + 0x50u, ac_x, 0.0f, 0.0f);
        WriteFloat(kAcArrayBase + 0x30u, pitch);
        WriteFloat(kAcArrayBase + 0x64u, yaw);
        WriteFloat(kAcArrayBase + 0x108u, aim_yaw);
        WriteFloat(kAcArrayBase + 0x10Cu, 0.0f);
        WriteFloat(kAcArrayBase + 0x110u, yaw);
        WriteFloat(kAcArrayBase + 0x114u, pitch);
        WriteVec3(kAcArrayBase + 0x120u, ac_x, 2.0f, 0.0f);

        const u32 slot0 = kAcArrayBase + 0x130u;
        g_mem.Write(slot0 + 0x00u, 0x00324D80u, 4);
        g_mem.Write(slot0 + 0x0Eu, 0x000Eu, 2);
        WriteVec3(slot0 + 0x30u, target_x, 0.0f, 0.0f);
        WriteFloat(slot0 + 0x3Cu, 1.0f);
        WriteFloat(slot0 + 0x40u, 0.0f);
        WriteFloat(slot0 + 0x44u, 0.0f);
        if (init_smooth) {
            g_mem.Write(slot0 + 0x70u, 0x8000u, 4);
            g_mem.Write(slot0 + 0x74u, 0x8000u, 4);
        }
    };

    auto run_lock_frame = [&](bool step, float t, float cam_tx, float ac_x, float pitch, float yaw, float aim_yaw,
                              float target_x, bool init_smooth, int reticle_mode) {
        g_lock_reticle_mode = reticle_mode;
        g_high_fps_active = true;
        g_next_steps = step ? 1 : 0;
        g_picture_time = t;
        {
            auto c = MakeCtx(kRaMissionVsync);
            g_overrides.at(kAddrVsyncSwap)(c);
        }
        CopyMat4(kRenderViewProjAddr, kViewProjMatrixAddr);
        CopyMat4(kRenderViewAddr, kViewMatrixAddr);
        {
            auto c = MakeCtx(kRaMissionTerrainBuild);
            c.r[4] = 1ull;
            c.r[5] = 0ull;
            g_overrides.at(kAddrTerrainBuild)(c);
        }
        if (g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u) {
            setup_lockon_step(cam_tx, ac_x, pitch, yaw, aim_yaw, target_x, init_smooth);
        }
        // SceneRender runs first and restores canonical RAM before Event VM / StageHook.
        {
            auto c = MakeCtx(kRaMissionSceneRender);
            c.r[4] = (g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u) ? 1u : 0u;
            g_overrides.at(kAddrSceneRender)(c);
        }
        // Post-SceneRender FCS/lock-on call (0x0010889C -> F_00163128) MUST re-place interpolated
        // camera/AC/slots and advance lock reticle smoothing on step frames!
        {
            auto c = MakeCtx(kRaMissionFcsRender);
            c.r[4] = 0ull;  // player 0
            g_overrides.at(kAddrFcsRender)(c);
        }
    };

    const u32 slot0 = kAcArrayBase + 0x130u;

    // Step 1 (mode 0, F_00163618): canonical screen X = 0x8500 -> smoothed 0x8140.
    setup_lockon_step(0.0f, 10.0f, 0.2f, 3.0f, 3.0f, 80.0f, true);
    run_lock_frame(true, 1.0f, 0.0f, 10.0f, 0.2f, 3.0f, 3.0f, 80.0f, true, 0);
    Check(g_freeze_at_lock_reticle_draw == 1u, "step 1 holds freeze=1 inside F_00163618");
    Check(s32(g_mem.Read(slot0 + 0x70u, 4)) == 0x8140, "step 1 advances canonical slot+0x70 to 0x8140");
    Check(g_lock_reticle_drawn_x == 0x8140, "step 1 draws mode-0 reticle at canonical 0x8140 (t=1.0)");

    // Step 2 (mode 1, F_00164098, t=0.25): canonical screen X = 0x8540 -> smoothed 0x8240; lerp(0x8140, 0x8240, 0.25) = 0x8180.
    run_lock_frame(true, 0.25f, -2.0f, 12.0f, 0.6f, -3.0f, -3.0f, 86.0f, false, 1);
    CheckNear(g_ac_struct_pos_x_at_fcs, 10.5f, 1e-3f, "step 2 interpolates AC pos+0x50 for post-SceneRender FCS box");
    CheckNear(g_ac_pitch_at_fcs, 0.3f, 1e-3f, "step 2 interpolates AC pitch+0x30 for FCS box");
    Check(g_ac_yaw_at_fcs > 3.0f && g_ac_yaw_at_fcs < 3.15f, "step 2 interpolates AC yaw+0x64 across pi seam");
    Check(g_fcs_aim_yaw_at_fcs > 3.0f && g_fcs_aim_yaw_at_fcs < 3.15f,
          "step 2 interpolates FCS aim yaw+0x108 across pi seam");
    CheckNear(g_slot0_pos_x_at_fcs, 81.5f, 1e-3f, "step 2 interpolates lock slot+0x30 target pos (t=0.25)");
    Check(s32(g_mem.Read(slot0 + 0x70u, 4)) == 0x8240, "step 2 advances canonical slot+0x70 to 0x8240");
    Check(g_lock_reticle_drawn_x == 0x8180, "step 2 draws mode-1 reticle smoothly at 0x8180 (t=0.25)");
    CheckNear(ReadFloat(kAcArrayBase + 0x50u), 12.0f, 1e-3f, "step 2 restores canonical AC pos+0x50 after F_00163128");
    CheckNear(ReadFloat(slot0 + 0x30u), 86.0f, 1e-3f, "step 2 restores canonical slot0 pos+0x30 after F_00163128");

    // Non-step frame 3 (mode 2, F_00163298, t=0.50): draws 0x81C0 without mutating canonical 0x8240.
    run_lock_frame(false, 0.50f, -999.0f, 999.0f, 0.0f, 0.0f, 0.0f, 999.0f, false, 2);
    Check(s32(g_mem.Read(slot0 + 0x70u, 4)) == 0x8240, "non-step preserves canonical slot+0x70");
    Check(g_lock_reticle_drawn_x == 0x81C0, "non-step draws mode-2 reticle smoothly at 0x81C0 (t=0.50)");

    // Non-step frame 4 (mode 0, t=0.75): draws 0x8200.
    run_lock_frame(false, 0.75f, -999.0f, 999.0f, 0.0f, 0.0f, 0.0f, 999.0f, false, 0);
    Check(g_lock_reticle_drawn_x == 0x8200, "non-step draws mode-0 reticle smoothly at 0x8200 (t=0.75)");
    Check(g_lock_reticle_drawn_y == 0x8000, "lock reticle drawn Y stays centered at 0x8000");
    Check(g_lock_reticle_draw_calls == 4, "lock reticle drew once per rendered frame (4 calls)");

    LeaveMission();
}

void TestWorldMarkersFadeStageDistortAndModeFallback() {
    g_overrides[kAddrStage72Distort] = MockStage72Distort;
    g_overrides[kAddrStage74Distort] = MockStage74Distort;
    g_overrides[kAddrStageVramScroll] = MockStageVramScroll;
    g_mem.Write(kStageHookTableAddr + 6u * 4u, kAddrStageVramScroll, 4);
    g_mem.Write(kStageHookTableAddr + 72u * 4u, kAddrStage72Distort, 4);
    g_mem.Write(kStageHookTableAddr + 74u * 4u, kAddrStage74Distort, 4);

    SetupAcAndCamera(0.0f, 0.0f, 0.0f);
    RunMissionFrame(true, 1, 1.0f, -10.0f, 10.0f, 20.0f);
    RunMissionFrame(true, 1, 0.5f, -14.0f, 14.0f, 24.0f);

    // 1. World markers (F_00123C10 at 0x00108864) see interpolated camera & AC pos, then restore canonical RAM.
    {
        auto c = MakeCtx(kRaMissionWorldMarkers);
        g_overrides.at(kAddrWorldMarkers)(c);
    }
    CheckNear(g_marker_rvp_tx_seen, -12.0f, 1e-3f, "F_00123C10 sees interpolated RenderViewProj (t=0.5)");
    CheckNear(g_marker_ac_pos_x_seen, 12.0f, 1e-3f, "F_00123C10 sees interpolated AC pos+0x10 (t=0.5)");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 14.0f, 1e-3f, "F_00123C10 restores canonical AC pos+0x10");

    // 2. Non-step fade render (F_00130C60 at 0x0010886C) draws quad while preserving fade/exit/replay state.
    g_mem.Write(kGpBase + kGpStageId, 72u, 4);
    WriteFloat(kStageDistortAmpAddr + 0u, 6.0f);
    WriteFloat(kStageDistortAmpAddr + 4u, 3.0f);
    g_stage72_calls = 0;
    RunMissionFrame(true, 0, 0.5f, -999.0f, 999.0f, 999.0f);
    Check(g_stage72_calls == 1, "stage 72 distortion overlay redraws on non-step frame (no flicker)");
    CheckNear(ReadFloat(kStageDistortAmpAddr + 0u), 6.0f, 1e-3f,
              "stage 72 non-step redraw preserves 0x0044BC80 amplitude ramp");
    CheckNear(ReadFloat(kStageDistortAmpAddr + 4u), 3.0f, 1e-3f,
              "stage 72 non-step redraw preserves 0x0044BC84 amplitude ramp");

    g_mem.Write(kGpBase + kGpStageId, 74u, 4);
    g_stage74_calls = 0;
    RunMissionFrame(true, 0, 0.75f, -999.0f, 999.0f, 999.0f);
    Check(g_stage74_calls == 1, "stage 74 distortion overlay redraws on non-step frame (no flicker)");
    CheckNear(ReadFloat(kStageDistortAmpAddr + 0u), 6.0f, 1e-3f,
              "stage 74 non-step redraw preserves 0x0044BC80 amplitude ramp");

    g_mem.Write(kMissionStateAddr + 0u, 2u, 1);  // fade state
    g_mem.Write(kMissionStateAddr + 1u, 15u, 2); // fade counter
    g_mem.Write(kMissionStateAddr + 5u, 0u, 1);  // exit flag
    g_mem.Write(kReplayStateAddr + 0u, 0u, 1);
    g_mem.Write(kReplayStateAddr + 1u, 0u, 1);
    g_fade_render_calls = 0;
    {
        auto c = MakeCtx(kRaMissionFadeRender);
        g_overrides.at(kAddrFadeRender)(c);
    }
    Check(g_fade_render_calls == 1, "non-step FadeRender still executes F_00130C60 to draw fade quad");
    Check(g_mem.Read(kMissionStateAddr + 1u, 2) == 15u, "non-step FadeRender preserves fade counter (+0x11E)");
    Check(g_mem.Read(kMissionStateAddr + 5u, 1) == 0u, "non-step FadeRender preserves mission exit flag (+0x122)");
    Check(g_mem.Read(kReplayStateAddr + 0u, 1) == 0u && g_mem.Read(kReplayStateAddr + 1u, 1) == 0u,
          "non-step FadeRender preserves replay flags (+0x133..+0x134)");

    // 3. VRAM-scrolling stage (stage 6) stays 60 Hz (skipped on non-step).
    g_vram_scroll_calls = 0;
    g_mem.Write(kGpBase + kGpStageId, 6u, 4);
    RunMissionFrame(true, 0, 0.5f, -999.0f, 999.0f, 999.0f);
    Check(g_vram_scroll_calls == 0, "VRAM-scrolling stage hook stays 60 Hz");

    // 4. iLink / co-op modes (game_mode == 1 and 5) leave high-FPS cleanly.
    g_leave_calls = 0;
    g_high_fps_active = true;
    g_mem.Write(kGameModeAddr, 1u, 1);
    {
        auto c = MakeCtx(kRaMissionVsync);
        g_overrides.at(kAddrVsyncSwap)(c);
    }
    Check(g_leave_calls == 1 && !g_high_fps_active, "game_mode == 1 (iLink) leaves high FPS");

    // Re-enter mission, then test game_mode == 5 (co-op).
    g_mem.Write(kGameModeAddr, 0u, 1);
    RunMissionFrame(true, 1, 1.0f, -10.0f, 10.0f, 20.0f);
    g_leave_calls = 0;
    g_high_fps_active = true;
    g_mem.Write(kGameModeAddr, 5u, 1);
    {
        auto c = MakeCtx(kRaMissionVsync);
        g_overrides.at(kAddrVsyncSwap)(c);
    }
    Check(g_leave_calls == 1 && !g_high_fps_active, "game_mode == 5 (co-op) leaves high FPS");
    g_mem.Write(kGameModeAddr, 0u, 1);
}

void TestMouseAimOrbitDoesNotFalseCutWhileRealCutSnaps() {
    SetupAcAndCamera(-10.0f, 10.0f, 20.0f, 30.0f);

    // Establish initial camera at eye_x = 10 (tx = -10).
    RunMissionFrame(true, 1, 1.0f, -10.0f, 10.0f, 20.0f, 30.0f);

    // Step 2: 8-unit eye move from standstill (typical ~15 deg mouse flick on
    // AC2:AA's ~28-unit 3rd-person orbit radius). Must interpolate, not cut.
    RunMissionFrame(true, 1, 0.5f, -18.0f, 10.0f, 20.0f, 30.0f);
    CheckNear(g_rview_tx_at_vif1_cam, -14.0f, 1e-3f,
              "8-unit mouse flick from standstill interpolates cleanly without false camera cut");

    // Step 3: immediate 8-unit direction reversal (left-right mouse aim
    // correction). Must still interpolate cleanly, not freeze at t=1.
    RunMissionFrame(true, 1, 0.5f, -10.0f, 10.0f, 20.0f, 30.0f);
    CheckNear(g_rview_tx_at_vif1_cam, -14.0f, 1e-3f,
              "8-unit mouse aim reversal interpolates cleanly without false camera cut");

    // Step 4: genuine 80-unit camera cut (cutscene / replay camera switch).
    // Must snap immediately to the new camera (tx = -90) instead of blending.
    RunMissionFrame(true, 1, 0.25f, -90.0f, 10.0f, 20.0f, 30.0f);
    CheckNear(g_rview_tx_at_vif1_cam, -90.0f, 1e-3f,
              "genuine 80-unit camera cut snaps cleanly instead of blending");
}

void TestF9MenuPausesSimulationAt60AndHighFps() {
    constexpr u32 kGameStateBase = 0x002FD2F0u;
    constexpr u32 kFrameCounterOffset = 0x12Cu;

    // 1. 60 FPS mode: HighFpsActive() == false, HighFpsSteps() returns -1.
    ps2host::g_pc_menu_open = false;
    g_mem.Write(kGpBase + kGpFreezeCounter, 0u, 4);
    g_mem.Write(kGameStateBase + kFrameCounterOffset, 100u, 4);
    SetupAcAndCamera(0.0f, 10.0f, 10.0f, 10.0f);
    RunMissionFrame(false, -1, 1.0f, 0.0f, 15.0f, 15.0f, 15.0f);
    Check(!ac2::HighFpsShouldSkipStep(), "60 FPS unpaused frame runs simulation");
    Check(!ac2::HighFpsMenuPaused(), "60 FPS unpaused frame reports HighFpsMenuPaused() == false");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 15.0f, 1e-4f, "60 FPS unpaused frame advances AC position");

    // Open F9 menu while at 60 FPS: simulation must pause, rendering must continue.
    ps2host::g_pc_menu_open = true;
    const int renders_before = g_scene_render_calls;
    const int steps_calls_before = ps2host::g_high_fps_steps_calls;
    RunMissionFrame(false, -1, 1.0f, 0.0f, 99.0f, 99.0f, 99.0f);
    Check(ac2::HighFpsShouldSkipStep(), "60 FPS F9 open sets HighFpsShouldSkipStep()");
    Check(ac2::HighFpsMenuPaused(), "60 FPS F9 open reports HighFpsMenuPaused() == true");
    Check(g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 1u, "60 FPS F9 open holds freeze counter at 1");
    Check(ps2host::g_high_fps_steps_calls == steps_calls_before, "F9 pause does not advance HighFpsSteps");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 15.0f, 1e-4f, "60 FPS F9 open keeps AC position frozen");
    Check(g_scene_render_calls == renders_before + 1, "60 FPS F9 open still renders scene for live preview");

    // Simulate frame counter bump during paused frame; next VsyncSwap restores it.
    g_mem.Write(kGameStateBase + kFrameCounterOffset, 101u, 4);
    RunMissionFrame(false, -1, 1.0f, 0.0f, 120.0f, 120.0f, 120.0f);
    Check(g_mem.Read(kGameStateBase + kFrameCounterOffset, 4) == 100u,
          "60 FPS F9 pause restores mission frame counter");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 15.0f, 1e-4f, "second 60 FPS F9 paused frame stays frozen");

    // Close F9 menu: simulation resumes and freeze counter is restored.
    ps2host::g_pc_menu_open = false;
    RunMissionFrame(false, -1, 1.0f, 0.0f, 25.0f, 25.0f, 25.0f);
    Check(!ac2::HighFpsShouldSkipStep(), "60 FPS F9 close clears HighFpsShouldSkipStep()");
    Check(!ac2::HighFpsMenuPaused(), "60 FPS F9 close clears HighFpsMenuPaused()");
    Check(g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u, "60 FPS F9 close restores freeze counter to 0");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 25.0f, 1e-4f, "60 FPS F9 close resumes AC movement");

    // 2. High FPS mode: opening F9 freezes simulation AND keeps picture_t frozen (no drift).
    SetupAcAndCamera(0.0f, 10.0f, 10.0f, 10.0f);
    RunMissionFrame(true, 1, 1.0f, 0.0f, 10.0f, 10.0f, 10.0f);
    RunMissionFrame(true, 1, 1.0f, 0.0f, 20.0f, 20.0f, 20.0f);
    RunMissionFrame(true, 0, 0.25f, 0.0f, 99.0f, 99.0f, 99.0f);
    CheckNear(g_ac_bone_x_at_terrain_build, 12.5f, 1e-4f, "high-FPS non-step baseline renders at t=0.25 (x=12.5)");

    ps2host::g_pc_menu_open = true;
    const int hf_renders_before = g_scene_render_calls;
    const int hf_steps_before = ps2host::g_high_fps_steps_calls;
    RunMissionFrame(true, 1, 0.90f, 0.0f, 80.0f, 80.0f, 80.0f);
    Check(ac2::HighFpsMenuPaused(), "high-FPS F9 open reports HighFpsMenuPaused() == true");
    Check(ps2host::g_high_fps_steps_calls == hf_steps_before, "high-FPS F9 pause does not call HighFpsSteps");
    Check(g_scene_render_calls == hf_renders_before + 1, "high-FPS F9 pause keeps rendering scene");
    CheckNear(g_ac_bone_x_at_terrain_build, 12.5f, 1e-4f, "high-FPS F9 pause keeps interpolated pose frozen at t=0.25");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 20.0f, 1e-4f, "high-FPS F9 pause keeps canonical AC position frozen");

    // Closing F9 resumes stepping normally.
    ps2host::g_pc_menu_open = false;
    RunMissionFrame(true, 1, 1.0f, 0.0f, 30.0f, 30.0f, 30.0f);
    Check(!ac2::HighFpsMenuPaused(), "high-FPS F9 close clears HighFpsMenuPaused()");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 30.0f, 1e-4f, "high-FPS F9 close resumes simulation");

    auto leave_ctx = MakeCtx(0x00101234u);
    g_overrides.at(kAddrVsyncSwap)(leave_ctx);
}

void TestSinglePlayerAcBoneSyncPrevents113380CorruptionAndPhaseLag() {
    // Regression test for issue #23: in single-player (game_state+0x154 == 0),
    // AC2:AA normally skips F_00144828 / F_0013FE58 inside F_0013EC80 and runs
    // them inside F_00113380 (called from F_00130BD8). Above 60 FPS, running
    // F_00113380 while PlaceSceneBetween(t) is active overwrote canonical
    // ac_obj / bone+0x40 with interpolated poses (breaking PutBackScene on
    // every frame and creating a 50% velocity sawtooth at 144 FPS) and left
    // AC bones + boosters lagging 1.5 steps behind the camera.
    g_overrides[kAddrAcBoneBuild] = [](lifted::Context& c) {
        ++g_ac_bone_build_calls;
        const u32 obj = u32(c.r[4]);
        const float x = ReadFloat(obj + 0x10u);
        WriteIdentityMat4(obj + 0x40u, x, 0.0f, 0.0f);
        const u32 bone = u32(g_mem.Read(obj + 0xA0u, 4));
        if (bone != 0u) WriteIdentityMat4(bone + 0x40u, x, 0.0f, 0.0f);
    };
    g_overrides[kAddrAcPartUpdateA] = [](lifted::Context& c) {
        ++g_ac_part_update_calls;
        const u32 ac = u32(c.r[4]);
        const u32 idx = u32(c.r[5]);
        if (idx == 0u) {
            const u32 ac_obj = u32(g_mem.Read(ac + 0xC44u, 4));
            const u32 ac_bone = u32(g_mem.Read(ac_obj + 0xA0u, 4));
            const float x = ReadFloat(ac_bone + 0x40u + 0x30u);
            WriteIdentityMat4(kAcPart0Addr + 0x40u, x + 1.0f, 0.0f, 0.0f);
            WriteIdentityMat4(kAcPartBoneBase + 0x40u, x + 1.0f, 0.0f, 0.0f);
        }
    };

    g_simulate_sp_ac_post_pass = true;
    g_enable_booster_probe = true;
    g_113380_ac_loop_runs = 0;
    g_113380_particle_draw_runs = 0;
    g_ac_bone_build_calls = 0;
    g_ac_part_update_calls = 0;

    g_mem.Write(kGameModeAddr, 0u, 1);
    g_mem.Write(kGameStateSplitFlagAddr, 0u, 1);
    g_mem.Write(kGpBase + kGpAcCount, 1u, 4);
    g_mem.Write(kGpBase + kGpActivePlayer, 0u, 4);
    g_mem.Write(kGpBase + kGpMapHeaderPtr, 0u, 4);
    g_mem.Write(kGpBase + kGpVif1CamPtr, kVif1CamSentinel, 4);
    g_mem.Write(kGpBase + kGpParticleCount, 1u, 4);
    g_mem.Write(kParticleListAddr, kParticle0Addr, 4);
    g_mem.Write(kParticle0Addr + 0x0Cu, 0x80u, 1);
    g_mem.Write(kParticle0Addr + 0x20u, kBoosterMat0Addr, 4);

    // Wire AC struct 0 -> ac_obj 0 and arm part 0.
    g_mem.Write(kAcArrayBase + 0xC44u, kAcObjAddr, 4);
    g_mem.Write(kAcArrayBase + 0xC48u, 0u, 4);
    g_mem.Write(kAcArrayBase + 0x75Eu, 0u, 2);
    g_mem.Write(kAcArrayBase + 0x760u, 0u, 2);
    g_mem.Write(kAcArrayBase + 0x762u, 1u, 2);  // part 0 equipped
    g_mem.Write(kAcArrayBase + 0x764u, 0u, 2);
    g_mem.Write(kAcArrayBase + 0x766u, 0u, 2);
    g_mem.Write(kAcObjAddr + 0x04u, 1u, 2);
    g_mem.Write(kAcObjAddr + 0xA0u, kAcBoneBase, 4);
    g_mem.Write(kAcPart0Addr + 0x04u, 1u, 2);
    g_mem.Write(kAcPart0Addr + 0xA0u, kAcPartBoneBase, 4);

    WriteIdentityMat4(kProjMatrixAddr, 0.0f, 0.0f, 0.0f);
    WriteVec3(kAcArrayBase + 0x50u, 0.0f, 0.0f, 0.0f);
    WriteVec3(kAcArrayBase + 0x60u, 0.0f, 0.0f, 0.0f);
    WriteVec3(kAcObjAddr + 0x10u, 0.0f, 0.0f, 0.0f);
    WriteIdentityMat4(kAcObjAddr + 0x40u, 0.0f, 0.0f, 0.0f);
    WriteIdentityMat4(kAcBoneBase + 0x40u, 0.0f, 0.0f, 0.0f);
    WriteIdentityMat4(kAcPart0Addr + 0x40u, 1.0f, 0.0f, 0.0f);
    WriteIdentityMat4(kAcPartBoneBase + 0x40u, 1.0f, 0.0f, 0.0f);
    WriteScaledMat4(kBoosterMat0Addr, 1.0f, 1.0f, 2.0f, 0.0f, -0.5f, 0.0f, 0.0f);

    auto run_sp_frame = [&](bool high_fps, bool step, float t, float ac_x) {
        g_high_fps_active = high_fps;
        g_next_steps = high_fps ? (step ? 1 : 0) : -1;
        g_picture_time = t;
        {
            auto c = MakeCtx(kRaMissionVsync);
            g_overrides.at(kAddrVsyncSwap)(c);
        }
        CopyMat4(kRenderViewProjAddr, kViewProjMatrixAddr);
        CopyMat4(kRenderViewAddr, kViewMatrixAddr);
        {
            auto c = MakeCtx(kRaMissionVif1Cam);
            c.r[4] = kVif1CamSentinel;
            g_overrides.at(kAddrVif1Kick)(c);
        }
        {
            auto c = MakeCtx(kRaMissionTerrainBuild);
            c.r[4] = 1ull;
            c.r[5] = 0ull;
            g_overrides.at(kAddrTerrainBuild)(c);
        }
        if (g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u) {
            // Simulate F_0013EC80 updating ac+0x50, calling F_00150CF8 (weapons),
            // computing booster matrix from parent AC bone+0x40 (F_00140430),
            // and updating camera (F_0015E258) to follow ac_x.
            WriteVec3(kAcArrayBase + 0x50u, ac_x, 0.0f, 0.0f);
            WriteFloat(kAcArrayBase + 0x64u, 4.0f);  // > pi: must wrap in sync
            {
                auto c = MakeCtx(kRaAcUpdateWeapons);
                c.r[4] = kAcArrayBase;
                g_overrides.at(kAddrAcWeapons)(c);
            }
            const float parent_bone_x = ReadFloat(kAcBoneBase + 0x40u + 0x30u);
            WriteScaledMat4(kBoosterMat0Addr, 1.0f, 1.0f, 2.0f, 0.0f, parent_bone_x - 0.5f, 0.0f, 0.0f);
            WriteIdentityMat4(kViewMatrixAddr, -ac_x, 0.0f, 0.0f);
            WriteIdentityMat4(kInvViewRotAddr, 0.0f, 0.0f, 0.0f);
            WriteIdentityMat4(kViewProjMatrixAddr, -ac_x, 0.0f, 0.0f);
        }
        {
            auto c = MakeCtx(kRaMissionSceneRender);
            c.r[4] = (g_mem.Read(kGpBase + kGpFreezeCounter, 4) == 0u) ? 1u : 0u;
            g_overrides.at(kAddrSceneRender)(c);
        }
    };

    // 1. Native 60 FPS frame: F_00150CF8 leaves vanilla path alone and F_00113380 runs its AC loop.
    run_sp_frame(false, true, 1.0f, 10.0f);
    Check(g_113380_ac_loop_runs == 1, "60 FPS runs vanilla F_00113380 AC bone loop");
    CheckNear(ReadFloat(kAcBoneBase + 0x40u + 0x30u), 10.0f, 1e-4f, "60 FPS canonical AC bone updated to 10.0");

    // 2. High-FPS (144 Hz irregular t sequence) frames: Step 1 (x=20), Step 2 (x=30), Step 3 (x=40).
    g_113380_ac_loop_runs = 0;
    g_113380_particle_draw_runs = 0;
    g_ac_bone_build_calls = 0;
    g_ac_part_update_calls = 0;
    run_sp_frame(true, true, 1.0f, 20.0f);
    Check(g_113380_ac_loop_runs == 0, "high FPS skips F_00113380 AC bone loop while interpolated");
    Check(g_113380_particle_draw_runs == 1, "high FPS still runs F_00113380 particle draw passes");
    Check(g_ac_bone_build_calls == 1 && g_ac_part_update_calls == 1,
          "high FPS step runs AC and part bone rebuild exactly once");
    Check(g_ac_count_at_particle_draw == 1u, "F_00113380 restores gp[kGpAcCount] before particle draw callbacks");
    CheckNear(g_ac_bone_x_at_weapons, 20.0f, 1e-4f, "F_00150CF8 sees Step N AC bone x=20.0");
    CheckNear(ReadFloat(kAcArrayBase + 0x64u), 4.0f - 6.2831853f, 1e-3f, "AC yaw wrapped into [-pi, pi]");

    // Step 2 (x=30) at t=0.25 and non-step at t=0.67: AC, part, and booster must lock to camera!
    run_sp_frame(true, true, 0.25f, 30.0f);
    Check(g_113380_ac_loop_runs == 0, "step 2 skips F_00113380 AC loop");
    Check(g_ac_bone_build_calls == 2 && g_ac_part_update_calls == 2,
          "step 2 rebuilds AC and part bones once before weapons/boosters");
    CheckNear(g_rview_tx_at_vif1_cam, -22.5f, 1e-3f, "step 2 camera eye at x=22.5 (t=0.25)");
    CheckNear(g_ac_bone_x_at_terrain_build, 22.5f, 1e-3f, "step 2 AC bone in lockstep at x=22.5 (t=0.25)");
    CheckNear(g_part_bone_x_at_terrain_build, 23.5f, 1e-3f, "step 2 AC part in lockstep at x=23.5 (t=0.25)");
    CheckNear(g_booster0_tx_at_render, 22.0f, 1e-3f, "step 2 booster flame in lockstep at x=22.0 (t=0.25)");
    CheckNear(ReadFloat(kAcObjAddr + 0x10u), 30.0f, 1e-4f, "step 2 restores canonical ac_obj+0x10=30.0");
    CheckNear(ReadFloat(kAcBoneBase + 0x40u + 0x30u), 30.0f, 1e-4f, "step 2 restores canonical AC bone=30.0");
    CheckNear(ReadFloat(kAcPartBoneBase + 0x40u + 0x30u), 31.0f, 1e-4f, "step 2 restores canonical part bone=31.0");

    run_sp_frame(true, false, 0.67f, 999.0f);
    Check(g_ac_bone_build_calls == 2 && g_ac_part_update_calls == 2,
          "non-step frame does not rebuild AC or part bones");
    Check(g_113380_particle_draw_runs == 3, "non-step frame still runs F_00113380 particle draw passes");
    CheckNear(g_ac_bone_x_at_terrain_build, 26.7f, 1e-3f, "non-step t=0.67 AC bone at x=26.7");
    CheckNear(g_part_bone_x_at_terrain_build, 27.7f, 1e-3f, "non-step t=0.67 AC part at x=27.7");
    CheckNear(g_booster0_tx_at_render, 26.2f, 1e-3f, "non-step t=0.67 booster at x=26.2");
    CheckNear(ReadFloat(kAcBoneBase + 0x40u + 0x30u), 30.0f, 1e-4f, "non-step t=0.67 keeps canonical AC bone=30.0");

    // Step 3 (x=40) at t=0.08: previous non-step t=0.67 must NOT have corrupted canonical bone=30.0!
    run_sp_frame(true, true, 0.08f, 40.0f);
    CheckNear(g_rview_tx_at_vif1_cam, -30.8f, 1e-3f, "step 3 camera eye at x=30.8 (t=0.08)");
    CheckNear(g_ac_bone_x_at_terrain_build, 30.8f, 1e-3f, "step 3 AC bone at x=30.8 with zero sawtooth");
    CheckNear(g_part_bone_x_at_terrain_build, 31.8f, 1e-3f, "step 3 AC part at x=31.8 with zero sawtooth");
    CheckNear(g_booster0_tx_at_render, 30.3f, 1e-3f, "step 3 booster at x=30.3 with zero sawtooth");
    CheckNear(ReadFloat(kAcBoneBase + 0x40u + 0x30u), 40.0f, 1e-4f, "step 3 restores canonical AC bone=40.0");

    g_simulate_sp_ac_post_pass = false;
    g_enable_booster_probe = false;
    g_mem.Write(kGpBase + kGpParticleCount, 0u, 4);
    LeaveMission();
}

// Taken after the wait starts, the interrupt leaves it spinning until the blank (Zexyen/Phobos#111).
void TestPendingInterruptTakenBeforeBlankWait() {
    auto c = MakeCtx(0x001001A4u);
    c.budget = 0;
    g_interrupt_taken = g_taken_before_wait = false;
    g_overrides.at(0x002BACF8u)(c);
    Check(g_taken_before_wait, "a pending interrupt is taken before the blank wait starts");
}

}  // namespace

int main() {
    ac2::RegisterCutsceneSkipOverrides();
    ac2::RegisterHighFpsOverrides();

    TestSubtitleDispatchesThroughOverrides();
    TestAcAndPartBonesInterpolatedBeforeVif1Kick();
    TestBoosterFlameMatrixInterpolatedAndRestored();
    TestLockOnBoxAndReticleSmoothAcrossAllThreeModes();
    TestWorldMarkersFadeStageDistortAndModeFallback();
    TestMouseAimOrbitDoesNotFalseCutWhileRealCutSnaps();
    TestF9MenuPausesSimulationAt60AndHighFps();
    TestSinglePlayerAcBoneSyncPrevents113380CorruptionAndPhaseLag();
    TestPendingInterruptTakenBeforeBlankWait();

    if (g_failures > 0) {
        std::fprintf(stderr, "%d test(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("All AC2:AA high_fps tests passed.\n");
    return 0;
}
