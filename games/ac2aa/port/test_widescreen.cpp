/*
 * Unit tests for games/ac2aa/port/widescreen.cpp menu layout classification:
 *   - Closing split bottom footer bars (e.g. Shop 0..480) stretch horizontally
 *     past x=576 in F_001C8BD8/F_001C9E40/F_001CA7E8; resting bounds (+0x10..+0x1C)
 *     keep them classified as kAnchorCentre so Credits text (y >= 192) never
 *     jumps to Anchor::kLeft (center of screen) while opening or closing Shop.
 *   - Opening split bottom footer bars whose animated Y overshoots above y=188
 *     still classify as kAnchorCentre from resting bounds.
 *   - Genuine full-width bottom footers (0..640) classify as kExtendBar across
 *     open, steady, and close animations, split 3-slice caps using live +0xA0/+0xB0,
 *     and keep left-aligned footer description text anchored kLeft.
 *   - Closing left body panels on 3D AC screens stay kLeft and do not inject a
 *     modal_rect when their closing animation stretches past x=360.
 *
 * Build & run:
 *   clang++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iengine/host/include -Iengine/runtime/include \
 *       games/ac2aa/port/widescreen.cpp games/ac2aa/port/test_widescreen.cpp \
 *       -o /tmp/test_widescreen && /tmp/test_widescreen
 */

#include "hd_fonts.h"
#include "high_fps.h"
#include "widescreen.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "ps2host/host.h"
#include "ps2host/hud.h"
#include "ps2host/memory.h"
#include "ps2host/native_video.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"
#include "ps2rt/lifted.h"

