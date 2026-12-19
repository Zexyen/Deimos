/*
 * Armored Core 2: Another Age (Deimos) host implementations of guest functions.
 *
 * An override replaces the translated function at its address: the way a port
 * redirects code that drives hardware the host provides differently, and the
 * way the PC features hook in (a settings menu in the game's own menus,
 * widescreen, the mouse's targets). Register them here with
 * ps2host::Override(address, function, "why"); the original stays callable as
 * F_<ADDRESS>(c). See the engine's docs/PORTING.md and the ps2-port skill.
 *
 * AC2-specific guest-address hooks copied from Phobos are guarded behind
 * DEIMOS_ENABLE_AC2_HOOKS until their SLUS_202.49 addresses are mapped.
 * Override as little as possible: the game's own code is the point.
 */

#include <cstdlib>

#include "ac2_save_import.h"
#include "controls.h"
#include "cutscene_skip.h"
#include "fast_save.h"
#include "hd_fonts.h"
#include "high_fps.h"
#include "launcher.h"
#include "prompts.h"
#include "settings_panel.h"
#include "spatial_audio.h"
#include "widescreen.h"
#include "sound/sound.h"

#include "ps2host/bindings.h"
#include "ps2host/host.h"
#include "ps2host/iop_vm.h"
#include "ps2host/memory.h"
#include "ps2host/native_video.h"
#include "ps2host/platform.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"
#include "ps2host/texture_pack.h"

extern void F_002A3E30(lifted::Context& c);
extern void F_002A4158(lifted::Context& c);
extern void F_002A5868(lifted::Context& c);
extern void F_002A7498(lifted::Context& c);

