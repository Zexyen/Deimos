/*
 * Armored Core 2: Another Age (SLUS_202.49): Arbitrary aspect ratio scaling
 * and HUD / UI anchoring.
 *
 * 1. 3D Projection (Hor+ for aspect > 4:3, Vert+ for aspect < 4:3):
 *    - F_002C4D80 is Sony's sceVu0ViewScreenMatrix(m, cz, ax, ay, cx, cy, ...).
 *      AC2:AA builds its main screen projection matrix at 0x002FBF80 (and a
 *      submenu 3D matrix in F_00283138). 0x002FC000 is the offscreen shadow
 *      projection (ay = -1.0f) and 0x01C1B4B0 is the 64x64 offscreen render
 *      target projection (ay = 1.0f); both are left untouched.
 *    - F_001BE1B8 is an event-script FOV/zoom opcode that overwrites
 *      0x002FBF80's m[0][0] and m[1][1] directly.
 *    - WidescreenOnFrame() updates 0x002FBF80 and 0x0045FFB0 live whenever
 *      PictureAspect() changes (e.g., switching aspect ratio in F1/F9 or
 *      resizing in auto mode).
 *
 * 2. In-game HUD & 2D (F_0010AF30):
 *    - All 34 in-game HUD slots in 0x0043E820 (F_00116628 / F_001167F8 /
 *      F_00116998 / F_00116A08), radar blips & area bounds (F_001202B0),
 *      dialogue MESSAGE box (F_001A16D0 -> F_001A08C0 / F_001A0BF0), pause
 *      menu (F_001045B8), and lock-on target reticles (F_00165128) submit GIF
 *      PATH3 packets through F_0010AF30.
 *    - Each HUD slot is registered with ps2host::hud so it supports:
 *        * HUD LAYOUT = CORNERS (outer HUD elements anchored to screen corners
 *          and edges, center widgets centered) or CENTERED (4:3 safe zone),
 *        * F10 HUD Editor for moving any individual HUD element live between
 *          left, centre, right, or stretch.
 *    - 3D-projected enemy lock-on reticles (F_00163298 / F_00163618 /
 *      F_00164098 / F_00164AC8 -> F_00165128) are squeezed around their own
 *      3D-projected midpoint (captured via F_00125D60) so they stay locked
 *      onto 3D targets while keeping square proportions.
 *    - The 3D FCS lock-on box (F_00164C80) is projected through 0x002FBF80
 *      directly, so it automatically matches the 3D field of view and lock cone.
 *
 * 3. Menus & UI (F_00272730, F_002724E8, F_00289638, F_001C73C0, SetPath2Filter):
 *    - Menu 3D projection (F_001C73C0 -> 0x0045FFB0) and 4-quadrant backdrop
 *      vignette (F_0021A8D0 / F_0021AA98) fill the full widescreen canvas.
 *    - MENU LAYOUT = EXTENDED (default) extends 3-slice/5-slice top header and
 *      bottom footer bars edge-to-edge (preserving 1:1 caps) via F_001C9048 /
 *      F_001CA100 / F_001CAA98, anchors Garage / Assembly / Color side panels
 *      and left-sidecar 3D previews to the edges whenever the 3D AC
 *      (F_001E75E8 / F_001F87F0 / F_001FBD00) or left-column preview is active, and keeps Shop /
 *      Depository panels (F_00253958), split footers, modal popups, and
 *      centered multi-column forms intact.
 *    - MENU LAYOUT = CENTERED keeps all menu panels in the 4:3 safe area while
 *      still stretching the 3D hangar/world-map/tunnel and backdrop vignette
 *      full-width.
 */

#include "widescreen.h"
#include "hd_fonts.h"
#include "high_fps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "ps2host/host.h"
#include "ps2host/hud.h"
#include "ps2host/memory.h"
#include "ps2host/native_video.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

// 3D projection & cutscene FOV functions (SLUS_202.49).
extern void F_002C4D80(lifted::Context& c);
extern void F_001C73C0(lifted::Context& c);
extern void F_001BE1B8(lifted::Context& c);

#ifndef DEIMOS_ENABLE_AC2_HOOKS
// Alt VSync swap (main VSync 0x0010AE08 is owned by high_fps.cpp, which calls
// WidescreenOnFrame() before HighFpsOnVsyncSwap).
extern void F_0010AD90(lifted::Context& c);
#endif

// GIF PATH3 submitters & menu UI builders.
extern void F_0010AF30(lifted::Context& c);
extern void F_00272730(lifted::Context& c);
extern void F_002724E8(lifted::Context& c);
extern void F_00289638(lifted::Context& c);
extern void F_00283138(lifted::Context& c);
extern void F_00283A60(lifted::Context& c);
extern void F_00207200(lifted::Context& c);
extern void F_0020A2C0(lifted::Context& c);
extern void F_0020A3F8(lifted::Context& c);
extern void F_001C9048(lifted::Context& c);
extern void F_001CA100(lifted::Context& c);
extern void F_001CAA98(lifted::Context& c);
extern void F_001CEE68(lifted::Context& c);
extern void F_0021A8D0(lifted::Context& c);
extern void F_0021AA98(lifted::Context& c);
extern void F_001E75E8(lifted::Context& c);
extern void F_001F87F0(lifted::Context& c);
extern void F_001FBD00(lifted::Context& c);

// In-game HUD, VS HUD, radar blips, lock-on reticles, message box, pause menu.
extern void F_001167F8(lifted::Context& c);
extern void F_00116998(lifted::Context& c);
extern void F_00116A08(lifted::Context& c);
extern void F_001202B0(lifted::Context& c);
extern void F_00125D60(lifted::Context& c);
extern void F_00163298(lifted::Context& c);
extern void F_00163618(lifted::Context& c);
extern void F_00164098(lifted::Context& c);
extern void F_00164AC8(lifted::Context& c);
extern void F_00165128(lifted::Context& c);
extern void F_001A08C0(lifted::Context& c);
extern void F_001A0BF0(lifted::Context& c);
extern void F_001045B8(lifted::Context& c);

// Title screen, splash/loading art, and FMV playback.
extern void F_001A9AE8(lifted::Context& c);
extern void F_001A9090(lifted::Context& c);
extern void F_001A73D0(lifted::Context& c);
extern void F_002A3A40(lifted::Context& c);

// HUD / UI ST sprite emitters (/255.0f UV divisor + CLAMP=REPEAT fix)
// and menu header text emitter (u1 = u0 + w + 1 bleed fix).
extern void F_0010DB00(lifted::Context& c);
extern void F_00115A00(lifted::Context& c);
extern void F_00115C38(lifted::Context& c);
extern void F_00115D60(lifted::Context& c);
extern void F_00115FF8(lifted::Context& c);
extern void F_001A72D0(lifted::Context& c);
extern void F_001B0488(lifted::Context& c);
extern void F_00272C38(lifted::Context& c);
extern void F_001D4658(lifted::Context& c);
extern void F_001D46D8(lifted::Context& c);

// 34 HUD slot draw handlers (table at 0x0043E820).
extern void F_001173F8(lifted::Context& c);
extern void F_00117830(lifted::Context& c);
extern void F_00117C30(lifted::Context& c);
extern void F_00118058(lifted::Context& c);
extern void F_00118588(lifted::Context& c);
extern void F_001189C0(lifted::Context& c);
extern void F_00118B48(lifted::Context& c);
extern void F_00119598(lifted::Context& c);
extern void F_00119868(lifted::Context& c);
extern void F_00119AF8(lifted::Context& c);
extern void F_00119D80(lifted::Context& c);
extern void F_0011AC60(lifted::Context& c);
extern void F_0011AFA8(lifted::Context& c);
extern void F_0011B1B8(lifted::Context& c);
extern void F_0011B3D0(lifted::Context& c);
extern void F_0011B9A0(lifted::Context& c);
extern void F_0011BD08(lifted::Context& c);
extern void F_0011C388(lifted::Context& c);
extern void F_0011C9F0(lifted::Context& c);
extern void F_0011CE50(lifted::Context& c);
extern void F_00119348(lifted::Context& c);
extern void F_00118D30(lifted::Context& c);
extern void F_00119130(lifted::Context& c);
extern void F_0011DE08(lifted::Context& c);
extern void F_0011E220(lifted::Context& c);
extern void F_0011E6E0(lifted::Context& c);
extern void F_0011EC10(lifted::Context& c);
extern void F_0011F078(lifted::Context& c);
extern void F_0011F418(lifted::Context& c);
extern void F_0011F6A0(lifted::Context& c);
extern void F_0011F908(lifted::Context& c);
extern void F_0011FBA0(lifted::Context& c);
extern void F_0011FE58(lifted::Context& c);
extern void F_0011D060(lifted::Context& c);

// VS split-screen per-player HUD slot handlers (called by F_001167F8 / F_00116998 / F_00116A08).
extern void F_001211B8(lifted::Context& c);
extern void F_00121320(lifted::Context& c);
extern void F_00121C28(lifted::Context& c);
extern void F_00121F98(lifted::Context& c);
extern void F_00122268(lifted::Context& c);
extern void F_001223A0(lifted::Context& c);
extern void F_00122588(lifted::Context& c);
extern void F_00122820(lifted::Context& c);
extern void F_001229B0(lifted::Context& c);
extern void F_00122BF8(lifted::Context& c);
extern void F_00123008(lifted::Context& c);
extern void F_00123220(lifted::Context& c);
extern void F_001237F0(lifted::Context& c);