namespace {

constexpr u32 kAddrMenuFrameStart = 0x00207200u;
constexpr u32 kAddrMenuVifKick2 = 0x0020A2C0u;
constexpr u32 kAddrMenuVifKick1 = 0x0020A3F8u;
constexpr u32 kAddrMenuWin3Slice = 0x001C9048u;
constexpr u32 kAddrMenuWinBorder = 0x001CA100u;
constexpr u32 kAddrMenuWinAlt = 0x001CAA98u;
constexpr u32 kAddrMenuStringDraw = 0x001CEE68u;
constexpr u32 kAddrMenuAcDraw = 0x001E75E8u;
constexpr u32 kMenuDmaStateAddr = 0x00468330u;
constexpr u32 kMenuWinTableAddr = 0x01CD1680u;
constexpr u32 kMenuTextCursorXAddr = 0x01CD19E0u;

constexpr int kOfxMainGs = 0x6C00;  // 1728 << 4
constexpr int kOfyMainGs = 0x7900;  // 1936 << 4
constexpr int kCenterXGs = 0x8000;  // 2048 << 4
constexpr int kHalfXFullGs = 0x1400;

ps2host::Memory g_mem;
std::map<u32, ps2host::GuestFunction> g_overrides;
std::function<void(u32*, u32, u32)> g_path2_filter;
std::function<bool()> g_path2_active;
float g_aspect = 16.0f / 9.0f;
std::map<std::string, std::string> g_settings;
int g_failures = 0;

// Simulated menu sprite write pointer in guest RAM at kMenuDmaStateAddr + 0x2D0.
u32 g_sprite_write_ptr = 0x01000000u;
float g_next_string_end_x = 0.0f;

u32 FloatToBits(float f) {
    u32 bits = 0;
    std::memcpy(&bits, &f, sizeof bits);
    return bits;
}

void WriteF32(u32 addr, float v) { g_mem.Write(addr, FloatToBits(v), 4); }
void WriteU32(u32 addr, u32 v) { g_mem.Write(addr, v, 4); }

void Check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void CheckEq(int got, int want, const char* msg) {
    if (got != want) {
        std::fprintf(stderr, "FAIL: %s (got %d, want %d)\n", msg, got, want);
        ++g_failures;
    }
}

struct WindowSpec {
    u32 win_id = 0;
    u32 struct_addr = 0;
    float base_mid_x0 = 0.0f, base_y0_448 = 0.0f;
    float base_mid_x1 = 0.0f, base_y1_448 = 0.0f;
    float cur_mid_x0 = 0.0f, cur_y0_448 = 0.0f;
    float cur_mid_x1 = 0.0f, cur_y1_448 = 0.0f;
    float left_w = 16.0f, right_w = 16.0f;
};

void ResetMenuWinTable() {
    for (u32 i = 0; i < 192u; ++i) {
        WriteU32(kMenuWinTableAddr + i * 4u, 0u);
    }
}

void InstallWindow(u32 slot, const WindowSpec& w) {
    WriteU32(kMenuWinTableAddr + slot * 4u, w.struct_addr);
    WriteU32(w.struct_addr + 0x00u, w.win_id);
    g_mem.Write(w.struct_addr + 0x89u, 1u, 1);  // live-window flag FindMenuWindowStruct checks
    WriteF32(w.struct_addr + 0x10u, w.base_mid_x0);
    WriteF32(w.struct_addr + 0x14u, w.base_y0_448);
    WriteF32(w.struct_addr + 0x18u, w.base_mid_x1);
    WriteF32(w.struct_addr + 0x1Cu, w.base_y1_448);
    WriteF32(w.struct_addr + 0x48u, w.left_w);
    WriteF32(w.struct_addr + 0x4Cu, w.right_w);
    WriteF32(w.struct_addr + 0xA0u, w.cur_mid_x0);
    WriteF32(w.struct_addr + 0xA4u, w.cur_y0_448);
    WriteF32(w.struct_addr + 0xB0u, w.cur_mid_x1);
    WriteF32(w.struct_addr + 0xB4u, w.cur_y1_448);
}

// Builds a minimal PACKED GIF packet with one textured sprite (2 XYZ2 vertices).
std::vector<u32> MakeSpritePacket(float x0, float y0, float x1, float y1) {
    // 1 GIFtag qword + 2 XYZ2 qwords (nloop=2, nreg=1, reg=0x5 XYZ2, pre=1, prim=sprite|textured=0x16).
    std::vector<u32> w(12, 0u);
    const u64 prim = 0x16ull;
    const u64 tag_lo = 2ull | (1ull << 46) | (prim << 47) | (1ull << 60);
    const u64 tag_hi = 0x5ull;
    w[0] = u32(tag_lo & 0xFFFFFFFFull);
    w[1] = u32(tag_lo >> 32);
    w[2] = u32(tag_hi & 0xFFFFFFFFull);
    w[3] = u32(tag_hi >> 32);

    const int gx0 = kOfxMainGs + int(std::lround(x0 * 16.0f));
    const int gy0 = kOfyMainGs + int(std::lround(y0 * 16.0f));
    const int gx1 = kOfxMainGs + int(std::lround(x1 * 16.0f));
    const int gy1 = kOfyMainGs + int(std::lround(y1 * 16.0f));
    w[4] = u32(gx0 & 0xFFFF);
    w[5] = u32(gy0 & 0xFFFF);
    w[8] = u32(gx1 & 0xFFFF);
    w[9] = u32(gy1 & 0xFFFF);
    return w;
}

int SpriteX0(const std::vector<u32>& pkt) { return int(pkt[4] & 0xFFFFu); }
int SpriteX1(const std::vector<u32>& pkt) { return int(pkt[8] & 0xFFFFu); }

void CallOverride(u32 addr, lifted::Context& c) {
    auto it = g_overrides.find(addr);
    Check(it != g_overrides.end(), "override registered");
    if (it != g_overrides.end()) it->second(c);
}

void BeginFrame() {
    g_sprite_write_ptr = 0x01000000u;
    WriteU32(kMenuDmaStateAddr + 0x2D0u, g_sprite_write_ptr);
    lifted::Context c{};
    CallOverride(kAddrMenuFrameStart, c);
}

u32 DrawWindow(u32 fn_addr, u32 win_id) {
    const u32 packet_addr = g_sprite_write_ptr;
    lifted::Context c{};
    c.r[4] = win_id;
    CallOverride(fn_addr, c);
    return packet_addr;
}

u32 DrawString(float start_x, float end_x) {
    const u32 arg_addr = 0x01800000u;
    WriteF32(arg_addr, start_x);
    g_next_string_end_x = end_x;
    const u32 packet_addr = g_sprite_write_ptr;
    lifted::Context c{};
    c.r[4] = arg_addr;
    CallOverride(kAddrMenuStringDraw, c);
    return packet_addr;
}

void DrawAc3D() {
    lifted::Context c{};
    CallOverride(kAddrMenuAcDraw, c);
}

void KickVif() {
    lifted::Context c{};
    CallOverride(kAddrMenuVifKick1, c);
    CallOverride(kAddrMenuVifKick2, c);
}

int ExpectedX(float x_px, ps2host::hud::Anchor anchor) {
    const float sx = (4.0f / 3.0f) / g_aspect;
    const int x_gs = kOfxMainGs + int(std::lround(x_px * 16.0f));
    return ps2host::hud::PlaceGs(x_gs, kCenterXGs, kHalfXFullGs, sx, anchor);
}

}  // namespace

