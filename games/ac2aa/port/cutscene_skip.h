/*
 * Armored Core 2: Another Age (Deimos): skip in-game mission dialogue cutscenes
 * by pressing Start.
 */

#ifndef AC2_PORT_CUTSCENE_SKIP_H
#define AC2_PORT_CUTSCENE_SKIP_H

namespace lifted {
struct Context;
}

namespace ac2 {

/* Registers host overrides that detect a Start press during an in-game
   scripted mission cutscene and fast-forward the simulation cleanly until
   player control returns (or the mission ends). */
void RegisterCutsceneSkipOverrides();

/* True while headless cutscene fast-forward is actively stepping frames inside
   F_001083B0 (used by high_fps.cpp's mission-loop overrides to omit rendering
   and pad-edge work during skip). */
bool CutsceneSkipActive();

/* Advances F_00130C60's fade state machine without issuing GS draw packets
   while skipping; returns true if handled (false to fall through to F_00130C60). */
bool CutsceneSkipOnFadeRender(lifted::Context& c);

}  // namespace ac2

#endif  /* AC2_PORT_CUTSCENE_SKIP_H */
