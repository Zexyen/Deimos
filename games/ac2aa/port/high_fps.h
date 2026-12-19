#pragma once
/*
 * Armored Core 2: Another Age (Deimos): high frame rate and unlocked frame rate
 * support (60, 120, 144, display refresh, and unlocked).
 *
 * AC2:AA runs a fixed 60 Hz simulation in its 1P mission/arena/replay loop
 * (F_001083B0). Above 60 FPS (or unlocked), the simulation still steps at exact
 * 59.94 Hz while in-between pictures interpolate the camera (View / RenderView /
 * InvViewRot / ViewProj / RenderViewProj rebuilt from world eye position and
 * orthonormal rotation), ACs, AC parts, enemies, scene/prop objects, bone
 * hierarchies, and active particles/projectiles, then restore canonical RAM
 * immediately after 3D rendering so physics, collision, and event scripts never
 * see interpolated values.
 */

#include <cstdint>

namespace lifted {
struct Context;
}

namespace ac2 {

void RegisterHighFpsOverrides();

// Hooks invoked from shared mission-loop overrides (registered directly by
// high_fps.cpp while cutscene_skip.cpp is unported, and reusable from
// cutscene_skip.cpp once ported so there are no conflicting overrides).
void HighFpsOnVsyncSwap(lifted::Context& c, bool in_mission_loop, bool cutscene_skipping);
void HighFpsAfterVsyncSwap(lifted::Context& c, bool in_mission_loop, bool cutscene_skipping);
bool HighFpsShouldSkipStep();
bool HighFpsMenuPaused();
bool HighFpsOnTerrainBuild(lifted::Context& c);
bool HighFpsOnSceneRender(lifted::Context& c);
bool HighFpsOnHudRender(lifted::Context& c);
bool HighFpsOnMsgRender(lifted::Context& c);
void HighFpsOnCutsceneSkipStart();

// Hooks for AC2:AA's three lock-on reticle functions (F_00163618, F_00164098,
// F_00163298) and 3D-to-GS projection (F_00125D60) so widescreen pivot capture
// and high-FPS reticle smoothing compose cleanly without conflicting overrides.
bool HighFpsOnLockReticleMain(lifted::Context& c);
bool HighFpsOnLockReticleFunc(lifted::Context& c, void (*orig_fn)(lifted::Context&));
void HighFpsOnLockReticleProject(std::uint32_t ra, std::uint32_t pos_ptr, std::uint32_t out_ptr);

}  // namespace ac2