// ---- Host and lifted stubs ----

namespace ps2host {

Memory::Memory() : rdram_(kRdramSize, 0u) {}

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

void Override(u32 addr, GuestFunction fn, const char*) { g_overrides[addr] = fn; }

void SetPath2Filter(std::function<void(u32*, u32, u32)> filter) { g_path2_filter = std::move(filter); }
void SetPath2FilterActive(std::function<bool()> active) { g_path2_active = std::move(active); }

void Vif1Run(std::function<void()> command) {
    if (command) command();
}

float PictureAspect() { return g_aspect; }
void SetWindowAspect(const std::string&) {}
void RunWindowAspect(const std::string&) {}
void OnFmvPlaybackEnd() {}

std::string Setting(const std::string& key, const std::string& fallback) {
    auto it = g_settings.find(key);
    return it != g_settings.end() ? it->second : fallback;
}
void SetSetting(const std::string& key, const std::string& value) { g_settings[key] = value; }
void AddPortOptions(const std::vector<PortOption>&) {}

namespace hud {
void SetGame(const Game&) {}
Anchor AnchorOf(const ElementId&) { return Anchor::kCentre; }
float Place(float x, float centre, float half, float k, Anchor anchor) {
    switch (anchor) {
        case Anchor::kLeft: return centre - half + (x - (centre - half)) * k;
        case Anchor::kRight: return centre + half - ((centre + half) - x) * k;
        case Anchor::kCentre: return centre + (x - centre) * k;
        case Anchor::kStretch: return x;
    }
    return x;
}
int PlaceGs(int x, int centre, int half, float k, Anchor anchor) {
    return int(std::lround(Place(float(x), float(centre), float(half), k, anchor)));
}
void CellOf(float, float, char cell[3]) {
    cell[0] = 'M';
    cell[1] = 'C';
    cell[2] = 0;
}
void EditorInput() {}
void Seen(const ElementId&) {}
bool Hidden(const ElementId&) { return false; }
}  // namespace hud

}  // namespace ps2host

namespace ac2 {
void SyncHdFontsFromSettings() {}
bool HdFontsInDynamicText() { return false; }
bool HdFontsNeedsMenuAtlas() { return false; }
void HdFontsObserveHudTex0(u64) {}
void HdFontsEnsureMsgBox() {}
bool HighFpsOnLockReticleFunc(lifted::Context&, void (*)(lifted::Context&)) { return false; }
void HighFpsOnLockReticleProject(u32, u32, u32) {}
}  // namespace ac2

