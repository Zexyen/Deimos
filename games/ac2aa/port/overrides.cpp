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