namespace ac2 {
namespace {

using ps2host::hud::Anchor;
using ps2host::hud::ElementId;

// Guest addresses (SLUS_202.49).
constexpr u32 kAddrViewScreenMatrix = 0x002C4D80u;
constexpr u32 kAddrMenuViewScreenMatrix = 0x001C73C0u;
constexpr u32 kAddrOpCameraFov = 0x001BE1B8u;
constexpr u32 kMainProjMatrix = 0x002FBF80u;
constexpr u32 kShadowProjMatrix = 0x002FC000u;
constexpr u32 kViewMatrix = 0x002FC180u;
constexpr u32 kViewProjMatrix = 0x002FC380u;
constexpr u32 kRenderViewProjMatrix = 0x002FC500u;
constexpr u32 kEnvProjMatrix = 0x01C1B4B0u;
constexpr u32 kMenuProjMatrix = 0x0045FFB0u;

#ifndef DEIMOS_ENABLE_AC2_HOOKS
constexpr u32 kAddrVsyncSwapAlt = 0x0010AD90u;
#endif

constexpr u32 kAddrGifSprSend = 0x0010AF30u;
constexpr u32 kAddrMenuGifSend = 0x00272730u;
constexpr u32 kAddrMenuGifReg = 0x002724E8u;
constexpr u32 kAddrSubMenuGifSend = 0x00289638u;
constexpr u32 kAddrSubMenu3DDraw = 0x00283138u;
constexpr u32 kAddrSubMenu3DSubmit = 0x00283A60u;
constexpr u32 kAddrMenuFrameStart = 0x00207200u;
constexpr u32 kAddrMenuVifKick2 = 0x0020A2C0u;
constexpr u32 kAddrMenuVifKick1 = 0x0020A3F8u;
constexpr u32 kAddrMenuWin3Slice = 0x001C9048u;
constexpr u32 kAddrMenuWinBorder = 0x001CA100u;
constexpr u32 kAddrMenuWinAlt = 0x001CAA98u;
constexpr u32 kAddrMenuStringDraw = 0x001CEE68u;
constexpr u32 kAddrMenuVignette1 = 0x0021A8D0u;
constexpr u32 kAddrMenuVignette2 = 0x0021AA98u;
constexpr u32 kAddrMenuAcDraw = 0x001E75E8u;
constexpr u32 kAddrMenuAcDrawAlt = 0x001F87F0u;
constexpr u32 kAddrMenuAcDrawVs = 0x001FBD00u;
constexpr u32 kMenuDmaStateAddr = 0x00468330u;
constexpr u32 kMenuSpriteWritePtrOff = 0x2D0u;
constexpr u32 kMenuWinTableAddr = 0x01CD1680u;
constexpr u32 kMenuWinTableCount = 192u;
constexpr u32 kMenuTextCursorXAddr = 0x01CD19E0u;

constexpr u32 kAddrHudVs = 0x001167F8u;
constexpr u32 kAddrHudVsShared = 0x00116998u;
constexpr u32 kAddrHudReplay = 0x00116A08u;
constexpr u32 kAddrRadarBlips = 0x001202B0u;
constexpr u32 kAddrProject3D = 0x00125D60u;
constexpr u32 kAddrLockReticleMain0 = 0x00163618u;
constexpr u32 kAddrLockReticleMain1 = 0x00164098u;
constexpr u32 kAddrLockReticleMain2 = 0x00163298u;
constexpr u32 kAddrLockReticleSub = 0x00164AC8u;
constexpr u32 kAddrLockReticleSend = 0x00165128u;
constexpr u32 kAddrMsgTextDraw = 0x001A08C0u;
constexpr u32 kAddrMsgBoxDraw = 0x001A0BF0u;
constexpr u32 kAddrPauseDraw = 0x001045B8u;
constexpr u32 kAddrTitleLoop = 0x001A9AE8u;
constexpr u32 kAddrTitleMenu = 0x001A9090u;
constexpr u32 kAddrSplashBlit = 0x001A73D0u;
constexpr u32 kAddrFmvPlay = 0x002A3A40u;

constexpr u32 kAddrUiSpriteD5A8 = 0x0010DB00u;
constexpr u32 kAddrHudSprite44A0 = 0x00115A00u;
constexpr u32 kAddrHudTexSetup = 0x00115C38u;
constexpr u32 kAddrHudGlyph4800 = 0x00115D60u;
constexpr u32 kAddrHudGlyph4A98 = 0x00115FF8u;
constexpr u32 kAddrUiSpriteECE0 = 0x001A72D0u;
constexpr u32 kAddrUiSpriteA0008 = 0x001B0488u;
constexpr u32 kAddrMenuHeaderText = 0x00272C38u;
constexpr u32 kAddrMenuGlyphDecodeFixed = 0x001D4658u;
constexpr u32 kAddrMenuTextUpdateRa = 0x001D1638u;  // call site inside F_001D15C0

// Context IDs for ps2host::hud keys ("hud.<context>.<object>.<cell>").
constexpr u32 kCtxHud = 0x00116628u;
constexpr u32 kCtxHudVs = 0x001167F8u;
constexpr u32 kCtxMsg = 0x001A16D0u;
constexpr u32 kCtxPause = 0x00103ED8u;
constexpr u32 kCtxTitle = 0x001A9AE8u;
constexpr u32 kCtxSplash = 0x001A73D0u;
constexpr u32 kCtxMenu = 0x00272730u;
constexpr u32 kCtxMenuPath2 = 0x00272731u;

// GP-relative scratchpad / packet buffer offsets (SLUS_202.49).
constexpr u32 kGpMenuBufIdx = 0xFFFFB868u;
constexpr u32 kGpMenuBufTable = 0xFFFFB050u;
constexpr u32 kGpHudPktPtr = 0xFFFFB4C0u;

// Standard AC2 screen GS coordinate space (640 x 224 field mode, XYOFFSET = 1728, 1936).
constexpr int kOfxMainGs = 0x6C00;          // 1728 << 4
constexpr int kOfyMainGs = 0x7900;          // 1936 << 4
constexpr int kCenterXGs = 0x8000;          // 2048 << 4 (screen x = 320)
constexpr int kCenterYGs = 0x8000;          // 2048 << 4 (screen y = 112)
constexpr int kHalfXFullGs = 0x1400;        // 320 << 4
constexpr int kHalfXSplitGs = 0x0A00;       // 160 << 4 (2P vertical split)
constexpr int kHalfYGs = 0x0700;            // 112 << 4

constexpr float kBaseAspect = 4.0f / 3.0f;

float BitsToFloat(u32 bits) {
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

u32 FloatToBits(float f) {
    u32 bits = 0;
    std::memcpy(&bits, &f, sizeof bits);
    return bits;
}

struct AspectScale {
    float sx = 1.0f;    // Horizontal squeeze (<= 1.0 for aspect >= 4:3; Hor+)
    float sy = 1.0f;    // Vertical squeeze (<= 1.0 for aspect < 4:3; Vert+)
    bool active = false;
};

AspectScale CurrentAspectScale() {
    float aspect = ps2host::PictureAspect();
    if (!(aspect > 0.0f)) aspect = kBaseAspect;
    aspect = std::clamp(aspect, 0.5f, 5.0f);
    const float ratio = aspect / kBaseAspect;
    if (std::fabs(ratio - 1.0f) < 1e-4f) return {};
    AspectScale s;
    s.active = true;
    if (ratio > 1.0f) {
        s.sx = 1.0f / ratio;
        s.sy = 1.0f;
    } else {
        s.sx = 1.0f;
        s.sy = ratio;
    }
    return s;
}

// Tracked unscaled 4:3 projection matrix values at 0x002FBF80 and 0x0045FFB0
// so live aspect ratio changes (F1 menu or window resizing in auto mode) apply
// immediately on both gameplay and menu 3D scenes.
bool g_proj_valid = false;
float g_proj_base_m00 = 0.0f;
float g_proj_base_m11 = 0.0f;
float g_proj_applied_sx = 1.0f;
float g_proj_applied_sy = 1.0f;

bool g_menu_proj_valid = false;
bool g_menu_proj_edge_anchor = false;
float g_menu_proj_base_m00 = 0.0f;
float g_menu_proj_base_m11 = 0.0f;
float g_menu_proj_base_cx = 2048.0f;
float g_menu_proj_base_cy = 2048.0f;
float g_menu_proj_applied_sx = 1.0f;
float g_menu_proj_applied_sy = 1.0f;

int g_submenu_3d_depth = 0;

bool MenuExtendedEnabled();
float PlaceMenuProjX(float cx, float sx, bool edge_anchor);
bool g_last_menu_extended = true;

void RefreshMainViewProj(ps2host::Memory& mem) {
    float v[16], p[16];
    for (int i = 0; i < 16; ++i) {
        v[i] = BitsToFloat(u32(mem.Read(kViewMatrix + u32(i * 4), 4)));
        p[i] = BitsToFloat(u32(mem.Read(kMainProjMatrix + u32(i * 4), 4)));
        if (!std::isfinite(v[i]) || !std::isfinite(p[i])) return;
    }
    auto dot3 = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    constexpr float kTol = 0.02f;
    for (int r = 0; r < 3; ++r) {
        if (std::fabs(dot3(v + 4 * r, v + 4 * r) - 1.0f) >= kTol) return;
    }
    if (std::fabs(dot3(v, v + 4)) >= kTol || std::fabs(dot3(v, v + 8)) >= kTol ||
        std::fabs(dot3(v + 4, v + 8)) >= kTol) {
        return;
    }
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float val = v[r * 4 + 0] * p[0 * 4 + c] + v[r * 4 + 1] * p[1 * 4 + c] +
                              v[r * 4 + 2] * p[2 * 4 + c] + v[r * 4 + 3] * p[3 * 4 + c];
            const u32 bits = FloatToBits(val);
            mem.Write(kViewProjMatrix + u32((r * 4 + c) * 4), bits, 4);
            mem.Write(kRenderViewProjMatrix + u32((r * 4 + c) * 4), bits, 4);
        }
    }
}

void ApplyLiveMainProjection(const AspectScale& s) {
    ps2host::Memory& mem = ps2host::GuestMemory();
    if (g_proj_valid && (s.sx != g_proj_applied_sx || s.sy != g_proj_applied_sy)) {
        mem.Write(kMainProjMatrix + 0x00u, FloatToBits(g_proj_base_m00 * s.sx), 4);
        mem.Write(kMainProjMatrix + 0x14u, FloatToBits(g_proj_base_m11 * s.sy), 4);
        g_proj_applied_sx = s.sx;
        g_proj_applied_sy = s.sy;
        // Recompute ViewProj = View * Proj immediately so aspect changes
        // appear live on paused frames where camera updates are skipped.
        RefreshMainViewProj(mem);
    }
    if (g_menu_proj_valid &&
        (s.sx != g_menu_proj_applied_sx || s.sy != g_menu_proj_applied_sy ||
         MenuExtendedEnabled() != g_last_menu_extended)) {
        mem.Write(kMenuProjMatrix + 0x00u, FloatToBits(g_menu_proj_base_m00 * s.sx), 4);
        mem.Write(kMenuProjMatrix + 0x14u, FloatToBits(g_menu_proj_base_m11 * s.sy), 4);
        const float cx = PlaceMenuProjX(g_menu_proj_base_cx, s.sx, g_menu_proj_edge_anchor);
        const float cy = 2048.0f + (g_menu_proj_base_cy - 2048.0f) * s.sy;
        mem.Write(kMenuProjMatrix + 0x20u, FloatToBits(cx), 4);
        mem.Write(kMenuProjMatrix + 0x24u, FloatToBits(cy), 4);
        g_menu_proj_applied_sx = s.sx;
        g_menu_proj_applied_sy = s.sy;
        g_last_menu_extended = MenuExtendedEnabled();
    }
}

// ------------------------------------------------------------------ HUD metadata

struct HudSlotMeta {
    u32 addr;
    void (*orig)(lifted::Context&);
    const char* name;
    char cell[3];
    Anchor corner_anchor;
};

constexpr HudSlotMeta kHudSlots[34] = {
    {0x001173F8u, F_001173F8, "RADAR",      "TR", Anchor::kRight},   // [0]  Radar + compass N/S/E/W
    {0x00117830u, F_00117830, "AP",         "TL", Anchor::kLeft},    // [1]  Player AP counter
    {0x00117C30u, F_00117C30, "ENEMY AP",   "TL", Anchor::kLeft},    // [2]  Enemy / 2P AP
    {0x00118058u, F_00118058, "ENERGY",     "ML", Anchor::kLeft},    // [3]  Energy gauge
    {0x00118588u, F_00118588, "WEAPON",     "MR", Anchor::kRight},   // [4]  Right-arm weapon & ammo
    {0x001189C0u, F_001189C0, "BOOST IND",  "ML", Anchor::kLeft},    // [5]  Left indicator
    {0x00118B48u, F_00118B48, "SUB WEAPON", "MR", Anchor::kRight},   // [6]  Sub-weapon / ammo
    {0x00119598u, F_00119598, "TIMER",      "TC", Anchor::kCentre},  // [7]  Top-center timer
    {0x00119868u, F_00119868, "HEAT",       "BR", Anchor::kRight},   // [8]  Heat gauge
    {0x00119AF8u, F_00119AF8, "OVERBOOST",  "BC", Anchor::kCentre},  // [9]  Bottom-center status
    {0x00119D80u, F_00119D80, "ARENA BAR",  "BC", Anchor::kCentre},  // [10] Bottom-center bar
    {0x0011AC60u, F_0011AC60, "STATUS",     "BC", Anchor::kCentre},  // [11] Bottom-center status
    {0x0011AFA8u, F_0011AFA8, "VS P1",      "TC", Anchor::kCentre},  // [12] Top-center-left VS
    {0x0011B1B8u, F_0011B1B8, "VS P2",      "TC", Anchor::kCentre},  // [13] Top-center-right VS
    {0x0011B3D0u, F_0011B3D0, "HEAT NUM",   "BR", Anchor::kRight},   // [14] Bottom-right heat/temp
    {0x0011B9A0u, F_0011B9A0, "SPEED",      "ML", Anchor::kLeft},    // [15] Speedometer
    {0x0011BD08u, F_0011BD08, "ALTITUDE",   "TR", Anchor::kRight},   // [16] Altitude below radar
    {0x0011C388u, F_0011C388, "TARGET AP",  "TC", Anchor::kCentre},  // [17] Top-center target gauge
    {0x0011C9F0u, F_0011C9F0, "BL GAUGE",   "BL", Anchor::kLeft},    // [18] Bottom-left gauge
    {0x0011CE50u, F_0011CE50, "BL INFO",    "BL", Anchor::kLeft},    // [19] Bottom-left info
    {0x00119348u, F_00119348, "EXTENSION",  "TR", Anchor::kRight},   // [20] Extension operating
    {0x00118D30u, F_00118D30, "AREA WARN",  "TR", Anchor::kRight},   // [21] Leaving area warning
    {0x00119130u, F_00119130, "WARN BOX",   "TR", Anchor::kRight},   // [22] Top-right warning
    {0x0011DE08u, F_0011DE08, "BANNER",     "MC", Anchor::kCentre},  // [23] Mission banner
    {0x0011E220u, F_0011E220, "BANNER",     "MC", Anchor::kCentre},  // [24] Mission banner
    {0x0011E6E0u, F_0011E6E0, "BANNER",     "MC", Anchor::kCentre},  // [25] Mission banner
    {0x0011EC10u, F_0011EC10, "BANNER",     "MC", Anchor::kCentre},  // [26] Mission banner
    {0x0011F078u, F_0011F078, "START",      "MC", Anchor::kCentre},  // [27] START banner
    {0x0011F418u, F_0011F418, "BANNER",     "MC", Anchor::kCentre},  // [28] Mission banner
    {0x0011F6A0u, F_0011F6A0, "BANNER",     "MC", Anchor::kCentre},  // [29] Mission banner
    {0x0011F908u, F_0011F908, "BANNER",     "MC", Anchor::kCentre},  // [30] Mission banner
    {0x0011FBA0u, F_0011FBA0, "BANNER",     "MC", Anchor::kCentre},  // [31] Mission banner
    {0x0011FE58u, F_0011FE58, "BANNER",     "MC", Anchor::kCentre},  // [32] Mission banner
    {0x0011D060u, F_0011D060, "PITCH",      "MC", Anchor::kCentre},  // [33] Center pitch/alt brackets
};

struct VsSlotMeta {
    u32 addr;
    void (*orig)(lifted::Context&);
    const char* name;
    char cell[3];
    Anchor corner_anchor;
};

constexpr VsSlotMeta kVsSlots[] = {
    {0x001211B8u, F_001211B8, "VS RADAR",  "TR", Anchor::kRight},
    {0x00121320u, F_00121320, "VS AP",     "TL", Anchor::kLeft},
    {0x00121C28u, F_00121C28, "VS ENERGY", "ML", Anchor::kLeft},
    {0x00121F98u, F_00121F98, "VS WEAPON", "MR", Anchor::kRight},
    {0x00122268u, F_00122268, "VS IND L",  "ML", Anchor::kLeft},
    {0x001223A0u, F_001223A0, "VS SUBWPN", "MR", Anchor::kRight},
    {0x00122588u, F_00122588, "VS HEAT",   "BR", Anchor::kRight},
    {0x00122820u, F_00122820, "VS BL",     "BL", Anchor::kLeft},
    {0x001229B0u, F_001229B0, "VS EXT",    "TR", Anchor::kRight},
    {0x00122BF8u, F_00122BF8, "VS WARN",   "TR", Anchor::kRight},
    {0x00123008u, F_00123008, "VS WARN2",  "TR", Anchor::kRight},
    {0x00123220u, F_00123220, "VS TIMER",  "TC", Anchor::kCentre},
    {0x001237F0u, F_001237F0, "REPLAY",    "TL", Anchor::kLeft},
};

// Defaults table for CORNERS HUD layout.
constexpr std::pair<const char*, Anchor> kCornerDefaults[] = {
    // Mission / Arena HUD: left-edge elements.
    {"hud.116628.117830.", Anchor::kLeft},   // AP
    {"hud.116628.117C30.", Anchor::kLeft},   // ENEMY AP
    {"hud.116628.118058.", Anchor::kLeft},   // ENERGY
    {"hud.116628.1189C0.", Anchor::kLeft},   // BOOST IND
    {"hud.116628.11B9A0.", Anchor::kLeft},   // SPEED
    {"hud.116628.11C9F0.", Anchor::kLeft},   // BL GAUGE
    {"hud.116628.11CE50.", Anchor::kLeft},   // BL INFO
    // Mission / Arena HUD: right-edge elements.
    {"hud.116628.1173F8.", Anchor::kRight},  // RADAR (+ blips & area bounds)
    {"hud.116628.118588.", Anchor::kRight},  // WEAPON
    {"hud.116628.118B48.", Anchor::kRight},  // SUB WEAPON
    {"hud.116628.119868.", Anchor::kRight},  // HEAT
    {"hud.116628.11B3D0.", Anchor::kRight},  // HEAT NUM
    {"hud.116628.11BD08.", Anchor::kRight},  // ALTITUDE
    {"hud.116628.119348.", Anchor::kRight},  // EXTENSION
    {"hud.116628.118D30.", Anchor::kRight},  // AREA WARN
    {"hud.116628.119130.", Anchor::kRight},  // WARN BOX
    // VS split-screen HUD: left/right within each player's half.
    {"hud.1167F8.121320.", Anchor::kLeft},
    {"hud.1167F8.121C28.", Anchor::kLeft},
    {"hud.1167F8.122268.", Anchor::kLeft},
    {"hud.1167F8.122820.", Anchor::kLeft},
    {"hud.1167F8.1237F0.", Anchor::kLeft},
    {"hud.1167F8.1211B8.", Anchor::kRight},
    {"hud.1167F8.121F98.", Anchor::kRight},
    {"hud.1167F8.1223A0.", Anchor::kRight},
    {"hud.1167F8.122588.", Anchor::kRight},
    {"hud.1167F8.1229B0.", Anchor::kRight},
    {"hud.1167F8.122BF8.", Anchor::kRight},
    {"hud.1167F8.123008.", Anchor::kRight},
};

const char* HudElementName(const ElementId& id) {
    if (id.context == kCtxMsg) return "MESSAGE";
    if (id.context == kCtxPause) return "PAUSE";
    if (id.context == kCtxTitle) return "TITLE";
    if (id.context == kCtxSplash) return "SPLASH";
    if (id.context == kCtxMenu || id.context == kCtxMenuPath2) return "MENU";
    for (const auto& s : kHudSlots) {
        if (s.addr == id.object) return s.name;
    }
    for (const auto& s : kVsSlots) {
        if (s.addr == id.object) return s.name;
    }
    return "";
}

bool HudCornersEnabled() {
    return ps2host::Setting("hud_layout", "corners") != "centered";
}

bool MenuExtendedEnabled() {
    return ps2host::Setting("menu_layout", "extended") != "centered";
}

bool g_last_hud_corners = true;

// ------------------------------------------------------------------ Menu UI extension state

enum class MenuSpanKind {
    kStretch,      // Fullscreen 4-quadrant menu backdrop vignette (always stretched)
    kExtendBar,    // 3-slice / 5-slice header or footer bar extended across widescreen
    kAnchorLeft,   // Top-left title badge
    kAnchorRight,  // Top-right badge
    kAnchorCentre, // Centered modal dialog box or split footer box
    kBodyBox,      // Body panel (left/right anchored on 3D AC hangar screens, else centered)
    kTextSpan,     // Complete menu string drawn via F_001B9EE8 (anchors whole string together)
};

struct MenuPacketSpan {
    u32 lo = 0;
    u32 hi = 0;
    MenuSpanKind kind = MenuSpanKind::kAnchorCentre;
    int mid_x0_gs = kCenterXGs;
    int mid_x1_gs = kCenterXGs;
    Anchor body_anchor = Anchor::kCentre;
    float text_x0 = 0.0f;
    float text_x1 = 0.0f;
};

struct MenuRect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

struct MenuFrameState {
    bool has_ac_3d = false;
    bool has_full_footer = false;
    float full_footer_y0 = 999.0f;
    bool menu_extended = true;
    std::vector<MenuPacketSpan> spans;
    std::vector<MenuRect> modal_rects;