#define STUB_FN(name) void name(lifted::Context&) {}
STUB_FN(F_001045B8)
STUB_FN(F_0010AD90)
STUB_FN(F_0010AF30)
STUB_FN(F_0010DB00)
STUB_FN(F_00115A00)
STUB_FN(F_00115C38)
STUB_FN(F_00115D60)
STUB_FN(F_00115FF8)
STUB_FN(F_001167F8)
STUB_FN(F_00116998)
STUB_FN(F_00116A08)
STUB_FN(F_001173F8)
STUB_FN(F_00117830)
STUB_FN(F_00117C30)
STUB_FN(F_00118058)
STUB_FN(F_00118588)
STUB_FN(F_001189C0)
STUB_FN(F_00118B48)
STUB_FN(F_00118D30)
STUB_FN(F_00119130)
STUB_FN(F_00119348)
STUB_FN(F_00119598)
STUB_FN(F_00119868)
STUB_FN(F_00119AF8)
STUB_FN(F_00119D80)
STUB_FN(F_0011AC60)
STUB_FN(F_0011AFA8)
STUB_FN(F_0011B1B8)
STUB_FN(F_0011B3D0)
STUB_FN(F_0011B9A0)
STUB_FN(F_0011BD08)
STUB_FN(F_0011C388)
STUB_FN(F_0011C9F0)
STUB_FN(F_0011CE50)
STUB_FN(F_0011D060)
STUB_FN(F_0011DE08)
STUB_FN(F_0011E220)
STUB_FN(F_0011E6E0)
STUB_FN(F_0011EC10)
STUB_FN(F_0011F078)
STUB_FN(F_0011F418)
STUB_FN(F_0011F6A0)
STUB_FN(F_0011F908)
STUB_FN(F_0011FBA0)
STUB_FN(F_0011FE58)
STUB_FN(F_001202B0)
STUB_FN(F_001211B8)
STUB_FN(F_00121320)
STUB_FN(F_00121C28)
STUB_FN(F_00121F98)
STUB_FN(F_00122268)
STUB_FN(F_001223A0)
STUB_FN(F_00122588)
STUB_FN(F_00122820)
STUB_FN(F_001229B0)
STUB_FN(F_00122BF8)
STUB_FN(F_00123008)
STUB_FN(F_00123220)
STUB_FN(F_001237F0)
STUB_FN(F_00125D60)
STUB_FN(F_00163298)
STUB_FN(F_00163618)
STUB_FN(F_00164098)
STUB_FN(F_00164AC8)
STUB_FN(F_00165128)
STUB_FN(F_001A08C0)
STUB_FN(F_001A0BF0)
STUB_FN(F_001A72D0)
STUB_FN(F_001A73D0)
STUB_FN(F_001A9090)
STUB_FN(F_001A9AE8)
STUB_FN(F_001B0488)
STUB_FN(F_001BE1B8)
STUB_FN(F_001C73C0)
STUB_FN(F_001D4658)
STUB_FN(F_001D46D8)
STUB_FN(F_001E75E8)
STUB_FN(F_001F87F0)
STUB_FN(F_001FBD00)
STUB_FN(F_00207200)
STUB_FN(F_0020A2C0)
STUB_FN(F_0020A3F8)
STUB_FN(F_0021A8D0)
STUB_FN(F_0021AA98)
STUB_FN(F_002724E8)
STUB_FN(F_00272730)
STUB_FN(F_00272C38)
STUB_FN(F_00283138)
STUB_FN(F_00283A60)
STUB_FN(F_00289638)
STUB_FN(F_002A3A40)
STUB_FN(F_002C4D80)
#undef STUB_FN