namespace {

/* SLUS_202.49 (AC2: Another Age):
   World light-flare occlusion & draw (0x0012D800, called per visible light/beacon
   by F_0012E198 / F_0012E408 / F_0012E610 / F_0012E850).
   On PS2 hardware, F_0012D800 performs a synchronous 1x1 GS Z-buffer readback
   (sceGsExecStoreImage from tbp 0x1180 PSMZ32 to scratchpad 0x70000000 +
   sceGsSyncPath) for every on-screen flare, compares ((sz >> 4) + z_bias)
   against the read Z value, and if visible submits the additive flare sprite
   via F_0010DD00 with TEST_1.ZTST = ALWAYS (0x31FF1).
   On the Vulkan renderer, each synchronous Z-buffer readback stalls the CPU/GPU
   pipeline to swizzle and download ZBUF to CPU RAM, and overwriting the low 24
   bits of tbp 0x1180 also invalidates the 32-bit texture cache hash for the two
   4-bit textures (PSMT4HL / PSMT4HH) packed into the top 8 bits of ZBUF, forcing
   per-frame 4x GPU re-upscaling (issue #11).
   Replacing the CPU Z-readback with hardware depth testing on the flare sprite
   itself (TEST_1 = 0x51FF1: ATE=1 ATST=NEVER AFAIL=FB_ONLY for no Z-write,
   ZTE=1 ZTST=GEQUAL, with XYZF2.Z = clamp((sz >> 4) + z_bias, 0, 0xFFFFFF) << 4)
   preserves occlusion behind buildings/terrain/ACs with zero GPU readbacks. */
constexpr u32 kAddrProject3D = 0x00125D60u;
constexpr u32 kAddrGifSprSend = 0x0010AF30u;
constexpr u32 kAddrGsSyncPath = 0x002BAD90u;
constexpr u32 kRaFlareProject = 0x0012D854u;
constexpr u32 kRaFlareGifSend = 0x0010DFA4u;
constexpr u32 kRaFlareSyncPath = 0x0010DFBCu;
constexpr u32 kGpSprIdxOff = 0xFFFFA834u;
constexpr u32 kGpSprBufTableOff = 0xFFFFA978u;
constexpr u64 kFlareTestGeNoZWrite = 0x51FF1ull;  // ATE=1 ATST=NEVER AREF=FF AFAIL=FB_ONLY ZTE=1 ZTST=GEQUAL

void LightFlareOcclusionOverride(lifted::Context& c) {
    ps2host::Memory& mem = ps2host::GuestMemory();
    const u64 saved_sp = c.r[29];
    const u64 saved_ra = c.r[31];

    const u32 pos_ptr = u32(c.r[4]);
    const s32 base_w = s32(c.r[5]);
    const s32 base_h = s32(c.r[6]);
    const s32 z_off = s32(c.r[7]);
    const u64 tex0 = c.r[8];
    const u32 uv_ptr = u32(c.r[9]);
    const u32 rgba_ptr = u32(c.r[10]);
    const s32 z_bias = s32(c.r[11]);
    const u32 sp_entry = u32(saved_sp);
    const s32 z_fade = s32(mem.Read(sp_entry + 0x08u, 4));

    // Allocate 16-byte aligned scratch slot on the guest stack for F_00125D60's vec4 output.
    const u32 sp_tmp = (sp_entry - 0x20u) & ~0xFu;
    c.r[29] = u64(s64(s32(sp_tmp)));
    c.r[4] = u64(s64(s32(pos_ptr)));
    c.r[5] = u64(s64(s32(sp_tmp)));
    lifted::Call(c, kAddrProject3D, kRaFlareProject);

    const s32 sx = s32(mem.Read(sp_tmp + 0x0u, 4));
    const s32 sy = s32(mem.Read(sp_tmp + 0x4u, 4));
    const s32 sz = s32(mem.Read(sp_tmp + 0x8u, 4));
    const s32 z24 = sz >> 4;

    auto finish = [&]() {
        c.r[29] = saved_sp;
        c.r[31] = saved_ra;
    };

    if (z24 < 0) {
        finish();
        return;
    }

    // Screen-bounds cull matching F_0012D800 (lifted_001.cpp:23638-23661).
    const s32 x_off = (sx >> 4) - 0x800;
    const s32 y_off = ((sy >> 4) - 0x800) << 1;
    const s32 half_w = base_w / 2;
    const s32 half_h = base_h / 2;
    if (x_off <= -320 - half_w || x_off >= 320 + half_w ||
        y_off <= -224 - half_h || y_off >= 224 + half_h) {
        finish();
        return;
    }

    // Distance size attenuation matching F_0012D800 (lifted_001.cpp:23693-23718).
    s32 draw_w = base_w;
    s32 draw_h = base_h;
    if (z24 < z_fade) {
        if (z_fade == 0) {
            finish();
            return;
        }
        const s32 dz = z_fade - z24;
        draw_w = base_w - s32((s64(base_w) * dz) / z_fade);
        draw_h = base_h - s32((s64(base_h) * dz) / z_fade);
    }
    if (draw_w <= 0 || draw_h <= 0) {
        finish();
        return;
    }
    if (draw_w > base_w) draw_w = base_w;
    if (draw_h > base_h) draw_h = base_h;

    // Sprite clip bounds matching F_0010DD00 (lifted_000.cpp:18416-18464).
    const s32 half_dx = (draw_w << 4) >> 1;
    const s32 half_dy = (draw_h << 4) >> 2;
    const s32 x0 = sx - half_dx;
    const s32 x1 = sx + half_dx;
    const s32 y0 = sy - half_dy;
    const s32 y1 = sy + half_dy;
    constexpr s32 kClipW = 0x140;
    constexpr s32 kClipH = 0xE0;
    if (x1 < ((0x800 - kClipW) << 4) || x0 > ((0x800 + kClipW) << 4) ||
        y1 < ((0x800 - kClipH) << 4) || y0 > ((0x800 + kClipH) << 4)) {
        finish();
        return;
    }

    const s32 z_orig = s32(u32(sz) + u32(z_off));
    if (z_orig < 0 || z_orig > 0x00FFFFFF) {
        finish();
        return;
    }

    const s64 z_biased = s64(z24) + s64(z_bias);
    if (z_biased < 0) {
        finish();
        return;
    }
    const u32 z_test_24 = z_biased > 0x00FFFFFF ? 0x00FFFFFFu : u32(z_biased);
    const u32 z_xyzf2 = z_test_24 << 4;

    // Build the same 13-qword GIF PATH3 packet as F_0010DD00, using TEST_1 =
    // 0x51FF1 (ZTST = GEQUAL, no Z write) so the GPU performs the occlusion test.
    const u32 gp = u32(c.r[28]);
    const u32 idx = u32(mem.Read(gp + kGpSprIdxOff, 4));
    const u32 pkt = u32(mem.Read(gp + kGpSprBufTableOff + (idx << 2), 4));

    auto write32 = [&](u32 off, u32 v) { mem.Write(pkt + off, v, 4); };
    auto write64 = [&](u32 off, u64 v) { mem.Write(pkt + off, v, 8); };

    // Qword 0: A+D GIF tag (NLOOP=5, EOP=1, FLG=PACKED, NREG=1, REGS=0xE).
    write32(0x00u, 0x00008005u);
    write32(0x04u, 0x10004000u);
    write32(0x08u, 0x0000000Eu);
    write32(0x0Cu, 0x00000000u);
    // Qwords 1..5: ALPHA_1, TEST_1, TEX0_1, TEX1_1, CLAMP_1.
    write64(0x10u, 0x48ull);
    write64(0x18u, 0x42ull);
    write64(0x20u, kFlareTestGeNoZWrite);
    write64(0x28u, 0x47ull);
    write64(0x30u, tex0);
    write64(0x38u, 0x06ull);
    write64(0x40u, 0x60ull);
    write64(0x48u, 0x14ull);
    write64(0x50u, 0ull);
    write64(0x58u, 0x08ull);

    // Qword 6: SPRITE GIF tag (NLOOP=2, EOP=1, PRE=1, PRIM=SPRITE|TME|ABE, NREG=3, REGS=ST,RGBAQ,XYZF2).
    write32(0x60u, 0x00008002u);
    write32(0x64u, 0x302B4000u);
    write32(0x68u, 0x00000412u);
    write32(0x6Cu, 0x00000000u);

    const u32 u0 = u32(mem.Read(uv_ptr + 0x0u, 4));
    const u32 v0 = u32(mem.Read(uv_ptr + 0x4u, 4));
    const u32 u1 = u32(mem.Read(uv_ptr + 0x8u, 4));
    const u32 v1 = u32(mem.Read(uv_ptr + 0xCu, 4));
    const u32 r = u32(mem.Read(rgba_ptr + 0x0u, 4));
    const u32 g = u32(mem.Read(rgba_ptr + 0x4u, 4));
    const u32 b = u32(mem.Read(rgba_ptr + 0x8u, 4));
    const u32 a = u32(mem.Read(rgba_ptr + 0xCu, 4));

    // Qwords 7..9: Vertex 0 (ST, unused RGBAQ for flat sprite, XYZF2).
    write32(0x70u, u0);
    write32(0x74u, v0);
    write32(0x78u, 0x3F800000u);
    write32(0x7Cu, 0u);
    write32(0x80u, r);
    write32(0x84u, g);
    write32(0x88u, b);
    write32(0x8Cu, a);
    write32(0x90u, u32(x0));
    write32(0x94u, u32(y0));
    write32(0x98u, z_xyzf2);
    write32(0x9Cu, 0x10u);

    // Qwords 10..12: Vertex 1 (ST, RGBAQ, XYZF2).
    write32(0xA0u, u1);
    write32(0xA4u, v1);
    write32(0xA8u, 0x3F800000u);
    write32(0xACu, 0u);
    write32(0xB0u, r);
    write32(0xB4u, g);
    write32(0xB8u, b);
    write32(0xBCu, a);
    write32(0xC0u, u32(x1));
    write32(0xC4u, u32(y1));
    write32(0xC8u, z_xyzf2);
    write32(0xCCu, 0x10u);

    c.r[4] = u64(s64(s32(pkt)));
    c.r[5] = 0xDull;
    lifted::Call(c, kAddrGifSprSend, kRaFlareGifSend);

    const u32 next_idx = u32(mem.Read(gp + kGpSprIdxOff, 4)) < 1u ? 1u : 0u;
    mem.Write(gp + kGpSprIdxOff, next_idx, 4);

    c.r[4] = 0ull;
    c.r[5] = 0ull;
    lifted::Call(c, kAddrGsSyncPath, kRaFlareSyncPath);

    finish();
}

/* SLUS_202.49 (AC2: Another Age):
   The FMV player's vblank handler (0x002A5898) kicks one GIF chain per field
   through 0x002A5868; each draws the 640x448 movie frame into a 224-line
   field. When native MPEG-2 video HLE (sceMpeg*) is active, skip the 1,120-MB
   GIF transfer; when falling back to emulated IPU (native_video=off), snap the
   odd-field sprite's V coordinates (0x18..0x1C18 -> 0x08..0x1C08) so both
   fields sample the same lines without vertical shake. */
constexpr u32 kFmvOddFieldReturn = 0x002A5998u;
constexpr u32 kFmvOddSpriteUv = 0x1A4A0u;
constexpr u32 kFieldLine = 16u << 16;

// SLUS_202.49 videoDec state offsets (F_002A73D8 / F_002A73E8 / F_002A7498).
constexpr u32 kVideoDecStateOffset = 0xA8u;
constexpr u32 kVideoDecStateAbort = 1u;
constexpr u32 kVideoDecStateEnd = 3u;

u32 g_fmv_generation = 0;

void FmvFieldKickOverride(lifted::Context& c) {
    if (ps2host::SceMpegNativeActive()) {
        ps2host::DmaChannelEnded(2);
        return;
    }
    if (u32(c.r[31]) == kFmvOddFieldReturn) {
        ps2host::Memory& mem = ps2host::GuestMemory();
        const u32 uv = u32(c.r[4]) + kFmvOddSpriteUv;
        const u32 start = u32(mem.Read(uv, 4)), end = u32(mem.Read(uv + 0x20, 4));
        if (start >> 16 == 0x18 && end >> 16 == 0x1C18) {
            mem.Write(uv, start - kFieldLine, 4);
            mem.Write(uv + 0x20, end - kFieldLine, 4);
        }
    }
    F_002A5868(c);
}

/* SLUS_202.49 (AC2: Another Age):
   F_002A7498 (videoDecFlush) appends the 4-byte MPEG sequence-end code into
   viBuf (0x00499158) and returns 0 while viBuf has <4 bytes free, which
   F_002A3BE8 spins on at 0x002A3DA0..0x002A3DB8. When skipping an FMV
   (VD_STATE_ABORT=1 -> VD_STATE_END=3), videoDecThread (F_002A75B0) stops
   draining viBuf while fast disc reads in F_002A3BE8 can fill viBuf to <4
   bytes free before vd->state reaches 3, causing a permanent freeze once
   videoDecThread exits. When vd->state is already ABORT (1) or END (3),
   videoDecThread no longer needs the sequence-end code (and the following loop
   at 0x002A3DC8 still waits for vd->state == 3 before teardown), so return 1. */
void FmvVideoDecFlushOverride(lifted::Context& c) {
    const u32 vd = u32(c.r[4]);
    const u32 state = u32(ps2host::GuestMemory().Read(vd + kVideoDecStateOffset, 4));
    if (state == kVideoDecStateAbort || state == kVideoDecStateEnd) {
        c.r[2] = 1ull;
        return;
    }
    F_002A7498(c);
}

/* SLUS_202.49 (AC2: Another Age):
   F_002A4200 (defaultThread) spins on RotateThreadReadyQueue(0) until
   F_002A4158 terminates it with TerminateThread/DeleteThread (which ps2host's
   EE scheduler does not implement yet). Stop it cleanly on FMV teardown so
   priority-0 FMV helper threads do not leak into menus and missions. */
void FmvDefaultThreadOverride(lifted::Context& c) {
    const u32 gen = g_fmv_generation;
    while (g_fmv_generation == gen && !ps2host::StopRequested().load()) {
        lifted::Tick(c, 0x002A4208u);
        F_002A3E30(c);
    }
}

void FmvTeardownOverride(lifted::Context& c) {
    // Exit defaultThread while its stack is still live, before F_002A4158 frees FMV memory.
    ++g_fmv_generation;
    const u64 saved_a0 = c.r[4];
    const u64 saved_ra = c.r[31];
    F_002A3E30(c);
    c.r[4] = saved_a0;
    c.r[31] = saved_ra;
    F_002A4158(c);
}

}  // namespace
#ifndef DEIMOS_ENABLE_AC2_HOOKS
// Stubs for settings_panel.cpp and widescreen.cpp while the remaining AC2
// guest-address module (hd_fonts) is not yet ported to SLUS_202.49. Remove
// this block when hd_fonts.cpp is added back to DEIMOS_PORT_SOURCES.
namespace ac2 {

bool HdFontsEnabled() { return ps2host::SettingOn("hd_fonts", true); }
void SetHdFontsEnabled(bool on) { ps2host::SetSetting("hd_fonts", on ? "on" : "off"); }
void SyncHdFontsFromSettings() {}
void HdFontsEnsureMsgBox() {}
void HdFontsObserveHudTex0(u64) {}
bool HdFontsNeedsMenuAtlas() { return false; }
bool HdFontsInDynamicText() { return false; }

}  // namespace ac2
#endif

