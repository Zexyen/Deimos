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

extern void F_002A5868(lifted::Context& c);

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

}  // namespace
#ifndef DEIMOS_ENABLE_AC2_HOOKS
// Stubs for settings_panel.cpp and widescreen.cpp while the remaining AC2
// guest-address modules (hd_fonts, high_fps) are not yet ported to
// SLUS_202.49. Remove each block when its module is added back to
// DEIMOS_PORT_SOURCES in CMakeLists.txt.
namespace ac2 {

bool HdFontsEnabled() { return ps2host::SettingOn("hd_fonts", true); }
void SetHdFontsEnabled(bool on) { ps2host::SetSetting("hd_fonts", on ? "on" : "off"); }
void SyncHdFontsFromSettings() {}
void HdFontsEnsureMsgBox() {}
void HdFontsObserveHudTex0(u64) {}
bool HdFontsNeedsMenuAtlas() { return false; }
bool HdFontsInDynamicText() { return false; }
bool HighFpsOnLockReticleMain(lifted::Context&) { return false; }
void HighFpsOnLockReticleProject(std::uint32_t, std::uint32_t, std::uint32_t) {}

}  // namespace ac2
#endif

void RegisterGameOverrides() {
    // SLUS_202.49 FMV field kick (odd-field UV shake fix + native video fast path)
    // and Sony SDK 2.1 libmpeg (sceMpeg*) native progressive YUV420 video HLE.
    ps2host::Override(0x002A5868u, FmvFieldKickOverride, "AC2:AA FMV: both fields from the same lines (no shake)");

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

    ac2::RegisterControlOverrides();
    ac2::RegisterWidescreenOverrides();

#ifdef DEIMOS_ENABLE_AC2_HOOKS
    // TODO(deimos): Port each remaining module's SLUS_202.49 addresses and enable one by one.
    ac2::RegisterHdFontOverrides();
    ac2::RegisterCutsceneSkipOverrides();
    ac2::RegisterFastSaveOverrides();
    ac2::RegisterHighFpsOverrides();
    ac2::RegisterSpatialAudioOverrides();
#endif

    ac2::RegisterPromptOverrides();
    ac2::RegisterSettingsPanel();
    ac2::RegisterLauncher();
}