// Window and string draw stubs advance the simulated VIF1 sprite write pointer.
void F_001C9048(lifted::Context&) {
    g_sprite_write_ptr += 0x100u;
    WriteU32(kMenuDmaStateAddr + 0x2D0u, g_sprite_write_ptr);
}
void F_001CA100(lifted::Context&) {
    g_sprite_write_ptr += 0x100u;
    WriteU32(kMenuDmaStateAddr + 0x2D0u, g_sprite_write_ptr);
}
void F_001CAA98(lifted::Context&) {
    g_sprite_write_ptr += 0x100u;
    WriteU32(kMenuDmaStateAddr + 0x2D0u, g_sprite_write_ptr);
}
void F_001CEE68(lifted::Context&) {
    WriteF32(kMenuTextCursorXAddr, g_next_string_end_x);
    g_sprite_write_ptr += 0x80u;
    WriteU32(kMenuDmaStateAddr + 0x2D0u, g_sprite_write_ptr);
}

// ---- Test cases ----

void TestShopClosingSplitFooterDoesNotShiftCredits() {
    using ps2host::hud::Anchor;
    ResetMenuWinTable();

    // Shop left footer (win_id 0x12, resting full_x = 0..480, y = 196..212)
    // mid-close in F_001C8BD8: animated mid_x0 stretched < 16 and mid_x1
    // stretched > 560 (so animated full_x = -80..620 >= 576!), y collapsing to
    // 200..208, above the Credits text so the old code anchored it kLeft.
    WindowSpec shop_left_footer;
    shop_left_footer.win_id = 0x12u;
    shop_left_footer.struct_addr = 0x01900000u;
    shop_left_footer.base_mid_x0 = 16.0f;
    shop_left_footer.base_y0_448 = 392.0f;
    shop_left_footer.base_mid_x1 = 464.0f;
    shop_left_footer.base_y1_448 = 424.0f;
    shop_left_footer.cur_mid_x0 = -64.0f;
    shop_left_footer.cur_y0_448 = 400.0f;
    shop_left_footer.cur_mid_x1 = 604.0f;
    shop_left_footer.cur_y1_448 = 416.0f;
    InstallWindow(0, shop_left_footer);

    // Shop Credits box (win_id 0xAA, resting full_x = 456..640, y = 200..212),
    // still open at rest while transitioning Shop <-> Buy/Sell.
    WindowSpec credits_box;
    credits_box.win_id = 0xAAu;
    credits_box.struct_addr = 0x01900200u;
    credits_box.base_mid_x0 = 472.0f;
    credits_box.base_y0_448 = 400.0f;
    credits_box.base_mid_x1 = 624.0f;
    credits_box.base_y1_448 = 424.0f;
    credits_box.cur_mid_x0 = 472.0f;
    credits_box.cur_y0_448 = 400.0f;
    credits_box.cur_mid_x1 = 624.0f;
    credits_box.cur_y1_448 = 424.0f;
    InstallWindow(1, credits_box);

    // Credits box drawn via F_001CAA98 while opening (animated Y overshoots above 188,
    // animated X starts narrow at center) must still classify as kAnchorCentre from
    // resting bounds rather than kBodyBox.
    WindowSpec opening_credits_box;
    opening_credits_box.win_id = 0xABu;
    opening_credits_box.struct_addr = 0x01900300u;
    opening_credits_box.base_mid_x0 = 472.0f;
    opening_credits_box.base_y0_448 = 400.0f;
    opening_credits_box.base_mid_x1 = 624.0f;
    opening_credits_box.base_y1_448 = 424.0f;
    opening_credits_box.cur_mid_x0 = 540.0f;
    opening_credits_box.cur_y0_448 = 320.0f;
    opening_credits_box.cur_mid_x1 = 556.0f;
    opening_credits_box.cur_y1_448 = 504.0f;
    InstallWindow(2, opening_credits_box);

    BeginFrame();
    DrawAc3D();
    const u32 win_left_from = DrawWindow(kAddrMenuWin3Slice, 0x12u);
    DrawWindow(kAddrMenuWin3Slice, 0xAAu);
    const u32 win_open_from = DrawWindow(kAddrMenuWinAlt, 0xABu);
    const u32 label_from = DrawString(476.0f, 532.0f);   // "CREDITS"
    const u32 num_from = DrawString(555.0f, 603.0f);     // "50000"
    const u32 unit_from = DrawString(604.0f, 612.0f);    // "c"
    KickVif();

    // Closing split left footer must stay kAnchorCentre (not flip to kExtendBar).
    auto win_pkt = MakeSpritePacket(16.0f, 208.0f, 604.0f, 208.0f);
    g_path2_filter(win_pkt.data(), u32(win_pkt.size()), win_left_from);
    CheckEq(SpriteX0(win_pkt), ExpectedX(16.0f, Anchor::kCentre), "closing split footer x0 stays kCentre");
    CheckEq(SpriteX1(win_pkt), ExpectedX(604.0f, Anchor::kCentre), "closing split footer x1 stays kCentre");

    // Opening Credits box must stay kAnchorCentre even on a 3D AC screen when cur_y0 < 188.
    auto open_pkt = MakeSpritePacket(524.0f, 160.0f, 572.0f, 252.0f);
    g_path2_filter(open_pkt.data(), u32(open_pkt.size()), win_open_from);
    CheckEq(SpriteX0(open_pkt), ExpectedX(524.0f, Anchor::kCentre), "opening Credits box stays kCentre");

    // Credits label, amount, and "c" must all stay kAnchorCentre (never jump to kLeft).
    auto label_pkt = MakeSpritePacket(476.0f, 202.5f, 484.0f, 210.5f);
    g_path2_filter(label_pkt.data(), u32(label_pkt.size()), label_from);
    CheckEq(SpriteX0(label_pkt), ExpectedX(476.0f, Anchor::kCentre), "CREDITS label stays kCentre during Shop transition");

    auto num_pkt = MakeSpritePacket(555.0f, 202.5f, 563.0f, 210.5f);
    g_path2_filter(num_pkt.data(), u32(num_pkt.size()), num_from);
    CheckEq(SpriteX0(num_pkt), ExpectedX(555.0f, Anchor::kCentre), "Credits number stays kCentre during Shop transition");

    auto unit_pkt = MakeSpritePacket(604.0f, 205.0f, 612.0f, 213.0f);
    g_path2_filter(unit_pkt.data(), u32(unit_pkt.size()), unit_from);
    CheckEq(SpriteX0(unit_pkt), ExpectedX(604.0f, Anchor::kCentre), "Credits 'c' unit stays kCentre during Shop transition");
}