void RegisterGameOverrides() {
    // SLUS_202.49 FMV field kick (odd-field UV shake fix + native video fast path),
    // FMV skip flush deadlock guard / defaultThread teardown, and Sony SDK 2.1
    // libmpeg (sceMpeg*) native progressive YUV420 video HLE.
    ps2host::Override(0x002A5868u, FmvFieldKickOverride, "AC2:AA FMV: both fields from the same lines (no shake)");
    ps2host::Override(0x002A7498u, FmvVideoDecFlushOverride,
                      "AC2:AA FMV: avoid videoDecFlush spin deadlock after skip abort/end");
    ps2host::Override(0x002A4200u, FmvDefaultThreadOverride,
                      "AC2:AA FMV: exit defaultThread cleanly on FMV teardown");
    ps2host::Override(0x002A4158u, FmvTeardownOverride,
                      "AC2:AA FMV: signal defaultThread exit during teardown");
    ps2host::Override(0x0012D800u, LightFlareOcclusionOverride,
                      "AC2:AA light flares: GPU Z-test instead of synchronous ZBUF CPU readback");

    ps2host::SessionSetting("native_video", "on");
    ps2host::RegisterSceMpegFunction("sceMpegInit", 0x002C8E08u);
    ps2host::RegisterSceMpegFunction("sceMpegCreate", 0x002C8EB0u);
    ps2host::RegisterSceMpegFunction("sceMpegDelete", 0x002C90F0u);
    ps2host::RegisterSceMpegFunction("sceMpegGetPicture", 0x002C9130u);
    ps2host::RegisterSceMpegFunction("sceMpegGetPictureRAW8", 0x002C9178u);
    ps2host::RegisterSceMpegFunction("sceMpegSetDecodeMode", 0x002C9210u);
    ps2host::RegisterSceMpegFunction("sceMpegIsEnd", 0x002C9248u);
    ps2host::RegisterSceMpegFunction("sceMpegIsRefIErr", 0x002C9258u);
    ps2host::RegisterSceMpegFunction("sceMpegReset", 0x002C9268u);
    ps2host::RegisterSceMpegFunction("sceMpegAddCallback", 0x002C9310u);

    // AC2: Another Age ships the same four IOP sound modules as AC2
    // (MODMIDI.IRX, MODHSYN.IRX, SDRDRV.IRX, FSIOPSND.IRX). Set
    // AC2AA_SOUND_VM=1 (or AC2_SOUND_VM=1) to run the originals in the IOP VM
    // while verifying native sound parity.
    if (std::getenv("AC2AA_SOUND_VM") || std::getenv("AC2_SOUND_VM")) {
        ps2host::iop::RunModule("MODMIDI.IRX");
        ps2host::iop::RunModule("MODHSYN.IRX");
        ps2host::iop::RunModule("SDRDRV.IRX");
        ps2host::iop::RunModule("FSIOPSND.IRX");
        ps2host::iop::RunModule("FSIOPAPM.IRX");
    } else {
        ac2::sound::RegisterNativeSound();
    }

    // Vulkan is the sole supported graphics backend (PS2HOST_RENDERER still overrides for tests).
    ps2host::SessionSetting("renderer", "vulkan");

    // Fast disc loading (--virtual-time regression runs still keep console timing).
    ps2host::SetFastLoadingDefault(true);
    ps2host::SessionSetting("fast_loading", "on");

    // Compiled VU1 fast mode (--vu-exact keeps exact flags).
    ps2host::SetVuFastDefault(true);
    ps2host::SessionSetting("vu_fast", "on");

    // Built-in HD texture pack mod: GPU upscaler (4x/2x) with mipmaps and AF.
    ps2host::texture_pack::SetUpscaleAvailable(true);

    ac2::RegisterAc2SaveImportOverrides();
    ac2::RegisterControlOverrides();
    ac2::RegisterCutsceneSkipOverrides();
    ac2::RegisterHighFpsOverrides();
    ac2::RegisterWidescreenOverrides();

#ifdef DEIMOS_ENABLE_AC2_HOOKS
    // TODO(deimos): Port each remaining module's SLUS_202.49 addresses and enable one by one.
    ac2::RegisterHdFontOverrides();
    ac2::RegisterFastSaveOverrides();
    ac2::RegisterSpatialAudioOverrides();
#endif

    ac2::RegisterPromptOverrides();
    ac2::RegisterSettingsPanel();
    ac2::RegisterLauncher();
}