    void Reset() {
        has_ac_3d = false;
        has_full_footer = false;
        full_footer_y0 = 999.0f;
        spans.clear();
        modal_rects.clear();
    }

    const MenuPacketSpan* FindSpan(u32 from) const {
        for (const auto& sp : spans) {
            if (from >= sp.lo && from < sp.hi) return &sp;
        }
        return nullptr;
    }

    bool InsideModal(float cx, float cy) const {
        for (const auto& r : modal_rects) {
            if (cx >= r.x0 - 4.0f && cx <= r.x1 + 4.0f && cy >= r.y0 - 4.0f && cy <= r.y1 + 4.0f) {
                return true;
            }
        }
        return false;
    }
};

// EE thread builds g_menu_frame_ee during the frame and publishes an immutable
// snapshot into g_menu_frame_vif via ps2host::Vif1Run right before each menu
// VIF1 DMA kick (F_001ED3C0 / F_001ED288), so Path2MenuFilter on the async
// VIF1 worker thread never races with MenuFrameStartOverride or next-frame
// draws.
MenuFrameState g_menu_frame_ee;
MenuFrameState g_menu_frame_vif;

float PlaceMenuProjX(float cx, float sx, bool edge_anchor) {
    if (std::fabs(cx - 2048.0f) <= 0.5f) return cx;
    if (edge_anchor && MenuExtendedEnabled() && sx < 1.0f) {
        if (cx < 2040.0f) {
            // Left-side 3D part preview box: anchor left.
            return 1728.0f + (cx - 1728.0f) * sx;
        }
        if (cx > 2056.0f) {
            // Right-side 3D AC: anchor right.
            return 1728.0f + 640.0f - (640.0f - (cx - 1728.0f)) * sx;
        }
    }
    return 2048.0f + (cx - 2048.0f) * sx;
}

void ApplyHudGameConfig() {
    g_last_hud_corners = HudCornersEnabled();
    ps2host::hud::Game g;
    if (g_last_hud_corners) {
        g.defaults = kCornerDefaults;
        g.default_count = sizeof(kCornerDefaults) / sizeof(kCornerDefaults[0]);
    } else {
        g.defaults = nullptr;
        g.default_count = 0;
    }
    g.width = 640.0f;
    g.height = 224.0f;
    g.name = HudElementName;
    g.can_pause = false;
    ps2host::hud::SetGame(g);
}

// ------------------------------------------------------------------ Scope stack

enum class DrawMode {
    kNone,
    kAnchored2D,        // Anchor via ps2host::hud (HUD, MESSAGE, Pause, Menu)
    kLockReticle3D,     // Squeeze width around each sprite's own 3D-projected center
};

struct DrawScope {
    DrawMode mode = DrawMode::kNone;
    ElementId id{};
    int half_x_gs = kHalfXFullGs;
    bool has_pivot = false;
    int pivot_x_gs = kCenterXGs;
    int pivot_y_gs = kCenterYGs;
    bool skip_draw = false;
    bool is_path2_menu = false;
    const MenuPacketSpan* menu_span = nullptr;
};

DrawScope g_scope{};
int g_vs_split_depth = 0;
int g_hud_clamp_depth = 0;
int g_st255_d5a8_depth = 0;
int g_st255_msgbox_depth = 0;
int g_menu_header_text_depth = 0;

bool HudTexDims(u64 tex0, float& w, float& h) {
    const u32 tw = u32((tex0 >> 26) & 0xFu);
    const u32 th = u32((tex0 >> 30) & 0xFu);
    if (tw < 4u || tw > 10u || th < 4u || th > 10u) return false;
    w = float(1u << tw);
    h = float(1u << th);
    return true;
}

bool IsTex256x256(u64 tex0) {
    return ((tex0 >> 26) & 0xFu) == 8u && ((tex0 >> 30) & 0xFu) == 8u;
}

// AC2's HUD sprite emitters divide integer texel coordinates [0..W] x [0..H] by
// (W-1, H-1) instead of (W, H) (e.g. 255.0f on 256x256 HUD sheets and 255/127
// on the 256x128 radar backdrop), shifting UVs up to +1.0 full texel (skipping
// the top row of small ammo digits at y=248, wrapping 256/255=1.0039 to row 0,
// and pushing the radar backdrop past row 87 into row 88). Rescaling by
// ((W-1)/W, (H-1)/H) restores exact texel alignment.
constexpr float kHudStFix = 255.0f / 256.0f;

bool PatchUnitStQuad(u32 st_ptr, float s_fix, float t_fix, u32 saved[4]) {
    if (st_ptr == 0u) return false;
    ps2host::Memory& mem = ps2host::GuestMemory();
    for (int i = 0; i < 4; ++i) {
        saved[i] = u32(mem.Read(st_ptr + u32(i * 4), 4));
        const float f = BitsToFloat(saved[i]);
        if (!(f >= 0.0f && f <= 1.01f)) return false;
    }
    for (int i = 0; i < 4; ++i) {
        const float scale = (i & 1) ? t_fix : s_fix;
        mem.Write(st_ptr + u32(i * 4), FloatToBits(BitsToFloat(saved[i]) * scale), 4);
    }
    return true;
}

void RestoreStQuad(u32 st_ptr, const u32 saved[4]) {
    ps2host::Memory& mem = ps2host::GuestMemory();
    for (int i = 0; i < 4; ++i) mem.Write(st_ptr + u32(i * 4), saved[i], 4);
}

void FixHudSpriteStPacket(u32 packet_addr) {
    ps2host::Memory& mem = ps2host::GuestMemory();
    constexpr u32 kOffsets[4] = {0x10u, 0x14u, 0x40u, 0x44u};
    for (u32 off : kOffsets) {
        const float v = BitsToFloat(u32(mem.Read(packet_addr + off, 4)));
        if (v >= 0.0f && v <= 1.01f) {
            mem.Write(packet_addr + off, FloatToBits(v * kHudStFix), 4);
        }
    }
}

struct ScopedDraw {
    DrawScope prev;
    explicit ScopedDraw(const DrawScope& next) : prev(g_scope) { g_scope = next; }
    ~ScopedDraw() { g_scope = prev; }
};

// ------------------------------------------------------------------ GIF packet rewriter

struct VertexRef {
    u32* word_x;        // Pointer to 32-bit word containing X in bits [0..15]
    u32* word_y;        // Pointer to 32-bit word containing Y (bits [0..15] if separate, [16..31] if packed)
    bool y_in_high16;
    int x_gs;
    int y_gs;
};

void WriteVertexX(const VertexRef& v, int new_x) {
    const u32 clamped = u32(std::clamp(new_x, 0, 0xFFFF));
    *v.word_x = (*v.word_x & 0xFFFF0000u) | clamped;
}

void WriteVertexY(const VertexRef& v, int new_y) {
    const u32 clamped = u32(std::clamp(new_y, 0, 0xFFFF));
    if (v.y_in_high16) {
        *v.word_y = (*v.word_y & 0x0000FFFFu) | (clamped << 16);
    } else {
        *v.word_y = (*v.word_y & 0xFFFF0000u) | clamped;
    }
}

void TransformPrimitiveBatch(const std::vector<VertexRef>& verts,
                             const AspectScale& scale,
                             const DrawScope& scope,
                             int ofx_gs,
                             int ofy_gs,
                             bool is_textured) {
    if (verts.empty() || !scale.active) return;

    // Skip offscreen render targets (e.g., 256x256 shadow textures use XYOFFSET 1920,1920).
    if (ofx_gs == (1920 << 4) && ofy_gs == (1920 << 4)) return;

    // Fullscreen 4-quadrant menu backdrop vignette stretches edge-to-edge on all ratios.
    if (scope.menu_span && scope.menu_span->kind == MenuSpanKind::kStretch) {
        return;
    }

    if (scope.mode == DrawMode::kLockReticle3D) {
        // 3D-projected target lock reticles, < > arrows, leader lines, and LOCK text:
        // scale around the target's exact 3D-projected GS pivot so every piece stays
        // locked onto the 3D enemy with exact 4:3 proportions at any aspect ratio.
        if (scope.has_pivot) {
            const float cx = float(scope.pivot_x_gs);
            const float cy = float(scope.pivot_y_gs);
            for (const auto& v : verts) {
                if (scale.sx != 1.0f) {
                    WriteVertexX(v, int(std::lround(cx + (float(v.x_gs) - cx) * scale.sx)));
                }
                if (scale.sy != 1.0f) {
                    WriteVertexY(v, int(std::lround(cy + (float(v.y_gs) - cy) * scale.sy)));
                }
            }
            return;
        }
        for (std::size_t i = 0; i + 1 < verts.size(); i += 2) {
            const float cx = 0.5f * float(verts[i].x_gs + verts[i + 1].x_gs);
            const float cy = 0.5f * float(verts[i].y_gs + verts[i + 1].y_gs);
            if (scale.sx != 1.0f) {
                WriteVertexX(verts[i], int(std::lround(cx + (float(verts[i].x_gs) - cx) * scale.sx)));
                WriteVertexX(verts[i + 1], int(std::lround(cx + (float(verts[i + 1].x_gs) - cx) * scale.sx)));
            }
            if (scale.sy != 1.0f) {
                WriteVertexY(verts[i], int(std::lround(cy + (float(verts[i].y_gs) - cy) * scale.sy)));
                WriteVertexY(verts[i + 1], int(std::lround(cy + (float(verts[i + 1].y_gs) - cy) * scale.sy)));
            }
        }
        return;
    }

    int min_x = verts[0].x_gs, max_x = verts[0].x_gs;
    int min_y = verts[0].y_gs, max_y = verts[0].y_gs;
    for (const auto& v : verts) {
        min_x = std::min(min_x, v.x_gs);
        max_x = std::max(max_x, v.x_gs);
        min_y = std::min(min_y, v.y_gs);
        max_y = std::max(max_y, v.y_gs);
    }

    // Screen-space extents (in pixels, relative to current XYOFFSET).
    const float sx0 = float(min_x - ofx_gs) / 16.0f;
    const float sx1 = float(max_x - ofx_gs) / 16.0f;
    const float sy0 = float(min_y - ofy_gs) / 16.0f;
    const float sy1 = float(max_y - ofy_gs) / 16.0f;

    // Extended 3-slice / 5-slice menu header & footer bars: caps keep 1:1
    // proportions anchored to left/right edges while the center bar and top/bottom
    // border lines bridge seamlessly across the entire widescreen canvas.
    if (scope.menu_span && scope.menu_span->kind == MenuSpanKind::kExtendBar &&
        g_menu_frame_vif.menu_extended && scale.sx < 1.0f) {
        const int mid0 = scope.menu_span->mid_x0_gs;
        const int mid1 = scope.menu_span->mid_x1_gs;
        const int mid_c = (mid0 + mid1) / 2;
        if (max_x <= mid0 + 16) {
            for (const auto& v : verts) {
                WriteVertexX(v, ps2host::hud::PlaceGs(v.x_gs, kCenterXGs, scope.half_x_gs, scale.sx, Anchor::kLeft));
            }
        } else if (min_x >= mid1 - 16) {
            for (const auto& v : verts) {
                WriteVertexX(v, ps2host::hud::PlaceGs(v.x_gs, kCenterXGs, scope.half_x_gs, scale.sx, Anchor::kRight));
            }
        } else {
            for (const auto& v : verts) {
                const Anchor va = (v.x_gs <= mid_c) ? Anchor::kLeft : Anchor::kRight;
                WriteVertexX(v, ps2host::hud::PlaceGs(v.x_gs, kCenterXGs, scope.half_x_gs, scale.sx, va));
            }
        }
        return;
    }

    // Detect untextured full-screen clears/fades/flashes, plus the Pause screen's
    // full-screen textured copy of the frozen widescreen framebuffer, so they
    // always stretch across the entire widescreen framebuffer. Textured splash/logo
    // art (Agetec, FromSoftware, title art) stays aspect-corrected.
    const bool full_width = (sx0 <= 2.0f && sx1 >= 638.0f && (sx1 - sx0) >= 630.0f);
    const bool full_height = (sy0 <= 2.0f && sy1 >= 220.0f && (sy1 - sy0) >= 216.0f);
    const bool is_fullscreen_clear =
        full_width && full_height && (!is_textured || scope.id.context == kCtxPause);

    Anchor anchor = Anchor::kStretch;
    if (!is_fullscreen_clear) {
        if (scope.is_path2_menu) {
            anchor = Anchor::kCentre;
            if (g_menu_frame_vif.menu_extended && scale.sx < 1.0f) {
                auto anchor_for_box = [&](float bx0, float bx1, float by0, float by1) -> Anchor {
                    const float cx_px = 0.5f * (bx0 + bx1);
                    const float cy_px = 0.5f * (by0 + by1);
                    if (by1 <= 24.0f) {
                        // Top header bar: left title badge vs right button prompts.
                        return (cx_px < 280.0f) ? Anchor::kLeft : Anchor::kRight;
                    }
                    if (g_menu_frame_vif.has_full_footer && by0 >= g_menu_frame_vif.full_footer_y0) {
                        // Description text inside extended full-width footer bar.
                        return Anchor::kLeft;
                    }
                    if (g_menu_frame_vif.InsideModal(cx_px, cy_px)) {
                        return Anchor::kCentre;
                    }
                    const float body_y1_max =
                        g_menu_frame_vif.has_full_footer ? g_menu_frame_vif.full_footer_y0 : 204.0f;
                    if (g_menu_frame_vif.has_ac_3d && by0 >= 22.0f && by1 <= body_y1_max) {
                        // Split-column Garage / Assembly / Color / Performance hangar screens.
                        // Edit Color's RGB panel and 5th swatch end at x=316 and its swatch 5
                        // selection glow spans 300..320, so the left test runs first up to 320.
                        if (bx1 <= 320.0f) return Anchor::kLeft;
                        if (bx0 >= 300.0f) return Anchor::kRight;
                        return Anchor::kCentre;
                    }
                    return Anchor::kCentre;
                };
                if (scope.menu_span) {
                    switch (scope.menu_span->kind) {
                        case MenuSpanKind::kAnchorLeft: anchor = Anchor::kLeft; break;
                        case MenuSpanKind::kAnchorRight: anchor = Anchor::kRight; break;
                        case MenuSpanKind::kBodyBox:
                            anchor = g_menu_frame_vif.has_ac_3d ? scope.menu_span->body_anchor : Anchor::kCentre;
                            break;
                        case MenuSpanKind::kTextSpan:
                            anchor = anchor_for_box(scope.menu_span->text_x0, scope.menu_span->text_x1, sy0, sy1);
                            break;
                        default: anchor = Anchor::kCentre; break;
                    }
                } else {
                    anchor = anchor_for_box(sx0, sx1, sy0, sy1);
                }
            }
        } else {
            ElementId id = scope.id;
            if (id.cell[0] == '?') {
                ps2host::hud::CellOf(0.5f * (sx0 + sx1), 0.5f * (sy0 + sy1), id.cell);
            }
            ps2host::hud::Seen(id);
            anchor = ps2host::hud::AnchorOf(id);
        }
    }

    if (scale.sx != 1.0f && anchor != Anchor::kStretch) {
        for (const auto& v : verts) {
            const int nx = ps2host::hud::PlaceGs(v.x_gs, kCenterXGs, scope.half_x_gs, scale.sx, anchor);
            WriteVertexX(v, nx);
        }
    }

    if (scale.sy != 1.0f && !is_fullscreen_clear) {
        // Primitives placed completely outside [0, 224) in 4:3 (such as AC2:AA's
        // 8th 32-line strip at y=224..256 in 640x512 title/splash blits, which
        // holds off-screen build-date padding) would be pulled on-screen by
        // Vert+ scaling; leave them off-screen beyond y=224.
        if ((scope.id.context == kCtxTitle || scope.id.context == kCtxSplash) &&
            (sy0 >= 223.5f || sy1 <= 0.5f)) {
            for (const auto& v : verts) WriteVertexY(v, ofy_gs + 240 * 16);
            return;
        }
        // For aspect ratios narrower than 4:3 (Vert+), anchor top/bottom HUD
        // elements to top/bottom when CORNERS layout is enabled, else center.
        Anchor y_anchor = Anchor::kCentre;
        if (HudCornersEnabled() && scope.id.context == kCtxHud) {
            if (scope.id.cell[0] == 'T') y_anchor = Anchor::kLeft;       // top edge (center - half)
            else if (scope.id.cell[0] == 'B') y_anchor = Anchor::kRight; // bottom edge (center + half)
        }
        for (const auto& v : verts) {
            const int ny = ps2host::hud::PlaceGs(v.y_gs, kCenterYGs, kHalfYGs, scale.sy, y_anchor);
            WriteVertexY(v, ny);
        }
    }
}

u64 TransformScissorReg(u64 val, const AspectScale& scale, Anchor anchor) {
    if (!scale.active || anchor == Anchor::kStretch) return val;
    const int scax0 = int(val & 0x7FFu);
    const int scax1 = int((val >> 16) & 0x7FFu);
    const int scay0 = int((val >> 32) & 0x7FFu);
    const int scay1 = int((val >> 48) & 0x7FFu);

    int nx0 = scax0, nx1 = scax1, ny0 = scay0, ny1 = scay1;
    // Leave full-width scissor (0..639+) untouched so fullscreen draws aren't clipped.
    if (scale.sx != 1.0f && !(scax0 <= 1 && scax1 >= 639)) {
        nx0 = std::clamp(int(std::floor(ps2host::hud::Place(float(scax0), 320.0f, 320.0f, scale.sx, anchor))), 0, 2047);
        nx1 = std::clamp(int(std::ceil(ps2host::hud::Place(float(scax1 + 1), 320.0f, 320.0f, scale.sx, anchor))) - 1,
                         nx0, 2047);
    }
    if (scale.sy != 1.0f && !(scay0 <= 1 && scay1 >= 223)) {
        ny0 = std::clamp(int(std::floor(ps2host::hud::Place(float(scay0), 112.0f, 112.0f, scale.sy, Anchor::kCentre))), 0, 2047);
        ny1 = std::clamp(int(std::ceil(ps2host::hud::Place(float(scay1 + 1), 112.0f, 112.0f, scale.sy, Anchor::kCentre))) - 1,
                         ny0, 2047);
    }
    return u64(nx0 & 0x7FF) | (u64(nx1 & 0x7FF) << 16) | (u64(ny0 & 0x7FF) << 32) | (u64(ny1 & 0x7FF) << 48);
}

// Single-pass GIF stream rewriter: fuses aspect-ratio coordinate/scissor
// rewriting with HUD CLAMP_1 fix (REPEAT -> CLAMP) and menu header glyph UV
// bleed fix (F_00272C38) into one walk over the packet.
void RewriteGifStream(u32* words, u32 word_count, const AspectScale& scale, const DrawScope& scope,
                      bool rewrite_aspect = true, bool fix_hud_clamp = false, bool fix_menu_header_uv = false,
                      bool patch_dyn_font_tex0 = false, bool observe_tex0 = false) {
    const bool do_aspect = rewrite_aspect && scale.active;
    if ((!do_aspect && !fix_hud_clamp && !fix_menu_header_uv && !patch_dyn_font_tex0) || word_count < 4) return;
    const u32 qwords = word_count / 4;
    u32 qi = 0;
    int ofx_gs = kOfxMainGs;
    int ofy_gs = kOfyMainGs;
    bool cur_textured = false;

    static thread_local std::vector<VertexRef> batch;
    batch.clear();

    auto flush = [&] {
        if (do_aspect && !batch.empty()) {
            TransformPrimitiveBatch(batch, scale, scope, ofx_gs, ofy_gs, cur_textured);
            batch.clear();
        }
    };

    while (qi < qwords) {
        u32* tag_w = words + qi * 4;
        const u64 tag_lo = u64(tag_w[0]) | (u64(tag_w[1]) << 32);
        const u64 tag_hi = u64(tag_w[2]) | (u64(tag_w[3]) << 32);
        ++qi;

        const u32 nloop = u32(tag_lo & 0x7FFFu);
        const bool pre = ((tag_lo >> 46) & 1u) != 0;
        const u32 prim = u32((tag_lo >> 47) & 0x7FFu);
        const u32 flg = u32((tag_lo >> 58) & 3u);
        u32 nreg = u32((tag_lo >> 60) & 0xFu);
        if (nreg == 0) nreg = 16;

        if (do_aspect && pre) {
            flush();
            cur_textured = (prim & 0x10u) != 0;
        }

        if (nloop == 0) continue;

        if (flg == 2 || flg == 3) {
            // IMAGE transfer: raw pixel/CLUT data, skip untouched.
            flush();
            qi += nloop;
            continue;
        }

        if (flg == 0) {
            // PACKED format: nloop * nreg quadwords.
            if (qi + nloop * nreg > qwords) break;
            if (fix_menu_header_uv && nreg == 3 && (tag_hi & 0xFFFu) == 0x513u && (nloop & 1u) == 0u) {
                // F_00272C38 sets u1 = u0 + glyph_width + 1, bleeding 1 texel
                // into the neighboring glyph in the menu font atlas.
                for (u32 l = 0; l < nloop; l += 2) {
                    u32* uv0 = words + (qi + l * 3u) * 4u;
                    u32* uv1 = words + (qi + (l + 1u) * 3u) * 4u;
                    const u32 u0 = uv0[0] & 0x3FFFu;
                    const u32 u1 = uv1[0] & 0x3FFFu;
                    if (u1 > u0 + 16u) {
                        uv1[0] = (uv1[0] & ~0x3FFFu) | (u1 - 16u);
                    }
                }
            }
            if (!do_aspect && !fix_hud_clamp && !patch_dyn_font_tex0 && !observe_tex0) {
                qi += nloop * nreg;
                continue;
            }
            for (u32 l = 0; l < nloop; ++l) {
                for (u32 r = 0; r < nreg; ++r) {
                    u32* qw = words + qi * 4;
                    ++qi;
                    const u32 reg = u32((tag_hi >> (4 * r)) & 0xFu);
                    if (do_aspect && (reg == 0x4u || reg == 0x5u || reg == 0xCu || reg == 0xDu)) {
                        // PACKED XYZF2 / XYZ2 / XYZF3 / XYZ3: X in w[0][15:0], Y in w[1][15:0].
                        batch.push_back(VertexRef{&qw[0], &qw[1], false, int(qw[0] & 0xFFFFu), int(qw[1] & 0xFFFFu)});
                    } else if (reg == 0xEu) {
                        // A+D: 64-bit data in w[0..1], register address in w[2][7:0].
                        const u32 addr = qw[2] & 0xFFu;
                        if (addr == 0x06u) {
                            const u64 val = u64(qw[0]) | (u64(qw[1]) << 32);
                            if (patch_dyn_font_tex0 && val == ac2::kMenuDynFontTex0Orig) {
                                qw[0] = u32(ac2::kMenuDynFontTex0Patched & 0xFFFFFFFFull);
                                qw[1] = u32(ac2::kMenuDynFontTex0Patched >> 32);
                            } else if (observe_tex0) {
                                ac2::HdFontsObserveHudTex0(val);
                            }
                        } else if (fix_hud_clamp && addr == 0x08u && qw[0] == 0u && qw[1] == 0u) {
                            // CLAMP_1 = 0 (REPEAT) -> 5 (CLAMP both S and T).
                            qw[0] = 5u;
                        } else if (do_aspect) {
                            if (addr == 0x04u || addr == 0x05u || addr == 0x0Cu || addr == 0x0Du) {
                                batch.push_back(VertexRef{&qw[0], &qw[0], true,
                                                          int(qw[0] & 0xFFFFu), int((qw[0] >> 16) & 0xFFFFu)});
                            } else if (addr == 0x18u || addr == 0x19u) {
                                flush();
                                ofx_gs = int(qw[0] & 0xFFFFu);
                                ofy_gs = int(qw[1] & 0xFFFFu);
                            } else if (addr == 0x40u || addr == 0x41u) {
                                flush();
                                const u64 val = u64(qw[0]) | (u64(qw[1]) << 32);
                                Anchor a = scope.id.known() ? ps2host::hud::AnchorOf(scope.id) : Anchor::kCentre;
                                if (scope.is_path2_menu) {
                                    a = Anchor::kCentre;
                                    if (g_menu_frame_vif.menu_extended && g_menu_frame_vif.has_ac_3d && scale.sx < 1.0f) {
                                        const int scax0 = int(val & 0x7FFu);
                                        const int scax1 = int((val >> 16) & 0x7FFu);
                                        if (scax1 <= 320) a = Anchor::kLeft;
                                        else if (scax0 >= 312) a = Anchor::kRight;
                                    }
                                }
                                const u64 nv = TransformScissorReg(val, scale, a);
                                qw[0] = u32(nv & 0xFFFFFFFFu);
                                qw[1] = u32(nv >> 32);
                            } else if (addr == 0x00u) {
                                flush();
                                cur_textured = (qw[0] & 0x10u) != 0;
                            } else if (addr == 0x06u || addr == 0x07u) {
                                // TEX0 change starts a new primitive group.
                                flush();
                            }
                        }
                    }
                }
            }
            flush();
        } else if (flg == 1) {
            // REGLIST format: nloop * nreg 64-bit entries, packed 2 per quadword.
            const u32 total_entries = nloop * nreg;
            const u32 data_qwords = (total_entries + 1) / 2;
            if (qi + data_qwords > qwords) break;
            u32* base = words + qi * 4;
            qi += data_qwords;
            if (!do_aspect) continue;
            for (u32 idx = 0; idx < total_entries; ++idx) {
                const u32 reg = u32((tag_hi >> (4 * (idx % nreg))) & 0xFu);
                if (reg == 0x4u || reg == 0x5u || reg == 0xCu || reg == 0xDu) {
                    u32* dw = base + idx * 2;
                    batch.push_back(VertexRef{&dw[0], &dw[0], true,
                                              int(dw[0] & 0xFFFFu), int((dw[0] >> 16) & 0xFFFFu)});
                } else if (reg == 0x0u) {
                    flush();
                }
            }
            flush();
        }
    }
    flush();
}

// ------------------------------------------------------------------ 3D overrides

void ViewScreenMatrixOverride(lifted::Context& c) {
    const u32 dst = u32(c.r[4]);
    const float cz = BitsToFloat(c.f[12]);
    const float ax = BitsToFloat(c.f[13]);
    const float ay = BitsToFloat(c.f[14]);
    const float cx = BitsToFloat(c.f[15]);
    const float cy = BitsToFloat(c.f[16]);

    // Never widen offscreen projected shadow (0x002FC000, ay = -1.0f) or
    // 64x64 offscreen render target (0x01C1B4B0, ay = 1.0f) matrices.
    if (dst == kShadowProjMatrix || dst == kEnvProjMatrix) {
        F_002C4D80(c);
        return;
    }

    const AspectScale s = CurrentAspectScale();
    if (dst == kMainProjMatrix) {
        g_proj_base_m00 = cz * ax;
        g_proj_base_m11 = cz * ay;
        g_proj_valid = true;
        g_proj_applied_sx = s.sx;
        g_proj_applied_sy = s.sy;
    }

    if (s.active) {
        c.f[13] = FloatToBits(ax * s.sx);
        c.f[14] = FloatToBits(ay * s.sy);
        if (g_submenu_3d_depth > 0) {
            // F_00283138 renders 3D AC previews with XYOFFSET=(1536, 1984), placing
            // cx=2048 at screen x=512 (192 px right of 320) and cy=2048 at y=64.
            // Keep it aligned with centered 2D menu panels.
            const float screen_x = cx - 1536.0f;
            const float screen_y = cy - 1984.0f;
            c.f[15] = FloatToBits(1536.0f + 320.0f + (screen_x - 320.0f) * s.sx);
            c.f[16] = FloatToBits(1984.0f + 112.0f + (screen_y - 112.0f) * s.sy);
        } else if (dst != kMainProjMatrix) {
            if (std::fabs(cx - 2048.0f) > 0.5f) {
                c.f[15] = FloatToBits(2048.0f + (cx - 2048.0f) * s.sx);
            }
            if (std::fabs(cy - 2048.0f) > 0.5f) {
                c.f[16] = FloatToBits(2048.0f + (cy - 2048.0f) * s.sy);
            }
        }
    }
    F_002C4D80(c);
}

void MenuViewScreenMatrixOverride(lifted::Context& c) {
    // F_001C73C0: Garage, Shop, AC Assembly, World Map, Briefing, Paint, and
    // VS Setup 3D projection matrix builder (writes 0x0045FFB0).
    const u32 dst = u32(c.r[4]);
    const float cz = BitsToFloat(c.f[12]);
    const float ax = BitsToFloat(c.f[13]);
    const float ay = BitsToFloat(c.f[14]);
    const float cx = BitsToFloat(c.f[15]);
    const float cy = BitsToFloat(c.f[16]);

    const u32 ra = u32(c.r[31]);
    // F_001DCA18 (Assembly) and F_001F2F70/F_001F36D0 (left sidecar previews)
    // render in fixed left-column boxes alongside the 3D AC. F_00253958 (Shop
    // Buy / Sell / Depository) renders a standalone 3D part preview whose box
    // (x=286..560) and stats straddle screen center and slide across center on
    // SPEC view, so keep F_00253958 and its panels centered together.
    const bool is_left_preview =
        (ra >= 0x001DCA18u && ra < 0x001DCD48u) ||
        (ra >= 0x001F2F70u && ra < 0x001F322Cu) ||
        (ra >= 0x001F36D0u && ra < 0x001F3938u);
    const bool is_shop_preview = (ra >= 0x00253958u && ra < 0x00253C3Cu);
    if (is_left_preview) {
        g_menu_frame_ee.has_ac_3d = true;
    }
    const bool edge_anchor = !is_shop_preview;

    const AspectScale s = CurrentAspectScale();
    if (dst == kMenuProjMatrix) {
        g_menu_proj_base_m00 = cz * ax;
        g_menu_proj_base_m11 = cz * ay;
        g_menu_proj_base_cx = cx;
        g_menu_proj_base_cy = cy;
        g_menu_proj_edge_anchor = edge_anchor;
        g_menu_proj_valid = true;
        g_menu_proj_applied_sx = s.sx;
        g_menu_proj_applied_sy = s.sy;
        g_last_menu_extended = MenuExtendedEnabled();
    }

    if (s.active) {
        c.f[13] = FloatToBits(ax * s.sx);
        c.f[14] = FloatToBits(ay * s.sy);
        // Scale off-center 3D viewport centers (part preview box, right-side AC)
        // to stay aligned with either extended or centered 2D menu frames.
        if (std::fabs(cx - 2048.0f) > 0.5f) {
            c.f[15] = FloatToBits(PlaceMenuProjX(cx, s.sx, edge_anchor));
        }
        if (std::fabs(cy - 2048.0f) > 0.5f) {
            c.f[16] = FloatToBits(2048.0f + (cy - 2048.0f) * s.sy);
        }
    }
    F_001C73C0(c);
}

void OpCameraFovOverride(lifted::Context& c) {
    const u32 slot = u32(c.r[4]);
    const float fov = BitsToFloat(u32(ps2host::GuestMemory().Read(slot + 0x8u, 4)));
    F_001BE1B8(c);
    g_proj_base_m00 = fov;
    g_proj_base_m11 = fov * 0.5f;
    g_proj_valid = true;
    const AspectScale s = CurrentAspectScale();
    g_proj_applied_sx = 1.0f;
    g_proj_applied_sy = 1.0f;
    ApplyLiveMainProjection(s);
}

#ifndef DEIMOS_ENABLE_AC2_HOOKS
void VsyncSwapAltWidescreenOverride(lifted::Context& c) {
    WidescreenOnFrame();
    F_0010AD90(c);
}
#endif

// ------------------------------------------------------------------ HUD / UI overrides

template <std::size_t I>
void HudSlotOverride(lifted::Context& c) {
    const HudSlotMeta& m = kHudSlots[I];
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = g_vs_split_depth > 0 ? kCtxHudVs : kCtxHud;
    next.id.object = m.addr;
    next.id.cell[0] = m.cell[0];
    next.id.cell[1] = m.cell[1];
    next.id.cell[2] = 0;
    next.half_x_gs = g_vs_split_depth > 0 ? kHalfXSplitGs : kHalfXFullGs;

    if (CurrentAspectScale().active) {
        ps2host::hud::Seen(next.id);
        if (ps2host::hud::Hidden(next.id)) return;
    }

    ScopedDraw guard(next);
    m.orig(c);
}

template <std::size_t I>
void VsSlotOverride(lifted::Context& c) {
    const VsSlotMeta& m = kVsSlots[I];
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = kCtxHudVs;
    next.id.object = m.addr;
    next.id.cell[0] = m.cell[0];
    next.id.cell[1] = m.cell[1];
    next.id.cell[2] = 0;
    next.half_x_gs = g_vs_split_depth > 0 ? kHalfXSplitGs : kHalfXFullGs;

    if (CurrentAspectScale().active) {
        ps2host::hud::Seen(next.id);
        if (ps2host::hud::Hidden(next.id)) return;
    }

    ScopedDraw guard(next);
    m.orig(c);
}

void RadarBlipsOverride(lifted::Context& c) {
    // Group radar blips & mission boundary lines with Radar (HUD[0]) so they
    // always move together when anchored to the top-right corner or edited.
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = g_vs_split_depth > 0 ? kCtxHudVs : kCtxHud;
    next.id.object = g_vs_split_depth > 0 ? 0x001211B8u : 0x001173F8u;
    next.id.cell[0] = 'T';
    next.id.cell[1] = 'R';
    next.id.cell[2] = 0;
    next.half_x_gs = g_vs_split_depth > 0 ? kHalfXSplitGs : kHalfXFullGs;

    if (CurrentAspectScale().active && ps2host::hud::Hidden(next.id)) return;

    ScopedDraw guard(next);
    F_001202B0(c);
}

void HudVsOverride(lifted::Context& c) {
    ++g_vs_split_depth;
    F_001167F8(c);
    --g_vs_split_depth;
}

void HudVsSharedOverride(lifted::Context& c) {
    F_00116998(c);
}

void HudReplayOverride(lifted::Context& c) {
    F_00116A08(c);
}

void Project3DOverride(lifted::Context& c) {
    const u32 ra = u32(c.r[31]);
    const u32 pos_ptr = u32(c.r[4]);
    const u32 out_ptr = u32(c.r[5]);
    F_00125D60(c);
    HighFpsOnLockReticleProject(ra, pos_ptr, out_ptr);
    if (g_scope.mode == DrawMode::kLockReticle3D && out_ptr != 0u) {
        ps2host::Memory& mem = ps2host::GuestMemory();
        const int x_gs = int(u32(mem.Read(out_ptr + 0x0u, 4)) & 0xFFFFFFF0u);
        const int y_gs = int(u32(mem.Read(out_ptr + 0x4u, 4)) & 0xFFFFFFF0u);
        if (x_gs >= 0 && x_gs <= 0xFFFF && y_gs >= 0 && y_gs <= 0xFFFF) {
            g_scope.has_pivot = true;
            g_scope.pivot_x_gs = x_gs;
            g_scope.pivot_y_gs = y_gs;
        }
    }
}

void LockReticleMain0Override(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kLockReticle3D;
    ScopedDraw guard(next);
    if (HighFpsOnLockReticleFunc(c, F_00163618)) return;
    F_00163618(c);
}

void LockReticleMain1Override(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kLockReticle3D;
    ScopedDraw guard(next);
    if (HighFpsOnLockReticleFunc(c, F_00164098)) return;
    F_00164098(c);
}

void LockReticleMain2Override(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kLockReticle3D;
    ScopedDraw guard(next);
    if (HighFpsOnLockReticleFunc(c, F_00163298)) return;
    F_00163298(c);
}

void LockReticleSubOverride(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kLockReticle3D;
    ScopedDraw guard(next);
    F_00164AC8(c);
}

void LockReticleSendOverride(lifted::Context& c) {
    if (g_scope.mode == DrawMode::kLockReticle3D) {
        F_00165128(c);
        return;
    }
    DrawScope next;
    next.mode = DrawMode::kLockReticle3D;
    ScopedDraw guard(next);
    F_00165128(c);
}

void TitleLoopOverride(lifted::Context& c) {
    // Wraps the entire title screen (background art, ARMORED CORE 2: AA logo,
    // PUSH START BUTTON prompt, copyright, and main menu wheel). Fullscreen
    // untextured fades are automatically stretched edge-to-edge.
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = kCtxTitle;
    next.id.object = kAddrTitleLoop;
    next.id.cell[0] = 'M';
    next.id.cell[1] = 'C';
    next.id.cell[2] = 0;
    ScopedDraw guard(next);
    F_001A9AE8(c);
}

void TitleMenuOverride(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = kCtxTitle;
    next.id.object = kAddrTitleMenu;
    next.id.cell[0] = 'B';
    next.id.cell[1] = 'C';
    next.id.cell[2] = 0;
    ScopedDraw guard(next);
    F_001A9090(c);
}

void SubMenu3DDrawOverride(lifted::Context& c) {
    ++g_submenu_3d_depth;
    F_00283138(c);
    --g_submenu_3d_depth;
}

void SubMenu3DSubmitOverride(lifted::Context& c) {
    // 3D AC geometry from F_00283138 is already aspect-corrected by
    // ViewScreenMatrixOverride; bypass 2D rewriting when F_00283A60 submits
    // via F_00289638.
    DrawScope next;
    next.mode = DrawMode::kNone;
    ScopedDraw guard(next);
    ++g_submenu_3d_depth;
    F_00283A60(c);
    --g_submenu_3d_depth;
}

void SubMenuGifSendOverride(lifted::Context& c) {
    // F_00289638 submits 2D UI sprites for Emblem Editor, Save/Load, Pilot
    // Report, and Arena/Mission Report via F_0010AF30.
    if (g_submenu_3d_depth > 0 || g_scope.mode != DrawMode::kNone) {
        F_00289638(c);
        return;
    }
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = kCtxMenu;
    next.id.object = u32(c.r[31]);
    next.id.cell[0] = '?';
    next.id.cell[1] = '?';
    next.id.cell[2] = 0;
    ScopedDraw guard(next);
    F_00289638(c);
}

void SplashBlitOverride(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = kCtxSplash;
    next.id.object = kAddrSplashBlit;
    next.id.cell[0] = 'M';
    next.id.cell[1] = 'C';
    next.id.cell[2] = 0;
    ScopedDraw guard(next);
    ++g_st255_d5a8_depth;
    F_001A73D0(c);
    --g_st255_d5a8_depth;
}

void UiSpriteECE0Override(lifted::Context& c) {
    ++g_st255_d5a8_depth;
    F_001A72D0(c);
    --g_st255_d5a8_depth;
}

void UiSpriteD5A8Override(lifted::Context& c) {
    if (g_st255_d5a8_depth <= 0) {
        F_0010DB00(c);
        return;
    }
    const u32 st_ptr = u32(c.r[7]);
    u32 saved[4] = {};
    const bool patched = PatchUnitStQuad(st_ptr, kHudStFix, kHudStFix, saved);
    if (patched) ++g_hud_clamp_depth;
    F_0010DB00(c);
    if (patched) {
        --g_hud_clamp_depth;
        RestoreStQuad(st_ptr, saved);
    }
}

void UiSpriteA0008Override(lifted::Context& c) {
    // F_001A0BF0 submits textured 256x256 HUD message-box header sprites with
    // pre-divided /255.0f ST floats and CLAMP_1 = 0 (REPEAT). Only adjust
    // textured 256x256 calls (PRIM.TME = bit 19 of GIFtag high word t0).
    const bool textured = (u32(c.r[8]) & 0x00080000u) != 0u;
    const u32 st_ptr = u32(c.r[7]);
    if (g_st255_msgbox_depth <= 0 || !textured || !IsTex256x256(c.r[6])) {
        F_001B0488(c);
        return;
    }
    u32 saved[4] = {};
    const bool patched = PatchUnitStQuad(st_ptr, kHudStFix, kHudStFix, saved);
    if (patched) ++g_hud_clamp_depth;
    F_001B0488(c);
    if (patched) {
        --g_hud_clamp_depth;
        RestoreStQuad(st_ptr, saved);
    }
}

void FmvPlayOverride(lifted::Context& c) {
    // IPU MPEG FMVs (emulated) and native MPEG-2 video both present 4:3
    // 640x448 frames; pillarbox cleanly at native 4:3 while playing and
    // restore the player's chosen aspect ratio immediately afterward.
    const std::string saved = ps2host::Setting("aspect", "4:3");
    const bool pillarbox = saved != "4:3";
    if (pillarbox) ps2host::RunWindowAspect("4:3");
    F_002A3A40(c);
    ps2host::OnFmvPlaybackEnd();
    if (pillarbox && ps2host::Setting("aspect", "4:3") == "4:3") {
        ps2host::RunWindowAspect(saved);
    }
}

void MsgTextDrawOverride(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = kCtxMsg;
    next.id.object = kAddrMsgBoxDraw;
    next.id.cell[0] = 'B';
    next.id.cell[1] = 'C';
    next.id.cell[2] = 0;
    if (CurrentAspectScale().active) {
        ps2host::hud::Seen(next.id);
        if (ps2host::hud::Hidden(next.id)) return;
    }
    ScopedDraw guard(next);
    ac2::HdFontsEnsureMsgBox();
    F_001A08C0(c);
}

void MsgBoxDrawOverride(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = kCtxMsg;
    next.id.object = kAddrMsgBoxDraw;
    next.id.cell[0] = 'B';
    next.id.cell[1] = 'C';
    next.id.cell[2] = 0;
    if (CurrentAspectScale().active) {
        ps2host::hud::Seen(next.id);
        if (ps2host::hud::Hidden(next.id)) return;
    }
    ScopedDraw guard(next);
    ++g_st255_msgbox_depth;
    F_001A0BF0(c);
    --g_st255_msgbox_depth;
}

void PauseDrawOverride(lifted::Context& c) {
    DrawScope next;
    next.mode = DrawMode::kAnchored2D;
    next.id.context = kCtxPause;
    next.id.object = kAddrPauseDraw;
    next.id.cell[0] = 'M';
    next.id.cell[1] = 'C';
    next.id.cell[2] = 0;
    if (CurrentAspectScale().active) {
        ps2host::hud::Seen(next.id);
        if (ps2host::hud::Hidden(next.id)) return;
    }
    ScopedDraw guard(next);
    F_001045B8(c);
}

void HudSprite44A0Override(lifted::Context& c) {
    const u64 tex0 = c.r[6];
    ac2::HdFontsObserveHudTex0(tex0);
    const u32 st_ptr = u32(c.r[7]);
    float tw = 0.0f, th = 0.0f;
    const bool fix = HudTexDims(tex0, tw, th) && st_ptr != 0u;
    u32 saved[4] = {};
    bool patched = false;
    if (fix) {
        patched = PatchUnitStQuad(st_ptr, (tw - 1.0f) / tw, (th - 1.0f) / th, saved);
        ++g_hud_clamp_depth;
    }
    F_00115A00(c);
    if (fix) --g_hud_clamp_depth;
    if (patched) RestoreStQuad(st_ptr, saved);
}

void HudTexSetupOverride(lifted::Context& c) {
    const u64 tex0 = c.r[4];
    ac2::HdFontsObserveHudTex0(tex0);
    const u32 gp = u32(c.r[28]);
    ps2host::Memory& mem = ps2host::GuestMemory();
    const u32 old_ptr = u32(mem.Read(gp + kGpHudPktPtr, 4));
    F_00115C38(c);
    float tw = 0.0f, th = 0.0f;
    if (HudTexDims(tex0, tw, th) && mem.Read(old_ptr + 0x38u, 8) == 0x08ull && mem.Read(old_ptr + 0x30u, 8) == 0ull) {
        mem.Write(old_ptr + 0x30u, 5ull, 8);
    }
}

void HudGlyph4800Override(lifted::Context& c) {
    const u64 tex0 = c.r[8];
    ac2::HdFontsObserveHudTex0(tex0);
    const u32 gp = u32(c.r[28]);
    const u32 old_ptr = u32(ps2host::GuestMemory().Read(gp + kGpHudPktPtr, 4));
    F_00115D60(c);
    if (IsTex256x256(tex0)) FixHudSpriteStPacket(old_ptr);
}

void HudGlyph4A98Override(lifted::Context& c) {
    const u64 tex0 = c.r[8];
    ac2::HdFontsObserveHudTex0(tex0);
    const u32 gp = u32(c.r[28]);
    const u32 old_ptr = u32(ps2host::GuestMemory().Read(gp + kGpHudPktPtr, 4));
    F_00115FF8(c);
    if (IsTex256x256(tex0)) FixHudSpriteStPacket(old_ptr);
}

void MenuHeaderTextOverride(lifted::Context& c) {
    ++g_menu_header_text_depth;
    F_00272C38(c);
    --g_menu_header_text_depth;
}

void MenuGlyphDecodeFixedOverride(lifted::Context& c) {
    // F_001D15C0 updates NUL-terminated menu text objects (table 0x01CD1D00,
    // including World Map area names at area_entry + 0x1F0) by calling
    // F_001D4658(src, dst, 0x40), which does not stop on NUL and maps trailing
    // non-printable bytes to glyph 0 ('!'). On 4:3 the overrun glyphs past the
    // 32-byte area name land beyond x = 640 and clip off-screen, but widescreen
    // pulls them onto the right side of the canvas ("!! !! !" on Zearm Desert
    // in 16:9, "!! !!" on Neo Isaac in 32:9). Route F_001D15C0 to F_001D46D8
    // (the NUL-terminating twin used by F_001D2640) while keeping 72-byte
    // part-description callers (0x001DD55C..0x001DDAF4, which use embedded NUL
    // bytes as word spaces) on F_001D4658.
    if (u32(c.r[31]) == kAddrMenuTextUpdateRa) {
        F_001D46D8(c);
        return;
    }
    F_001D4658(c);
}

// ------------------------------------------------------------------ GIF DMA interceptors

void RewriteAndCallGifDma(u32 guest_addr, u32 qwc, const DrawScope& scope, void (*orig)(lifted::Context&),
                          lifted::Context& c, bool fix_hud_clamp = false, bool fix_menu_header_uv = false,
                          bool patch_dyn_font_tex0 = false, bool observe_tex0 = false) {
    const AspectScale s = CurrentAspectScale();
    const bool need_aspect = s.active && scope.mode != DrawMode::kNone;
    if ((!need_aspect && !fix_hud_clamp && !fix_menu_header_uv && !patch_dyn_font_tex0 && !observe_tex0) || qwc == 0 || qwc > 4096u) {
        orig(c);
        return;
    }

    const u32 byte_size = qwc * 16u;
    u8* raw = ps2host::GuestMemory().Translate(guest_addr, byte_size);
    if (!raw) {
        orig(c);
        return;
    }

    static thread_local std::vector<u32> saved;
    const u32 word_count = qwc * 4u;
    saved.resize(word_count);
    std::memcpy(saved.data(), raw, byte_size);

    u32* words = reinterpret_cast<u32*>(raw);
    RewriteGifStream(words, word_count, s, scope, need_aspect, fix_hud_clamp, fix_menu_header_uv, patch_dyn_font_tex0, observe_tex0);
    orig(c);

    // Restore original guest memory so cached/reused buffers are never mutated.
    std::memcpy(raw, saved.data(), byte_size);
}

void GifSprSendOverride(lifted::Context& c) {
    // F_0010AF30(a0 = scratchpad addr, a1 = qwc)
    const bool fix_clamp = g_hud_clamp_depth > 0;
    const bool patch_dyn_font = ac2::HdFontsInDynamicText();
    const bool observe_tex0 = ac2::HdFontsNeedsMenuAtlas();
    if (g_scope.mode == DrawMode::kNone && !fix_clamp && !patch_dyn_font && !observe_tex0) {
        F_0010AF30(c);
        return;
    }
    const u32 addr = u32(c.r[4]);
    const u32 qwc = u32(c.r[5]);
    // F_0010AF30 sets bit 31 (SPR) on MADR, so guest address is in scratchpad (0x70000000 | (addr & 0x3FFF)).
    const u32 spr_addr = 0x70000000u | (addr & 0x3FFFu);
    RewriteAndCallGifDma(spr_addr, qwc, g_scope, F_0010AF30, c, fix_clamp, false, patch_dyn_font, observe_tex0);
}

void MenuGifSendOverride(lifted::Context& c) {
    // F_00272730(a0 = qwc): sends from scratchpad buffer *(gp + 0xFFFFB050 + idx*4).
    const AspectScale s = CurrentAspectScale();
    const bool fix_header_uv = g_menu_header_text_depth > 0;
    const bool patch_dyn_font = ac2::HdFontsInDynamicText();
    const bool observe_tex0 = ac2::HdFontsNeedsMenuAtlas();
    if (!s.active && !fix_header_uv && !patch_dyn_font && !observe_tex0) {
        F_00272730(c);
        return;
    }
    const u32 qwc = u32(c.r[4]);
    const u32 gp = u32(c.r[28]);
    ps2host::Memory& mem = ps2host::GuestMemory();
    const u32 idx = u32(mem.Read(gp + kGpMenuBufIdx, 4));
    const u32 buf = u32(mem.Read(gp + kGpMenuBufTable + (idx << 2), 4));
    const u32 spr_addr = 0x70000000u | (buf & 0x3FFFu);

    DrawScope menu_scope;
    menu_scope.mode = DrawMode::kAnchored2D;
    menu_scope.id.context = kCtxMenu;
    menu_scope.id.object = u32(c.r[31]);  // caller function differentiates menu panels in F10 editor
    menu_scope.id.cell[0] = '?';
    menu_scope.id.cell[1] = '?';
    menu_scope.id.cell[2] = 0;

    RewriteAndCallGifDma(spr_addr, qwc, menu_scope, F_00272730, c, false, fix_header_uv, patch_dyn_font, observe_tex0);
}

void MenuGifRegOverride(lifted::Context& c) {
    // F_002724E8(a0 = GS reg addr, a1 = 64-bit value): menu register write.
    const AspectScale s = CurrentAspectScale();
    const u32 reg = u32(c.r[4]);
    if (reg == 0x06u && ac2::HdFontsNeedsMenuAtlas()) {
        ac2::HdFontsObserveHudTex0(c.r[5]);
    }
    if (s.active && (reg == 0x40u || reg == 0x41u)) {
        // SCISSOR_1 / SCISSOR_2 in menus: transform sub-region clip boxes to match centered menu UI.
        c.r[5] = TransformScissorReg(c.r[5], s, Anchor::kCentre);
    }
    F_002724E8(c);
}

void PublishMenuFrameToVif() {
    g_menu_frame_ee.menu_extended = MenuExtendedEnabled();
    ps2host::Vif1Run([snap = g_menu_frame_ee]() mutable {
        g_menu_frame_vif = std::move(snap);
    });
}

void MenuVifKick1Override(lifted::Context& c) {
    PublishMenuFrameToVif();
    F_0020A3F8(c);
}

void MenuVifKick2Override(lifted::Context& c) {
    PublishMenuFrameToVif();
    F_0020A2C0(c);
}

void MenuFrameStartOverride(lifted::Context& c) {
    g_menu_frame_ee.Reset();
    const bool ext = MenuExtendedEnabled();
    g_menu_frame_ee.menu_extended = ext;
    ps2host::Vif1Run([ext] {
        g_menu_frame_vif.Reset();
        g_menu_frame_vif.menu_extended = ext;
    });
    WidescreenOnFrame();
    F_00207200(c);
}

u32 MenuSpriteWritePtr() {
    return u32(ps2host::GuestMemory().Read(kMenuDmaStateAddr + kMenuSpriteWritePtrOff, 4));
}

u32 FindMenuWindowStruct(u32 win_id) {
    ps2host::Memory& mem = ps2host::GuestMemory();
    for (u32 i = 0; i < kMenuWinTableCount; ++i) {
        const u32 ptr = u32(mem.Read(kMenuWinTableAddr + i * 4u, 4));
        if (ptr != 0u && u8(mem.Read(ptr + 0x89u, 1)) != 0u && u32(mem.Read(ptr, 4)) == win_id) {
            return ptr;
        }
    }
    return 0u;
}

void RecordMenuWindowDraw(lifted::Context& c, void (*orig)(lifted::Context&)) {
    const u32 win_id = u32(c.r[4]);
    const u32 s0 = FindMenuWindowStruct(win_id);
    const u32 lo = MenuSpriteWritePtr();
    orig(c);
    const u32 hi = MenuSpriteWritePtr();
    if (s0 == 0u || hi <= lo) return;

    ps2host::Memory& mem = ps2host::GuestMemory();
    // Live animated inner X bounds (+0xA0/+0xB0) split 3-slice kExtendBar caps
    // cleanly on the current frame. Resting target bounds (+0x10..+0x1C) stay
    // invariant while F_001C8BD8/F_001C9E40/F_001CA7E8 expand windows from
    // center on open and stretch them past the screen edges on close; using
    // them for classification keeps closing split footers (e.g. Shop 0..480)
    // from falsely setting has_full_footer and shifting Credits text to kLeft.
    const float cur_mid_x0 = BitsToFloat(u32(mem.Read(s0 + 0xA0u, 4)));
    const float cur_mid_x1 = BitsToFloat(u32(mem.Read(s0 + 0xB0u, 4)));
    const float mid_x0 = BitsToFloat(u32(mem.Read(s0 + 0x10u, 4)));
    // Window Y coordinates in 0x01D1DA00 are in 448-line frame coords; F_001B9228
    // halves them (<< 3 instead of << 4) into 224-line GS field coords.
    const float y0 = BitsToFloat(u32(mem.Read(s0 + 0x14u, 4))) * 0.5f;
    const float mid_x1 = BitsToFloat(u32(mem.Read(s0 + 0x18u, 4)));
    const float y1 = BitsToFloat(u32(mem.Read(s0 + 0x1Cu, 4))) * 0.5f;
    const float left_w = BitsToFloat(u32(mem.Read(s0 + 0x48u, 4)));
    const float right_w = BitsToFloat(u32(mem.Read(s0 + 0x4Cu, 4)));
    const float full_x0 = mid_x0 - left_w;
    const float full_x1 = mid_x1 + right_w;

    MenuPacketSpan sp;
    sp.lo = lo;
    sp.hi = hi;
    sp.mid_x0_gs = kOfxMainGs + int(std::lround(cur_mid_x0 * 16.0f));
    sp.mid_x1_gs = kOfxMainGs + int(std::lround(cur_mid_x1 * 16.0f));

    if (y0 >= 188.0f && full_x0 <= 64.0f && full_x1 >= 576.0f) {
        // Full-width bottom footer / description bar.
        sp.kind = MenuSpanKind::kExtendBar;
        g_menu_frame_ee.has_full_footer = true;
        g_menu_frame_ee.full_footer_y0 = std::min(g_menu_frame_ee.full_footer_y0, y0);
    } else if (y0 >= 188.0f && y1 >= 204.0f) {
        // Split bottom footer (e.g. description + Credits boxes): stay centered
        // together with footer text so side-by-side footer boxes never detach.
        sp.kind = MenuSpanKind::kAnchorCentre;
    } else if (y1 <= 24.0f) {
        // Top header row: left title badge, extending middle bar, or right badge.
        if (full_x0 <= 280.0f && full_x1 >= 320.0f) {
            sp.kind = MenuSpanKind::kExtendBar;
        } else if (full_x1 <= 260.0f) {
            sp.kind = MenuSpanKind::kAnchorLeft;
        } else if (full_x0 >= 320.0f) {
            sp.kind = MenuSpanKind::kAnchorRight;
        } else {
            sp.kind = MenuSpanKind::kAnchorCentre;
        }
    } else if (full_x0 < 280.0f && full_x1 > 360.0f) {
        // Centered modal popup / wide form panel crossing screen center.
        sp.kind = MenuSpanKind::kAnchorCentre;
        g_menu_frame_ee.modal_rects.push_back(MenuRect{full_x0, y0, full_x1, y1});
    } else {
        // Left or right body panel: anchors cleanly outward on 3D AC hangar screens.
        sp.kind = MenuSpanKind::kBodyBox;
        // Edit Color's RGB header/body (40..316) and 5th swatch (264..316) stay left.
        if (full_x1 <= 320.0f) sp.body_anchor = Anchor::kLeft;
        else if (full_x0 >= 300.0f) sp.body_anchor = Anchor::kRight;
        else sp.body_anchor = Anchor::kCentre;
    }
    g_menu_frame_ee.spans.push_back(sp);
}

void MenuWin3SliceOverride(lifted::Context& c) { RecordMenuWindowDraw(c, F_001C9048); }
void MenuWinBorderOverride(lifted::Context& c) { RecordMenuWindowDraw(c, F_001CA100); }
void MenuWinAltOverride(lifted::Context& c) { RecordMenuWindowDraw(c, F_001CAA98); }

void MenuStringDrawOverride(lifted::Context& c) {
    // F_001CEE68 emits one VIF1 packet per glyph via F_001CE1A8. Record the
    // full string's horizontal extent [start_x, end_x] as one span so glyphs
    // belonging to a single label are never split across different anchors.
    const u32 arg_ptr = u32(c.r[4]);
    ps2host::Memory& mem = ps2host::GuestMemory();
    const float start_x = (arg_ptr != 0u) ? BitsToFloat(u32(mem.Read(arg_ptr, 4))) : 0.0f;
    const u32 lo = MenuSpriteWritePtr();
    F_001CEE68(c);
    const u32 hi = MenuSpriteWritePtr();
    if (arg_ptr == 0u || hi <= lo) return;
    const float end_x = BitsToFloat(u32(mem.Read(kMenuTextCursorXAddr, 4)));
    MenuPacketSpan sp;
    sp.lo = lo;
    sp.hi = hi;
    sp.kind = MenuSpanKind::kTextSpan;
    sp.text_x0 = std::min(start_x, end_x);
    sp.text_x1 = std::max(start_x, end_x);
    g_menu_frame_ee.spans.push_back(sp);
}

void MenuVignette1Override(lifted::Context& c) {
    const u32 lo = MenuSpriteWritePtr();
    F_0021A8D0(c);
    const u32 hi = MenuSpriteWritePtr();
    if (hi > lo) g_menu_frame_ee.spans.push_back(MenuPacketSpan{lo, hi, MenuSpanKind::kStretch});
}

void MenuVignette2Override(lifted::Context& c) {
    const u32 lo = MenuSpriteWritePtr();
    F_0021AA98(c);
    const u32 hi = MenuSpriteWritePtr();
    if (hi > lo) g_menu_frame_ee.spans.push_back(MenuPacketSpan{lo, hi, MenuSpanKind::kStretch});
}

void MenuAcDrawOverride(lifted::Context& c) {
    g_menu_frame_ee.has_ac_3d = true;
    F_001E75E8(c);
}

void MenuAcDrawAltOverride(lifted::Context& c) {
    g_menu_frame_ee.has_ac_3d = true;
    F_001F87F0(c);
}

void MenuAcDrawVsOverride(lifted::Context& c) {
    g_menu_frame_ee.has_ac_3d = true;
    F_001FBD00(c);
}

void Path2MenuFilter(u32* words, u32 count, u32 from) {
    if (count < 4) return;
    // Fast skip for pure IMAGE uploads (texture/CLUT transfers over DIRECT/DIRECTHL):
    // RewriteGifStream leaves IMAGE payloads untouched, so avoid aspect lookup & scan.
    const u64 tag_lo = u64(words[0]) | (u64(words[1]) << 32);
    const u32 flg = u32((tag_lo >> 58) & 3u);
    if (flg >= 2u) {
        const u32 nloop = u32(tag_lo & 0x7FFFu);
        if ((1u + nloop) * 4u >= count) return;
    }
    const AspectScale s = CurrentAspectScale();
    const bool observe_tex0 = ac2::HdFontsNeedsMenuAtlas();
    if (!s.active && !observe_tex0) return;
    DrawScope p2_scope;
    p2_scope.mode = DrawMode::kAnchored2D;
    p2_scope.id.context = kCtxMenuPath2;
    p2_scope.id.object = kCtxMenuPath2;
    p2_scope.id.cell[0] = '?';
    p2_scope.id.cell[1] = '?';
    p2_scope.id.cell[2] = 0;
    p2_scope.is_path2_menu = true;
    p2_scope.menu_span = g_menu_frame_vif.spans.empty() ? nullptr : g_menu_frame_vif.FindSpan(from);
    RewriteGifStream(words, count, s, p2_scope, s.active, false, false, false, observe_tex0);
}

// ------------------------------------------------------------------ Registration helpers

template <std::size_t... Is>
void RegisterHudSlots(std::index_sequence<Is...>) {
    (ps2host::Override(kHudSlots[Is].addr, HudSlotOverride<Is>, "AC2 widescreen HUD slot"), ...);
}

template <std::size_t... Is>
void RegisterVsSlots(std::index_sequence<Is...>) {
    (ps2host::Override(kVsSlots[Is].addr, VsSlotOverride<Is>, "AC2 widescreen VS HUD slot"), ...);
}

const std::vector<std::string> kAspectValues = {"4:3", "16:10", "16:9", "21:9", "32:9", "auto"};
const std::vector<std::string> kAspectLabels = {"4:3", "16:10", "16:9", "21:9", "32:9", "AUTO (FILL)"};

int CurrentAspectIndex() {
    const std::string cur = ps2host::Setting("aspect", "4:3");
    for (std::size_t i = 0; i < kAspectValues.size(); ++i) {
        if (cur == kAspectValues[i]) return int(i);
    }
    return int(kAspectValues.size() - 1);
}

}  // namespace