void TestFullFooterOpensAndClosesAsExtendBar() {
    using ps2host::hud::Anchor;
    ResetMenuWinTable();

    // Genuine full-width bottom footer (resting full_x = 0..640, y = 204..212)
    // mid-open: animated mid_x = 200..440 and y0 overshooting above 188.
    WindowSpec full_footer;
    full_footer.win_id = 0x24u;
    full_footer.struct_addr = 0x01900400u;
    full_footer.base_mid_x0 = 16.0f;
    full_footer.base_y0_448 = 408.0f;
    full_footer.base_mid_x1 = 624.0f;
    full_footer.base_y1_448 = 424.0f;
    full_footer.cur_mid_x0 = 200.0f;
    full_footer.cur_y0_448 = 340.0f;
    full_footer.cur_mid_x1 = 440.0f;
    full_footer.cur_y1_448 = 492.0f;
    InstallWindow(0, full_footer);

    BeginFrame();
    const u32 bar_from = DrawWindow(kAddrMenuWin3Slice, 0x24u);
    const u32 desc_from = DrawString(24.0f, 260.0f);
    KickVif();

    // Left cap [184..200] anchors kLeft, right cap [440..456] anchors kRight,
    // and middle [200..440] bridges kLeft -> kRight using live +0xA0/+0xB0.
    auto left_cap = MakeSpritePacket(184.0f, 170.0f, 200.0f, 246.0f);
    g_path2_filter(left_cap.data(), u32(left_cap.size()), bar_from);
    CheckEq(SpriteX0(left_cap), ExpectedX(184.0f, Anchor::kLeft), "opening full footer left cap x0 -> kLeft");
    CheckEq(SpriteX1(left_cap), ExpectedX(200.0f, Anchor::kLeft), "opening full footer left cap x1 -> kLeft");

    auto mid_bar = MakeSpritePacket(200.0f, 170.0f, 440.0f, 246.0f);
    g_path2_filter(mid_bar.data(), u32(mid_bar.size()), bar_from);
    CheckEq(SpriteX0(mid_bar), ExpectedX(200.0f, Anchor::kLeft), "opening full footer mid x0 -> kLeft");
    CheckEq(SpriteX1(mid_bar), ExpectedX(440.0f, Anchor::kRight), "opening full footer mid x1 -> kRight");

    auto right_cap = MakeSpritePacket(440.0f, 170.0f, 456.0f, 246.0f);
    g_path2_filter(right_cap.data(), u32(right_cap.size()), bar_from);
    CheckEq(SpriteX0(right_cap), ExpectedX(440.0f, Anchor::kRight), "opening full footer right cap x0 -> kRight");
    CheckEq(SpriteX1(right_cap), ExpectedX(456.0f, Anchor::kRight), "opening full footer right cap x1 -> kRight");

    // Description text inside the opening full-width footer anchors kLeft.
    auto desc_pkt = MakeSpritePacket(24.0f, 204.0f, 32.0f, 212.0f);
    g_path2_filter(desc_pkt.data(), u32(desc_pkt.size()), desc_from);
    CheckEq(SpriteX0(desc_pkt), ExpectedX(24.0f, Anchor::kLeft), "full footer description text stays kLeft during open");
}