void WidescreenOnFrame() {
    SyncHdFontsFromSettings();
    if (HudCornersEnabled() != g_last_hud_corners) {
        ApplyHudGameConfig();
    }
    ps2host::hud::EditorInput();
    ApplyLiveMainProjection(CurrentAspectScale());
}

void ApplyHudLayout() { ApplyHudGameConfig(); }

void RegisterWidescreenOverrides() {
    ApplyHudGameConfig();

    // 3D projection hooks.
    ps2host::Override(kAddrViewScreenMatrix, ViewScreenMatrixOverride, "AC2:AA arbitrary aspect 3D projection");
    ps2host::Override(kAddrMenuViewScreenMatrix, MenuViewScreenMatrixOverride, "AC2:AA arbitrary aspect menu 3D projection");
    ps2host::Override(kAddrOpCameraFov, OpCameraFovOverride, "AC2:AA arbitrary aspect cutscene FOV");

#ifndef DEIMOS_ENABLE_AC2_HOOKS
    // Drive WidescreenOnFrame() on alt VSync (main VSync 0x0010AE08 is driven by high_fps.cpp).
    ps2host::Override(kAddrVsyncSwapAlt, VsyncSwapAltWidescreenOverride, "AC2:AA widescreen per-frame sync (alt VSync)");
#endif

    // In-game HUD & UI hooks.
    RegisterHudSlots(std::make_index_sequence<sizeof(kHudSlots) / sizeof(kHudSlots[0])>{});
    RegisterVsSlots(std::make_index_sequence<sizeof(kVsSlots) / sizeof(kVsSlots[0])>{});
    ps2host::Override(kAddrRadarBlips, RadarBlipsOverride, "AC2:AA widescreen radar blips and area bounds");
    ps2host::Override(kAddrHudVs, HudVsOverride, "AC2:AA widescreen VS split-screen HUD");
    ps2host::Override(kAddrHudVsShared, HudVsSharedOverride, "AC2:AA widescreen VS shared HUD");
    ps2host::Override(kAddrHudReplay, HudReplayOverride, "AC2:AA widescreen replay HUD");
    ps2host::Override(kAddrProject3D, Project3DOverride, "AC2:AA widescreen 3D-to-2D reticle pivot capture");
    ps2host::Override(kAddrLockReticleMain0, LockReticleMain0Override, "AC2:AA widescreen target lock-on reticles (type 0)");
    ps2host::Override(kAddrLockReticleMain1, LockReticleMain1Override, "AC2:AA widescreen target lock-on reticles (type 1)");
    ps2host::Override(kAddrLockReticleMain2, LockReticleMain2Override, "AC2:AA widescreen target lock-on reticles (type 2)");
    ps2host::Override(kAddrLockReticleSub, LockReticleSubOverride, "AC2:AA widescreen secondary lock reticles");
    ps2host::Override(kAddrLockReticleSend, LockReticleSendOverride, "AC2:AA widescreen 3D lock-on reticle sprites");
    ps2host::Override(kAddrMsgTextDraw, MsgTextDrawOverride, "AC2:AA widescreen message box text");
    ps2host::Override(kAddrMsgBoxDraw, MsgBoxDrawOverride, "AC2:AA widescreen message box frame");
    ps2host::Override(kAddrPauseDraw, PauseDrawOverride, "AC2:AA widescreen pause menu");
    ps2host::Override(kAddrTitleLoop, TitleLoopOverride, "AC2:AA widescreen title screen");
    ps2host::Override(kAddrTitleMenu, TitleMenuOverride, "AC2:AA widescreen title menu");
    ps2host::Override(kAddrSplashBlit, SplashBlitOverride, "AC2:AA widescreen splash and loading screens");
    ps2host::Override(kAddrFmvPlay, FmvPlayOverride, "AC2:AA native 4:3 pillarboxing during FMV playback");

    // HUD / Menu UI text UV and clamp precision fixes.
    ps2host::Override(kAddrUiSpriteD5A8, UiSpriteD5A8Override, "AC2:AA UI: exact 1/256 ST divisor and CLAMP wrap for F_001A72D0/73D0");
    ps2host::Override(kAddrUiSpriteECE0, UiSpriteECE0Override, "AC2:AA UI: flag F_001A72D0 /255.0f ST divisor fix");
    ps2host::Override(kAddrUiSpriteA0008, UiSpriteA0008Override, "AC2:AA MESSAGE box: exact 1/256 ST divisor and CLAMP wrap");
    ps2host::Override(kAddrHudSprite44A0, HudSprite44A0Override, "AC2:AA HUD: exact 1/256 ST divisor and CLAMP wrap");
    ps2host::Override(kAddrHudTexSetup, HudTexSetupOverride, "AC2:AA HUD: CLAMP wrap on 256x256 HUD sheets");
    ps2host::Override(kAddrHudGlyph4800, HudGlyph4800Override, "AC2:AA HUD: exact 1/256 ST divisor for glyph sprites");
    ps2host::Override(kAddrHudGlyph4A98, HudGlyph4A98Override, "AC2:AA HUD: exact 1/256 ST divisor for scaled HUD sprites");
    ps2host::Override(kAddrMenuHeaderText, MenuHeaderTextOverride, "AC2:AA menu: fix +1 texel UV bleed on header text");
    ps2host::Override(kAddrMenuGlyphDecodeFixed, MenuGlyphDecodeFixedOverride,
                      "AC2:AA menu: stop F_001D15C0 text decode at NUL (avoid widescreen '!' overrun)");

    // GIF PATH3 and PATH2 hooks.
    ps2host::Override(kAddrGifSprSend, GifSprSendOverride, "AC2:AA widescreen HUD/2D GIF PATH3 rewrite");
    ps2host::Override(kAddrMenuGifSend, MenuGifSendOverride, "AC2:AA widescreen menu GIF PATH3 rewrite");
    ps2host::Override(kAddrMenuGifReg, MenuGifRegOverride, "AC2:AA widescreen menu scissor rewrite");
    ps2host::Override(kAddrSubMenu3DDraw, SubMenu3DDrawOverride, "AC2:AA widescreen submenu 3D AC projection");
    ps2host::Override(kAddrSubMenu3DSubmit, SubMenu3DSubmitOverride, "AC2:AA widescreen submenu 3D AC submit");
    ps2host::Override(kAddrSubMenuGifSend, SubMenuGifSendOverride, "AC2:AA widescreen submenu 2D GIF PATH3 rewrite");
    ps2host::Override(kAddrMenuFrameStart, MenuFrameStartOverride, "AC2:AA widescreen menu frame start");
    ps2host::Override(kAddrMenuVifKick1, MenuVifKick1Override, "AC2:AA widescreen menu VIF1 kick 1 snapshot");
    ps2host::Override(kAddrMenuVifKick2, MenuVifKick2Override, "AC2:AA widescreen menu VIF1 kick 2 snapshot");
    ps2host::Override(kAddrMenuWin3Slice, MenuWin3SliceOverride, "AC2:AA widescreen menu 3-slice window");
    ps2host::Override(kAddrMenuWinBorder, MenuWinBorderOverride, "AC2:AA widescreen menu bordered window");
    ps2host::Override(kAddrMenuWinAlt, MenuWinAltOverride, "AC2:AA widescreen menu alt window");
    ps2host::Override(kAddrMenuStringDraw, MenuStringDrawOverride, "AC2:AA widescreen menu string span grouping");
    ps2host::Override(kAddrMenuVignette1, MenuVignette1Override, "AC2:AA widescreen menu backdrop vignette");
    ps2host::Override(kAddrMenuVignette2, MenuVignette2Override, "AC2:AA widescreen menu clipped backdrop vignette");
    ps2host::Override(kAddrMenuAcDraw, MenuAcDrawOverride, "AC2:AA widescreen garage 3D AC detection");
    ps2host::Override(kAddrMenuAcDrawAlt, MenuAcDrawAltOverride, "AC2:AA widescreen alt menu 3D AC detection");
    ps2host::Override(kAddrMenuAcDrawVs, MenuAcDrawVsOverride, "AC2:AA widescreen VS menu 3D AC detection");
    ps2host::SetPath2Filter(Path2MenuFilter);
    ps2host::SetPath2FilterActive([] { return CurrentAspectScale().active; });

    // PC Settings (F1 / L3+R3) options for arbitrary aspect ratio and HUD corner layout.
    ps2host::PortOption aspect_opt;
    aspect_opt.page = "DISPLAY";
    aspect_opt.name = "ASPECT RATIO";
    aspect_opt.help =
        "Screen ratio scaling: 4:3, 16:10, 16:9, 21:9, 32:9, or AUTO (fill any window aspect ratio). "
        "Any custom W:H also works in pc_settings.ini.";
    aspect_opt.values = kAspectLabels;
    aspect_opt.now = CurrentAspectIndex;
    aspect_opt.set = [](int i) {
        if (i >= 0 && i < int(kAspectValues.size())) {
            ps2host::SetWindowAspect(kAspectValues[std::size_t(i)]);
        }
    };

    ps2host::PortOption hud_layout_opt;
    hud_layout_opt.page = "DISPLAY";
    hud_layout_opt.name = "HUD LAYOUT";
    hud_layout_opt.help =
        "CORNERS pushes outer in-game HUD elements (AP, Energy, Radar, Weapon, Heat) to the screen corners; "
        "CENTERED keeps them in the 4:3 safe area. Press F10 in-game to customize individual elements.";
    hud_layout_opt.values = {"CORNERS", "CENTERED"};
    hud_layout_opt.now = [] { return HudCornersEnabled() ? 0 : 1; };
    hud_layout_opt.set = [](int i) {
        ps2host::SetSetting("hud_layout", i == 1 ? "centered" : "corners");
        ApplyHudGameConfig();
    };

    ps2host::PortOption menu_layout_opt;
    menu_layout_opt.page = "DISPLAY";
    menu_layout_opt.name = "MENU LAYOUT";
    menu_layout_opt.help =
        "EXTENDED stretches menu header/footer bars across the full width and anchors Garage/Assembly panels to the edges; "
        "CENTERED keeps menu panels in the 4:3 safe area.";
    menu_layout_opt.values = {"EXTENDED", "CENTERED"};
    menu_layout_opt.now = [] { return MenuExtendedEnabled() ? 0 : 1; };
    menu_layout_opt.set = [](int i) {
        ps2host::SetSetting("menu_layout", i == 1 ? "centered" : "extended");
    };

    ps2host::AddPortOptions({aspect_opt, hud_layout_opt, menu_layout_opt});
}

}  // namespace ac2