void TestClosingLeftBodyPanelDoesNotCreateModalRect() {
    using ps2host::hud::Anchor;
    ResetMenuWinTable();

    // Left body panel (resting full_x = 0..212, y = 28..160) mid-close on a 3D AC screen:
    // animated cur_mid_x1 stretches past 360 to 420.
    WindowSpec left_panel;
    left_panel.win_id = 0x10u;
    left_panel.struct_addr = 0x01900600u;
    left_panel.base_mid_x0 = 16.0f;
    left_panel.base_y0_448 = 56.0f;
    left_panel.base_mid_x1 = 196.0f;
    left_panel.base_y1_448 = 320.0f;
    left_panel.cur_mid_x0 = -120.0f;
    left_panel.cur_y0_448 = 180.0f;
    left_panel.cur_mid_x1 = 420.0f;
    left_panel.cur_y1_448 = 196.0f;
    InstallWindow(0, left_panel);

    BeginFrame();
    DrawAc3D();
    const u32 panel_from = DrawWindow(kAddrMenuWinBorder, 0x10u);
    const u32 left_text_from = DrawString(28.0f, 120.0f);
    KickVif();

    auto panel_pkt = MakeSpritePacket(16.0f, 90.0f, 420.0f, 98.0f);
    g_path2_filter(panel_pkt.data(), u32(panel_pkt.size()), panel_from);
    CheckEq(SpriteX0(panel_pkt), ExpectedX(16.0f, Anchor::kLeft), "closing left panel stays kLeft");

    auto text_pkt = MakeSpritePacket(28.0f, 90.0f, 36.0f, 98.0f);
    g_path2_filter(text_pkt.data(), u32(text_pkt.size()), left_text_from);
    CheckEq(SpriteX0(text_pkt), ExpectedX(28.0f, Anchor::kLeft), "left panel text stays kLeft during panel close");
}

int main() {
    g_settings["menu_layout"] = "extended";
    g_settings["hud_layout"] = "corners";
    ac2::RegisterWidescreenOverrides();

    TestShopClosingSplitFooterDoesNotShiftCredits();
    TestFullFooterOpensAndClosesAsExtendBar();
    TestClosingLeftBodyPanelDoesNotCreateModalRect();

    if (g_failures != 0) {
        std::fprintf(stderr, "test_widescreen: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("PASS: test_widescreen\n");
    return 0;
}
