/*
 * Unit tests for games/ac2aa/port/controls.cpp (native mouse camera, Modern
 * twin-stick controller layout, and input mapping for SLUS_202.49).
 *
 * Build & run:
 *   clang++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iengine/host/include -Iengine/runtime/include \
 *       games/ac2aa/port/controls.cpp games/ac2aa/port/test_controls.cpp \
 *       -o /tmp/test_controls && /tmp/test_controls
 */

#include "controls.h"
#include "prompts.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "ps2host/bindings.h"
#include "ps2host/host.h"
#include "ps2host/hud.h"
#include "ps2host/memory.h"
#include "ps2host/platform.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

// Minimal stubs for lifted functions and host/port hooks referenced by controls.cpp.
namespace {

ps2host::Memory g_mem;
std::map<u32, ps2host::GuestFunction> g_overrides;
std::map<std::string, std::string> g_settings;
ps2host::HostMouseState g_mouse{};
u64 g_frame = 100;
bool g_focused = true;
bool g_pc_menu_open = false;
bool g_mouse_captured = false;
int g_f001448e8_calls = 0;
void (*g_controller_filter)(ps2host::HostPadState*) = nullptr;
u16 (*g_keyboard_mapper)() = nullptr;
std::set<int> g_keys_down;
void (*g_on_f00103830)() = nullptr;
void (*g_on_f00103ed8)() = nullptr;
u16 g_last_f0013e6d8_buttons = 0;
std::vector<ps2host::PortOption> g_port_options;

float ReadF32(u32 addr) {
    const u32 bits = u32(g_mem.Read(addr, 4));
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}

void WriteF32(u32 addr, float v) {
    u32 bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    g_mem.Write(addr, bits, 4);
}

int g_failures = 0;

void Expect(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define EXPECT(x) Expect(static_cast<bool>(x), #x, __LINE__)

}  // namespace

void F_00103830(lifted::Context&) {
    if (g_on_f00103830) g_on_f00103830();
}
void F_00103ED8(lifted::Context&) {
    if (g_on_f00103ed8) g_on_f00103ed8();
}
void F_001448E8(lifted::Context&) { ++g_f001448e8_calls; }

int g_f00146ba8_calls = 0;
void F_00146BA8(lifted::Context&) { ++g_f00146ba8_calls; }

float g_seen_camera[2] = {};  // AC yaw and pitch F_0015E258 read
void F_0015E258(lifted::Context&) {
    g_seen_camera[0] = ReadF32(0x00306F40u + 0x64u);
    g_seen_camera[1] = ReadF32(0x00306F40u + 0x30u);
}

float g_turn_accel = 0.0f, g_turn_top = 1.0f;  // what the AC's state gives F_00146BA8

void F_0013E6D8(lifted::Context& c) {
    g_last_f0013e6d8_buttons = u16(c.r[5]);
    // Mirror AC2:AA's real call chain: F_0013E6D8 calls F_001448E8(ac_base).
    lifted::Context pitch_ctx = c;
    pitch_ctx.r[4] = 0x00306F40u + u32(c.r[4]) * 0x3CA0u;
    auto it = g_overrides.find(0x001448E8u);
    if (it != g_overrides.end()) {
        it->second(pitch_ctx);
    } else {
        F_001448E8(pitch_ctx);
    }
    // ... then F_00146BA8(ac_base, acceleration, top speed) from the AC's state.
    lifted::Context turn_ctx = pitch_ctx;
    std::memcpy(&turn_ctx.f[12], &g_turn_accel, sizeof g_turn_accel);
    std::memcpy(&turn_ctx.f[13], &g_turn_top, sizeof g_turn_top);
    it = g_overrides.find(0x00146BA8u);
    if (it != g_overrides.end()) it->second(turn_ctx);
    // ... and last F_0015E258(camera, ...).
    lifted::Context cam_ctx = c;
    it = g_overrides.find(0x0015E258u);
    if (it != g_overrides.end()) it->second(cam_ctx);
}

namespace ac2 {
void NotifyKeyboardMouseActivity() {}
void NotifyControllerActivity(const ps2host::HostPadState&) {}
void NotifyMenuKeysChanged(const ps2host::bindings::Table&) {}
void UpdateButtonPrompts(const ps2host::bindings::Table&) {}
}  // namespace ac2

namespace ps2host {

Memory::Memory() : rdram_(kRdramSize, 0u) {}

u64 Memory::Read(u32 address, u32 size) {
    const u32 phys = address & 0x01FFFFFFu;
    u64 v = 0;
    if (phys + size <= rdram_.size()) {
        std::memcpy(&v, rdram_.data() + phys, size);
    }
    return v;
}

void Memory::Write(u32 address, u64 value, u32 size) {
    const u32 phys = address & 0x01FFFFFFu;
    if (phys + size <= rdram_.size()) {
        std::memcpy(rdram_.data() + phys, &value, size);
    }
}

Memory& GuestMemory() { return g_mem; }

const char* FunctionName(u32) { return nullptr; }

void Override(u32 address, GuestFunction function, const char*) { g_overrides[address] = function; }

void SetControllerFilter(void (*filter)(HostPadState*)) { g_controller_filter = filter; }
void SetKeyboardMapper(u16 (*mapper)()) { g_keyboard_mapper = mapper; }
void AddPortOptions(const std::vector<PortOption>& opts) {
    g_port_options.insert(g_port_options.end(), opts.begin(), opts.end());
}

bool g_high_fps_active = false;
bool g_high_fps_unlocked = false;
double g_high_fps_rate = 0.0;

u64 FrameNumber() { return g_frame; }
bool WindowFocused() { return g_focused; }
bool KeysScripted() { return false; }
bool HostKeyDown(int vk) { return g_keys_down.count(vk) != 0; }
bool PcMenuOpen() { return g_pc_menu_open; }
bool HighFpsActive() { return g_high_fps_active; }
bool HighFpsUnlocked() { return g_high_fps_unlocked; }
double HighFpsRate() { return g_high_fps_unlocked ? -1.0 : g_high_fps_rate; }

bool TakeHostMouse(HostMouseState* state) {
    if (!state) return false;
    *state = g_mouse;
    g_mouse.dx = 0.0f;
    g_mouse.dy = 0.0f;
    g_mouse.pressed = 0;
    g_mouse.wheel = 0.0f;
    return true;
}

void SetMouseCaptured(bool on) { g_mouse_captured = on; }

std::string Setting(const std::string& key, const std::string& fallback) {
    auto it = g_settings.find(key);
    return it != g_settings.end() ? it->second : fallback;
}

bool SettingOn(const std::string& key, bool fallback) {
    auto it = g_settings.find(key);
    if (it == g_settings.end()) return fallback;
    return it->second == "on" || it->second == "true" || it->second == "1";
}

void SetSetting(const std::string& key, const std::string& value) { g_settings[key] = value; }
void SetSettingOn(const std::string& key, bool on) { g_settings[key] = on ? "on" : "off"; }

namespace hud {
bool EditorOn() { return false; }
}  // namespace hud

namespace bindings {
Table Load(Device, const std::string&, const Table& defaults, bool) { return defaults; }
void AddPanelPage(const PanelPage&) {}
}  // namespace bindings

}  // namespace ps2host

namespace {

void TestShouldResetStateTimer() {
    EXPECT(ac2::ShouldResetStateTimerOnMouseLook(0u));
    for (u16 state = 1u; state <= 19u; ++state) {
        EXPECT(!ac2::ShouldResetStateTimerOnMouseLook(state));
    }
}

void TestMouseCameraPreservesActiveStateTimer() {
    ac2::RegisterControlOverrides();
    auto it_input = g_overrides.find(0x0013E6D8u);
    auto it_pitch = g_overrides.find(0x001448E8u);
    EXPECT(it_input != g_overrides.end());
    EXPECT(it_pitch != g_overrides.end());
    if (it_input == g_overrides.end() || it_pitch == g_overrides.end()) return;

    constexpr u32 kAc0 = 0x00306F40u;
    constexpr u32 kCam0 = 0x002FC800u;
    constexpr u32 kGameState = 0x002FD2F0u;
    constexpr u32 kPitchConsts = 0x0049A1B8u;

    // Set up controllable player 0 in mission.
    g_mem.Write(kGameState + 0x132u, 0u, 1);  // game_mode = single player
    g_mem.Write(kGameState + 0x11Cu, 0u, 1);  // input_locked = 0
    g_mem.Write(kGameState + 0x11Du, 0u, 1);  // mission_state = live
    g_mem.Write(kAc0 + 0x04u, 5000u, 4);      // AP > 0
    g_mem.Write(kCam0 + 0x00u, 0u, 1);        // 3rd-person camera
    g_mem.Write(kCam0 + 0x08u, 10u, 4);       // cam_frames > 0
    WriteF32(kPitchConsts + 0x10u, -1.1781f);
    WriteF32(kPitchConsts + 0x14u, +1.1781f);

    auto run_frame = [&](float dx, float dy) {
        ++g_frame;
        g_mouse.dx = dx;
        g_mouse.dy = dy;
        lifted::Context c{};
        c.r[4] = 0u;           // player 0
        c.r[5] = 0u;           // buttons
        c.r[31] = 0x00109E08u; // kRaSingleMain
        it_input->second(c);
    };

    // First 3 frames acquire mouse capture and clear the 2-frame warmup.
    run_frame(0.0f, 0.0f);
    EXPECT(g_mouse_captured);
    run_frame(0.0f, 0.0f);
    run_frame(0.0f, 0.0f);

    // State 0 (standing idle): mouse look resets +0xCE4 so the 30 s idle
    // animation does not trigger while looking around.
    g_mem.Write(kAc0 + 0x0Cu, 0u, 2);
    g_mem.Write(kAc0 + 0xCE4u, 1200u, 4);
    WriteF32(kAc0 + 0x64u, 0.0f);
    WriteF32(kAc0 + 0x30u, 0.0f);
    run_frame(40.0f, -20.0f);
    EXPECT(std::fabs(ReadF32(kAc0 + 0x64u)) > 0.05f);
    EXPECT(std::fabs(ReadF32(kAc0 + 0x30u)) > 0.02f);
    EXPECT(u32(g_mem.Read(kAc0 + 0xCE4u, 4)) == 0u);

    // Active states (walk startup, ground boost, boost stop/braking, airborne,
    // landing recovery, ground/air blade, blade recovery): mouse look must
    // still rotate yaw/pitch without clobbering +0xCE4.
    const u16 active_states[] = {1u, 5u, 6u, 8u, 9u, 11u, 12u, 13u};
    for (u16 state : active_states) {
        const u32 timer_before = 12u + state;
        g_mem.Write(kAc0 + 0x0Cu, state, 2);
        g_mem.Write(kAc0 + 0xCE4u, timer_before, 4);
        const float yaw_before = ReadF32(kAc0 + 0x64u);
        run_frame(25.0f, 10.0f);
        EXPECT(ReadF32(kAc0 + 0x64u) != yaw_before);
        EXPECT(u32(g_mem.Read(kAc0 + 0xCE4u, 4)) == timer_before);
    }
    EXPECT(g_f001448e8_calls > 0);
}

void TestMouseFreeCamera() {
    constexpr u32 kAc0 = 0x00306F40u, kYaw = kAc0 + 0x64u, kPitch = kAc0 + 0x30u;
    constexpr u32 kPitchConsts = 0x0049A1B8u;
    constexpr u16 kRight = 0x0020u, kLeft = 0x0080u;
    constexpr float kTop = 0.017f, kAccel = 0.002f, kPitchTop = 0.027f;
    auto near = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
    auto run_frame = [&](float dx, float dy, u16 buttons = 0u) {
        ++g_frame;
        g_mouse.dx = dx;
        g_mouse.dy = dy;
        lifted::Context c{};
        c.r[5] = buttons;
        c.r[31] = 0x00109E08u;  // kRaSingleMain
        g_overrides.at(0x0013E6D8u)(c);
    };

    // Runs after TestMouseCameraPreservesActiveStateTimer: live mission, mouse captured.
    g_settings["mouse_free_camera"] = "on";
    g_turn_accel = kAccel;
    g_turn_top = kTop;
    g_mem.Write(kAc0 + 0x734u, kLeft, 2);
    g_mem.Write(kAc0 + 0x736u, kRight, 2);
    WriteF32(kPitchConsts + 0x04u, 0.003f);
    WriteF32(kPitchConsts + 0x0Cu, kPitchTop);
    WriteF32(kYaw, 0.0f);
    WriteF32(kPitch, 0.0f);
    WriteF32(kAc0 + 0xA8u, 0.0f);

    // A flick moves the camera at once; the AC follows within its own limits.
    run_frame(200.0f, -100.0f);  // 0.5 rad right, 0.25 rad up
    EXPECT(near(g_seen_camera[0], 0.5f) && near(g_seen_camera[1], 0.25f));
    int frames = 0;
    for (float yaw = ReadF32(kYaw), pitch = ReadF32(kPitch); frames < 200 && yaw < 0.4999f; ++frames) {
        run_frame(0.0f, 0.0f);
        const float now = ReadF32(kYaw), now_pitch = ReadF32(kPitch);
        EXPECT(now >= yaw && now - yaw <= kTop + 1e-5f && now <= 0.5001f);
        EXPECT(now_pitch >= pitch && now_pitch - pitch <= kPitchTop + 1e-5f && now_pitch <= 0.2501f);
        if (now < 0.45f) EXPECT((g_last_f0013e6d8_buttons & kRight) != 0);
        EXPECT(near(g_seen_camera[0], 0.5f) && near(g_seen_camera[1], 0.25f));
        yaw = now;
        pitch = now_pitch;
    }
    EXPECT(frames >= 29 && frames < 60);  // 0.5 rad at 0.017 rad/frame, plus speeding up and braking
    EXPECT(near(ReadF32(kPitch), 0.25f));
    g_f00146ba8_calls = 0;
    run_frame(0.0f, 0.0f);
    EXPECT((g_last_f0013e6d8_buttons & (kLeft | kRight)) == 0);
    // AC2:AA's own turn would still act on the released button and overshoot.
    EXPECT(g_f00146ba8_calls == 0 && near(ReadF32(kYaw), 0.5f));

    // The camera stops 90 degrees ahead, the other way too.
    run_frame(-4000.0f, 0.0f);
    EXPECT(near(g_seen_camera[0], 0.5f - 1.570796f));
    run_frame(0.0f, 0.0f);
    EXPECT((g_last_f0013e6d8_buttons & kLeft) != 0);

    // A held turn button is AC2:AA's own turn: the port adds nothing.
    float before = ReadF32(kYaw);
    run_frame(0.0f, 0.0f, kRight);
    EXPECT((g_last_f0013e6d8_buttons & kLeft) == 0 && ReadF32(kYaw) == before);
    EXPECT(g_f00146ba8_calls == 1);

    // So is a running turn booster, whose F_00146BA8 does not turn the AC.
    g_mem.Write(kAc0 + 0x19D4u, 5u, 2);
    run_frame(0.0f, 0.0f);
    EXPECT(ReadF32(kYaw) == before && g_f00146ba8_calls == 2);
    g_mem.Write(kAc0 + 0x19D4u, 0u, 2);
    run_frame(0.0f, 0.0f);
    EXPECT(ReadF32(kYaw) < before && g_f00146ba8_calls == 2);

    // Centering the camera drops the pitch lead.
    run_frame(0.0f, -100.0f);
    EXPECT(g_seen_camera[1] > ReadF32(kPitch) + 0.1f);
    g_mem.Write(kAc0 + 0x24u, 27u, 4);
    run_frame(0.0f, 0.0f);
    EXPECT(g_seen_camera[1] == ReadF32(kPitch));
    g_mem.Write(kAc0 + 0x24u, 0u, 4);

    // Turned off, the camera is back on the AC and the turn is AC2:AA's.
    g_settings.erase("mouse_free_camera");
    before = ReadF32(kYaw);
    run_frame(0.0f, 0.0f);
    EXPECT(g_seen_camera[0] == before && ReadF32(kYaw) == before && g_f00146ba8_calls == 3);
    g_turn_accel = 0.0f;
    g_turn_top = 1.0f;
}

void TestShouldUseMissionKeyboardMode() {
    EXPECT(ac2::ShouldUseMissionKeyboardMode(0u));  // Live gameplay
    EXPECT(ac2::ShouldUseMissionKeyboardMode(1u));  // Fade in
    EXPECT(ac2::ShouldUseMissionKeyboardMode(2u));  // Cutscene fade out
    EXPECT(!ac2::ShouldUseMissionKeyboardMode(3u)); // Post-battle / abort fade out
    EXPECT(!ac2::ShouldUseMissionKeyboardMode(4u)); // Mission end fade out
    EXPECT(!ac2::ShouldUseMissionKeyboardMode(5u)); // Arena / VS / post-battle prompt
    EXPECT(ac2::ShouldUseMissionKeyboardMode(6u));  // Cutscene white flash
}

void TestArenaDefeatEnablesMenuKeys() {
    using namespace ps2host::bindings;
    ac2::RegisterControlOverrides();
    auto it_input = g_overrides.find(0x0013E6D8u);
    EXPECT(it_input != g_overrides.end());
    EXPECT(g_keyboard_mapper != nullptr);
    if (it_input == g_overrides.end() || !g_keyboard_mapper) return;

    constexpr u32 kAc0 = 0x00306F40u;
    constexpr u32 kCam0 = 0x002FC800u;
    constexpr u32 kGameState = 0x002FD2F0u;

    auto step_ac_input = [&](u32 ra) {
        ++g_frame;
        lifted::Context c{};
        c.r[4] = 0u;
        c.r[5] = 0u;
        c.r[31] = ra;
        it_input->second(c);
    };

    auto map_key = [&](int vk) -> u16 {
        g_keys_down.clear();
        g_keys_down.insert(vk);
        const u16 mask = g_keyboard_mapper();
        g_keys_down.clear();
        return mask;
    };

    // Live 1P VS COM battle (game_mode=2, mission_state=0): mission keyboard mode
    // only emits Start (Esc/Enter) and Select (M) at the DBC pad level.
    g_mem.Write(kGameState + 0x132u, 2u, 1);  // 1P VS COM
    g_mem.Write(kGameState + 0x11Cu, 0u, 1);  // input_locked = 0
    g_mem.Write(kGameState + 0x11Du, 0u, 1);  // mission_state = live
    g_mem.Write(kAc0 + 0x04u, 5000u, 4);      // AP > 0
    g_mem.Write(kCam0 + 0x00u, 0u, 1);        // 3rd-person camera
    step_ac_input(0x00109E08u);               // kRaSingleMain
    EXPECT(g_mouse_captured);
    EXPECT(map_key('X') == 0u);
    EXPECT(map_key('C') == 0u);
    EXPECT(map_key(VK_SPACE) == 0u);
    EXPECT(map_key('M') == Bit(kSelect));
    EXPECT(map_key(VK_ESCAPE) == Bit(kStart));

    // Post-battle defeat (mission_state=5): F_001083B0 keeps calling F_0013E6D8
    // via F_00109CF8 while post-battle prompt polls raw Cross/Circle/Select.
    g_mem.Write(kGameState + 0x11Du, 5u, 1);  // mission_state = post-battle
    g_mem.Write(kAc0 + 0x04u, 0u, 4);         // AP = 0 (defeated)
    step_ac_input(0x00109E08u);
    EXPECT(!g_mouse_captured);
    EXPECT(map_key('X') == Bit(kCross));
    EXPECT(map_key(VK_SPACE) == Bit(kCross));
    EXPECT(map_key('C') == Bit(kCircle));
    EXPECT(map_key(VK_ESCAPE) == Bit(kCircle));
    EXPECT(map_key(VK_BACK) == Bit(kSelect));

    // Repeated frames in mission_state=5 must stay in menu mode (no relapse).
    step_ac_input(0x00109E08u);
    EXPECT(map_key('X') == Bit(kCross));
    EXPECT(map_key('C') == Bit(kCircle));

    // 2P Splitscreen VS post-battle prompt (game_mode=3, kRaVsMain, state=5).
    g_mem.Write(kGameState + 0x132u, 3u, 1);  // 2P VS
    g_mem.Write(kGameState + 0x11Du, 5u, 1);  // post-battle prompt
    step_ac_input(0x00109F90u);               // kRaVsMain
    EXPECT(map_key('X') == Bit(kCross));
    EXPECT(map_key('C') == Bit(kCircle));
    EXPECT(map_key(VK_BACK) == Bit(kSelect));

    // Retrying the battle transitions through state 3 (fade out) back to
    // state 0 (live), restoring mission keyboard mode immediately.
    g_mem.Write(kGameState + 0x132u, 2u, 1);
    g_mem.Write(kGameState + 0x11Du, 3u, 1);
    step_ac_input(0x00109E08u);
    EXPECT(map_key('X') == Bit(kCross));

    g_mem.Write(kGameState + 0x11Du, 0u, 1);
    g_mem.Write(kAc0 + 0x04u, 5000u, 4);
    step_ac_input(0x00109E08u);
    EXPECT(g_mouse_captured);
    EXPECT(map_key('X') == 0u);
    EXPECT(map_key('C') == 0u);
    EXPECT(map_key('M') == Bit(kSelect));

    // i.Link Co-op (game_mode=5) must release mouse capture and ignore KBM gameplay.
    g_mem.Write(kGameState + 0x132u, 5u, 1);
    step_ac_input(0x00109E08u);
    EXPECT(!g_mouse_captured);

    // 2P Splitscreen Co-op (game_mode=4, kRaVsMain) captures mouse for live P0.
    g_mem.Write(kGameState + 0x132u, 4u, 1);
    step_ac_input(0x00109F90u);
    EXPECT(g_mouse_captured);

    // F9 PC Settings Panel open must immediately release mouse capture.
    g_pc_menu_open = true;
    step_ac_input(0x00109F90u);
    EXPECT(!g_mouse_captured);
    g_pc_menu_open = false;

    // In-mission cutscenes (mission_state=0, input_locked=1) keep mission
    // keyboard mode so Esc still emits Start (cutscene skip) and releases mouse.
    g_mem.Write(kGameState + 0x132u, 0u, 1);  // Mission
    g_mem.Write(kGameState + 0x11Cu, 1u, 1);  // input_locked = 1
    g_mem.Write(kGameState + 0x11Du, 0u, 1);  // live cutscene
    step_ac_input(0x00109E08u);
    EXPECT(!g_mouse_captured);
    EXPECT(map_key(VK_ESCAPE) == Bit(kStart));
    EXPECT(map_key('X') == 0u);
}

void TestPauseMenuSelectAndAbortKeys() {
    using namespace ps2host::bindings;
    const Table menu = ac2::DefaultMenuKeys();
    Table play = ac2::DefaultGameplayKeys();

    auto map_pause = [&](int vk) -> u16 {
        g_keys_down.clear();
        g_keys_down.insert(vk);
        const u16 mask = ac2::MapNativeKeyboardMenu(
            menu, play, /*in_mission=*/false, /*in_pause=*/true, /*in_map=*/false,
            [](int key) { return g_keys_down.count(key) != 0; });
        g_keys_down.clear();
        return mask;
    };

    // Pause screen: both gameplay Select (M) and menu Select (Backspace) emit
    // Select to trigger abort; Esc/Enter resume, X/Space confirm, C/Esc cancel.
    EXPECT(map_pause('M') == Bit(kSelect));
    EXPECT(map_pause(VK_BACK) == Bit(kSelect));
    EXPECT(map_pause(VK_ESCAPE) == u16(Bit(kStart) | Bit(kCircle)));
    EXPECT(map_pause(VK_RETURN) == Bit(kStart));
    EXPECT(map_pause('X') == Bit(kCross));
    EXPECT(map_pause(VK_SPACE) == Bit(kCross));
    EXPECT(map_pause('C') == Bit(kCircle));

    // Rebound gameplay Select key is honored in the pause menu as well.
    play.physical[kSelect] = 'N';
    EXPECT(map_pause('N') == Bit(kSelect));
    EXPECT(map_pause('M') == 0u);
    EXPECT(map_pause(VK_BACK) == Bit(kSelect));

    // End-to-end through PauseMenuOverride (F_00103ED8): releases mouse capture
    // and maps M, Backspace, X, Space, C, and Esc while inside the pause loop.
    ac2::RegisterControlOverrides();
    auto it_pause = g_overrides.find(0x00103ED8u);
    EXPECT(it_pause != g_overrides.end());
    EXPECT(g_keyboard_mapper != nullptr);
    if (it_pause == g_overrides.end() || !g_keyboard_mapper) return;

    static bool checked_inside_pause = false;
    checked_inside_pause = false;
    g_on_f00103ed8 = [] {
        checked_inside_pause = true;
        EXPECT(!g_mouse_captured);
        auto map_live = [](int vk) -> u16 {
            g_keys_down.clear();
            g_keys_down.insert(vk);
            const u16 mask = g_keyboard_mapper();
            g_keys_down.clear();
            return mask;
        };
        EXPECT(map_live('M') == Bit(kSelect));
        EXPECT(map_live(VK_BACK) == Bit(kSelect));
        EXPECT(map_live('X') == Bit(kCross));
        EXPECT(map_live(VK_SPACE) == Bit(kCross));
        EXPECT(map_live('C') == Bit(kCircle));
        EXPECT(map_live(VK_ESCAPE) == u16(Bit(kStart) | Bit(kCircle)));
    };
    lifted::Context c{};
    it_pause->second(c);
    g_on_f00103ed8 = nullptr;
    EXPECT(checked_inside_pause);

    // MapScreenOverride (F_00103830) also releases mouse capture and maps Esc.
    auto it_map = g_overrides.find(0x00103830u);
    EXPECT(it_map != g_overrides.end());
    if (it_map != g_overrides.end()) {
        static bool checked_inside_map = false;
        checked_inside_map = false;
        g_on_f00103830 = [] {
            checked_inside_map = true;
            EXPECT(!g_mouse_captured);
            g_keys_down.clear();
            g_keys_down.insert(VK_ESCAPE);
            EXPECT(g_keyboard_mapper() == u16(Bit(kSelect) | Bit(kCircle)));
            g_keys_down.clear();
        };
        it_map->second(c);
        g_on_f00103830 = nullptr;
        EXPECT(checked_inside_map);
    }
}

void TestLimiterReleaseKeyboardBinding() {
    using namespace ps2host::bindings;
    const Table defaults = ac2::DefaultGameplayKeys();
    EXPECT(defaults.physical[kR1] == 'X');

    // Every bound default gameplay key must be unique (no accidental collisions).
    std::set<int> seen;
    for (int i = 0; i < kInputs; ++i) {
        if (defaults.physical[i] != 0) {
            EXPECT(seen.insert(defaults.physical[i]).second);
        }
    }

    auto map_play = [&](const Table& keys, const ac2::ActionMasks& actions, int vk) -> u16 {
        g_keys_down.clear();
        if (vk != 0) g_keys_down.insert(vk);
        const u16 mask = ac2::MapNativeKeyboardGameplay(
            keys, actions, [](int key) { return g_keys_down.count(key) != 0; });
        g_keys_down.clear();
        return mask;
    };

    // Default PS2 ActionMasks: strafe_left = L1, strafe_right = R1,
    // look_up = R2, look_down = L2, over_boost = R3.
    // AC2:AA's F_00147DA8 requires all four shoulder actions held plus the
    // Over Boost rising edge (unlike AC2, which only checked look_up + look_down).
    ac2::ActionMasks ps2_default{};
    ps2_default.strafe_left = Bit(kL1);
    ps2_default.strafe_right = Bit(kR1);
    ps2_default.look_up = Bit(kR2);
    ps2_default.look_down = Bit(kL2);
    ps2_default.over_boost = Bit(kR3);

    const u16 kDefaultLimiter = u16(Bit(kL1) | Bit(kR1) | Bit(kR2) | Bit(kL2) | Bit(kR3));
    EXPECT(map_play(defaults, ps2_default, 'X') == kDefaultLimiter);
    EXPECT(map_play(defaults, ps2_default, VK_LSHIFT) == Bit(kR3));
    EXPECT(map_play(defaults, ps2_default, 'C') == u16(Bit(kR2) | Bit(kL2)));

    // Custom in-game AC2:AA Key Config ActionMasks are honored automatically.
    ac2::ActionMasks custom{};
    custom.strafe_left = Bit(kLeft);
    custom.strafe_right = Bit(kRight);
    custom.look_up = Bit(kTriangle);
    custom.look_down = Bit(kCross);
    custom.over_boost = Bit(kL1);
    EXPECT(map_play(defaults, custom, 'X') == u16(Bit(kLeft) | Bit(kRight) | Bit(kTriangle) | Bit(kCross) | Bit(kL1)));

    // Rebinding play.r1 moves Limiter Release to the new key; unbinding clears it.
    Table rebound = defaults;
    rebound.physical[kR1] = 'G';
    EXPECT(map_play(rebound, ps2_default, 'G') == kDefaultLimiter);
    EXPECT(map_play(rebound, ps2_default, 'X') == 0u);

    rebound.physical[kR1] = 0;
    EXPECT(map_play(rebound, ps2_default, 'X') == 0u);
    EXPECT(map_play(rebound, ps2_default, 'G') == 0u);

    // End-to-end through AcInputUpdateOverride (F_0013E6D8): holding X in live
    // gameplay passes strafe_left | strafe_right | look_up | look_down | over_boost
    // into F_0013E6D8 while Ac2KeyboardMapper keeps X silent during live mission
    // mode and restores X as menu Cross once mission_state enters post-battle (5).
    ac2::RegisterControlOverrides();
    ac2::ReloadPlayKeys();
    auto it_input = g_overrides.find(0x0013E6D8u);
    EXPECT(it_input != g_overrides.end());
    EXPECT(g_keyboard_mapper != nullptr);
    if (it_input == g_overrides.end() || !g_keyboard_mapper) return;

    constexpr u32 kAc0 = 0x00306F40u;
    constexpr u32 kCam0 = 0x002FC800u;
    constexpr u32 kGameState = 0x002FD2F0u;

    g_mem.Write(kGameState + 0x132u, 0u, 1);  // Mission
    g_mem.Write(kGameState + 0x11Cu, 0u, 1);  // input_locked = 0
    g_mem.Write(kGameState + 0x11Du, 0u, 1);  // mission_state = live
    g_mem.Write(kAc0 + 0x04u, 5000u, 4);      // AP > 0
    g_mem.Write(kCam0 + 0x00u, 0u, 1);        // 3rd-person camera
    g_mem.Write(kAc0 + 0x730u + 0x10u, Bit(kL1), 2);  // strafe_left
    g_mem.Write(kAc0 + 0x730u + 0x12u, Bit(kR1), 2);  // strafe_right
    g_mem.Write(kAc0 + 0x730u + 0x14u, Bit(kR2), 2);  // look_up
    g_mem.Write(kAc0 + 0x730u + 0x16u, Bit(kL2), 2);  // look_down
    g_mem.Write(kAc0 + 0x730u + 0x1Au, Bit(kR3), 2);  // over_boost

    ++g_frame;
    g_keys_down.clear();
    g_keys_down.insert('X');
    g_last_f0013e6d8_buttons = 0;
    lifted::Context c{};
    c.r[4] = 0u;
    c.r[5] = 0u;
    c.r[31] = 0x00109E08u;  // kRaSingleMain
    it_input->second(c);
    EXPECT(g_last_f0013e6d8_buttons == kDefaultLimiter);
    EXPECT(g_keyboard_mapper() == 0u);

    // Post-battle prompt: X reverts cleanly to menu Cross.
    g_mem.Write(kGameState + 0x11Du, 5u, 1);
    ++g_frame;
    it_input->second(c);
    EXPECT(g_keyboard_mapper() == Bit(kCross));
    g_keys_down.clear();
}

void TestModernTwinStickAndLeftStickDpadStrip() {
    using namespace ps2host::bindings;
    ac2::RegisterControlOverrides();
    auto it_input = g_overrides.find(0x0013E6D8u);
    EXPECT(it_input != g_overrides.end());
    EXPECT(g_controller_filter != nullptr);
    if (it_input == g_overrides.end() || !g_controller_filter) return;

    constexpr u32 kAcBase = 0x00306F40u;
    constexpr u32 kAcStride = 0x3CA0u;
    constexpr u32 kCamBase = 0x002FC800u;
    constexpr u32 kCamStride = 0x100u;
    constexpr u32 kGameState = 0x002FD2F0u;

    auto write_default_masks = [&](u32 player) {
        const u32 base = kAcBase + player * kAcStride + 0x730u;
        g_mem.Write(base + 0x00u, Bit(kUp), 2);        // forward
        g_mem.Write(base + 0x02u, Bit(kDown), 2);      // back
        g_mem.Write(base + 0x04u, Bit(kLeft), 2);      // turn_left
        g_mem.Write(base + 0x06u, Bit(kRight), 2);     // turn_right
        g_mem.Write(base + 0x08u, Bit(kTriangle), 2);  // change_weapon
        g_mem.Write(base + 0x0Au, Bit(kCross), 2);     // boost
        g_mem.Write(base + 0x0Cu, Bit(kSquare), 2);    // fire_weapon
        g_mem.Write(base + 0x0Eu, Bit(kCircle), 2);    // event_blade
        g_mem.Write(base + 0x10u, Bit(kL1), 2);        // strafe_left
        g_mem.Write(base + 0x12u, Bit(kR1), 2);        // strafe_right
        g_mem.Write(base + 0x14u, Bit(kR2), 2);        // look_up
        g_mem.Write(base + 0x16u, Bit(kL2), 2);        // look_down
        g_mem.Write(base + 0x18u, Bit(kL3), 2);        // extension
        g_mem.Write(base + 0x1Au, Bit(kR3), 2);        // over_boost
    };

    for (u32 p = 0; p < 2; ++p) {
        g_mem.Write(kAcBase + p * kAcStride + 0x04u, 5000u, 4);
        g_mem.Write(kCamBase + p * kCamStride + 0x00u, 0u, 1);
        write_default_masks(p);
    }
    g_mem.Write(kGameState + 0x132u, 0u, 1);  // Mission
    g_mem.Write(kGameState + 0x11Cu, 0u, 1);  // input_locked = 0
    g_mem.Write(kGameState + 0x11Du, 0u, 1);  // mission_state = live

    auto send_pad = [&](u32 player, u32 ra, ps2host::HostPadState pad) -> u16 {
        ++g_frame;
        pad.port = u8(player);
        g_controller_filter(&pad);
        // Simulate AC2:AA's F_001089F8 / F_001099C8 synthesizing D-pad bits
        // from the left analog stick before calling F_0013E6D8.
        const u16 incoming = u16(pad.buttons | ac2::SynthesizedLeftStickDpad(pad));
        g_last_f0013e6d8_buttons = 0;
        lifted::Context c{};
        c.r[4] = player;
        c.r[5] = incoming;
        c.r[31] = ra;
        it_input->second(c);
        return g_last_f0013e6d8_buttons;
    };

    // Classic layout: left stick left stays D-pad Left (turn_left), untouched.
    ps2host::SetSetting("controller_layout", "classic");
    ps2host::SetSettingOn("invert_look_y", false);
    {
        ps2host::HostPadState pad{};
        pad.sticks[2] = 0x00;  // LS left
        EXPECT(send_pad(0, 0x00109E08u, pad) == Bit(kLeft));
    }

    // Modern layout: left stick left MUST strip F_001089F8's synthesized D-pad
    // Left (turn_left) and emit ONLY strafe_left (L1).
    ps2host::SetSetting("controller_layout", "modern");
    {
        ps2host::HostPadState pad{};
        pad.sticks[2] = 0x00;  // LS left
        EXPECT(send_pad(0, 0x00109E08u, pad) == Bit(kL1));

        pad = ps2host::HostPadState{};
        pad.sticks[2] = 0xFF;  // LS right -> strafe_right (R1), no turn_right
        EXPECT(send_pad(0, 0x00109E08u, pad) == Bit(kR1));

        pad = ps2host::HostPadState{};
        pad.sticks[3] = 0x00;  // LS up -> forward (Up)
        EXPECT(send_pad(0, 0x00109E08u, pad) == Bit(kUp));

        pad = ps2host::HostPadState{};
        pad.sticks[0] = 0xFF;  // RS right -> turn_right (Right)
        pad.sticks[1] = 0x00;  // RS up -> look_up (R2)
        EXPECT(send_pad(0, 0x00109E08u, pad) == u16(Bit(kRight) | Bit(kR2)));

        // Invert Look Y flips right stick vertical look.
        ps2host::SetSettingOn("invert_look_y", true);
        EXPECT(send_pad(0, 0x00109E08u, pad) == u16(Bit(kRight) | Bit(kL2)));
        ps2host::SetSettingOn("invert_look_y", false);

        // Triggers & shoulders: R2=fire (Square), L2=blade (Circle),
        // R1=swap (Triangle), L1=extension (L3), L3=overboost (R3), R3=center (R2|L2).
        pad = ps2host::HostPadState{};
        pad.r2 = 255;
        EXPECT(send_pad(0, 0x00109E08u, pad) == Bit(kSquare));

        pad = ps2host::HostPadState{};
        pad.l2 = 255;
        EXPECT(send_pad(0, 0x00109E08u, pad) == Bit(kCircle));

        pad = ps2host::HostPadState{};
        pad.buttons = Bit(kR3);
        EXPECT(send_pad(0, 0x00109E08u, pad) == u16(Bit(kR2) | Bit(kL2)));
    }

    // 2P Splitscreen Co-op (game_mode=4) and 2P VS (game_mode=3): Player 1 gets
    // Modern twin-stick translation; 1P VS COM (game_mode=2) leaves AI P1 alone.
    {
        ps2host::HostPadState pad{};
        pad.sticks[2] = 0x00;  // LS left -> strafe_left (L1) for human P1
        g_mem.Write(kGameState + 0x132u, 4u, 1);  // 2P Co-op
        EXPECT(send_pad(1, 0x00109F90u, pad) == Bit(kL1));

        g_mem.Write(kGameState + 0x132u, 3u, 1);  // 2P VS
        EXPECT(send_pad(1, 0x00109F90u, pad) == Bit(kL1));

        g_mem.Write(kGameState + 0x132u, 2u, 1);  // 1P VS COM (P1 is AI)
        EXPECT(send_pad(1, 0x00109E08u, pad) == Bit(kLeft));
    }

    // Replay playback call sites (0x00109DCC, 0x00109DF0, 0x00109F5C) pass through.
    {
        g_mem.Write(kGameState + 0x132u, 0u, 1);
        ps2host::HostPadState pad{};
        pad.sticks[2] = 0x00;
        EXPECT(send_pad(0, 0x00109DCCu, pad) == Bit(kLeft));
        EXPECT(send_pad(0, 0x00109F5Cu, pad) == Bit(kLeft));
    }

    ps2host::SetSetting("controller_layout", "classic");
}

void TestControllerLayoutsAndClassicAnalog() {
    using namespace ps2host::bindings;

    // Custom in-game AC2:AA Key Assign (Phobos issue #77): Boost moved to L2
    // (swapped with Look Down on Cross), with all other actions distinct.
    ac2::ActionMasks custom{};
    custom.forward = Bit(kUp);
    custom.back = Bit(kDown);
    custom.turn_left = Bit(kLeft);
    custom.turn_right = Bit(kRight);
    custom.change_weapon = Bit(kTriangle);
    custom.boost = Bit(kL2);
    custom.fire_weapon = Bit(kSquare);
    custom.event_blade = Bit(kCircle);
    custom.strafe_left = Bit(kL1);
    custom.strafe_right = Bit(kR1);
    custom.look_up = Bit(kR2);
    custom.look_down = Bit(kCross);
    custom.extension = Bit(kL3);
    custom.over_boost = Bit(kR3);

    // MapControllerSticks: centered and within deadzone emit nothing.
    ps2host::HostPadState pad{};
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == 0u);
    pad.sticks[0] = 0x80 + 0x1C;
    pad.sticks[1] = 0x80 - 0x1C;
    pad.sticks[2] = 0x80 - 0x1C;
    pad.sticks[3] = 0x80 + 0x1C;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == 0u);

    // Left stick drives forward/back/strafe, right stick turn/look via live ActionMasks.
    pad = ps2host::HostPadState{};
    pad.sticks[3] = 0x00;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == custom.forward);
    pad.sticks[3] = 0xFF;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == custom.back);
    pad.sticks[3] = 0x80;
    pad.sticks[2] = 0x00;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == custom.strafe_left);
    pad.sticks[2] = 0xFF;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == custom.strafe_right);
    pad = ps2host::HostPadState{};
    pad.sticks[0] = 0x00;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == custom.turn_left);
    pad.sticks[0] = 0xFF;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == custom.turn_right);
    pad.sticks[0] = 0x80;
    pad.sticks[1] = 0x00;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == custom.look_up);
    EXPECT(ac2::MapControllerSticks(pad, custom, true) == custom.look_down);
    pad.sticks[1] = 0xFF;
    EXPECT(ac2::MapControllerSticks(pad, custom, false) == custom.look_down);
    EXPECT(ac2::MapControllerSticks(pad, custom, true) == custom.look_up);

    // MapModernController combines stick mapping with AC6 button defaults.
    pad = ps2host::HostPadState{};
    pad.sticks[3] = 0x00;
    pad.buttons = Bit(kL2);
    pad.l2 = 255;
    EXPECT(ac2::MapModernController(pad, custom, false) == u16(custom.forward | custom.event_blade));

    g_port_options.clear();
    ac2::RegisterControlOverrides();
    auto it_input = g_overrides.find(0x0013E6D8u);
    EXPECT(it_input != g_overrides.end());
    EXPECT(g_controller_filter != nullptr);
    if (it_input == g_overrides.end() || !g_controller_filter) return;

    // F9 PortOption exposes CLASSIC / CLASSIC + ANALOG / MODERN.
    const ps2host::PortOption* layout_opt = nullptr;
    for (const auto& opt : g_port_options) {
        if (opt.name == "CONTROLLER LAYOUT") layout_opt = &opt;
    }
    EXPECT(layout_opt != nullptr);
    if (layout_opt) {
        EXPECT(layout_opt->values.size() == 3u);
        layout_opt->set(0);
        EXPECT(g_settings["controller_layout"] == "classic");
        EXPECT(layout_opt->now() == 0);
        layout_opt->set(1);
        EXPECT(g_settings["controller_layout"] == "classic_analog");
        EXPECT(layout_opt->now() == 1);
        layout_opt->set(2);
        EXPECT(g_settings["controller_layout"] == "modern");
        EXPECT(layout_opt->now() == 2);
    }

    constexpr u32 kAcBase = 0x00306F40u;
    constexpr u32 kAcStride = 0x3CA0u;
    constexpr u32 kCamBase = 0x002FC800u;
    constexpr u32 kCamStride = 0x100u;
    constexpr u32 kGameState = 0x002FD2F0u;

    auto write_actions = [&](u32 player, const ac2::ActionMasks& a) {
        const u32 base = kAcBase + player * kAcStride + 0x730u;
        g_mem.Write(base + 0x00u, a.forward, 2);
        g_mem.Write(base + 0x02u, a.back, 2);
        g_mem.Write(base + 0x04u, a.turn_left, 2);
        g_mem.Write(base + 0x06u, a.turn_right, 2);
        g_mem.Write(base + 0x08u, a.change_weapon, 2);
        g_mem.Write(base + 0x0Au, a.boost, 2);
        g_mem.Write(base + 0x0Cu, a.fire_weapon, 2);
        g_mem.Write(base + 0x0Eu, a.event_blade, 2);
        g_mem.Write(base + 0x10u, a.strafe_left, 2);
        g_mem.Write(base + 0x12u, a.strafe_right, 2);
        g_mem.Write(base + 0x14u, a.look_up, 2);
        g_mem.Write(base + 0x16u, a.look_down, 2);
        g_mem.Write(base + 0x18u, a.extension, 2);
        g_mem.Write(base + 0x1Au, a.over_boost, 2);
    };

    for (u32 p = 0; p < 2; ++p) {
        g_mem.Write(kAcBase + p * kAcStride + 0x04u, 5000u, 4);
        g_mem.Write(kCamBase + p * kCamStride + 0x00u, 0u, 1);
        write_actions(p, custom);
    }
    g_mem.Write(kGameState + 0x132u, 0u, 1);  // Mission
    g_mem.Write(kGameState + 0x11Cu, 0u, 1);  // input_locked = 0
    g_mem.Write(kGameState + 0x11Du, 0u, 1);  // mission_state = live

    auto send_pad = [&](u32 player, u32 ra, ps2host::HostPadState p) -> u16 {
        ++g_frame;
        p.port = u8(player);
        g_controller_filter(&p);
        // Simulate F_001089F8 / F_001099C8 synthesizing D-pad from the left stick.
        const u16 incoming = u16(p.buttons | ac2::SynthesizedLeftStickDpad(p));
        g_keys_down.clear();
        g_last_f0013e6d8_buttons = 0;
        lifted::Context c{};
        c.r[4] = player;
        c.r[5] = incoming;
        c.r[31] = ra;
        it_input->second(c);
        return g_last_f0013e6d8_buttons;
    };

    // Hold L2 (rebound to Boost) with Left Stick Up and Right Stick Right + Up.
    ps2host::HostPadState combo{};
    combo.buttons = Bit(kL2);
    combo.l2 = 255;
    combo.sticks[3] = 0x00;
    combo.sticks[0] = 0xFF;
    combo.sticks[1] = 0x00;

    // Classic: raw L2 and AC2:AA's own left-stick D-pad pass through; right stick ignored.
    ps2host::SetSetting("controller_layout", "classic");
    ps2host::SetSettingOn("invert_look_y", false);
    EXPECT(send_pad(0, 0x00109E08u, combo) == u16(Bit(kL2) | Bit(kUp)));

    // Classic + Analog: raw L2 (Boost) stays intact AND sticks drive forward +
    // turn_right + look_up using the custom ActionMasks.
    ps2host::SetSetting("controller_layout", "classic_analog");
    EXPECT(send_pad(0, 0x00109E08u, combo) == u16(Bit(kL2) | custom.forward | custom.turn_right | custom.look_up));
    ps2host::SetSettingOn("invert_look_y", true);
    EXPECT(send_pad(0, 0x00109E08u, combo) == u16(Bit(kL2) | custom.forward | custom.turn_right | custom.look_down));
    ps2host::SetSettingOn("invert_look_y", false);

    // Classic + Analog strips the synthesized D-pad Left (turn_left) so left
    // stick left only strafes, but keeps a physical D-pad Left press.
    {
        ps2host::HostPadState ls_left{};
        ls_left.sticks[2] = 0x00;
        EXPECT(send_pad(0, 0x00109E08u, ls_left) == custom.strafe_left);
        ls_left.buttons = Bit(kLeft);
        EXPECT(send_pad(0, 0x00109E08u, ls_left) == u16(Bit(kLeft) | custom.strafe_left));
    }

    // Modern: replaces L2 with AC6 blade/event (ignoring Key Assign) and maps sticks.
    ps2host::SetSetting("controller_layout", "modern");
    EXPECT(send_pad(0, 0x00109E08u, combo) ==
           u16(custom.event_blade | custom.forward | custom.turn_right | custom.look_up));

    // 2P Splitscreen Co-op (4) and VS (3): Player 1 gets Classic + Analog with
    // P1's own ActionMasks; 1P VS COM (2) leaves AI P1 alone.
    ps2host::SetSetting("controller_layout", "classic_analog");
    g_mem.Write(kGameState + 0x132u, 4u, 1);
    EXPECT(send_pad(1, 0x00109F90u, combo) == u16(Bit(kL2) | custom.forward | custom.turn_right | custom.look_up));
    g_mem.Write(kGameState + 0x132u, 3u, 1);
    EXPECT(send_pad(1, 0x00109F90u, combo) == u16(Bit(kL2) | custom.forward | custom.turn_right | custom.look_up));
    g_mem.Write(kGameState + 0x132u, 2u, 1);
    EXPECT(send_pad(1, 0x00109E08u, combo) == u16(Bit(kL2) | Bit(kUp)));

    g_mem.Write(kGameState + 0x132u, 0u, 1);
    ps2host::SetSetting("controller_layout", "classic");
}

void TestMouseButtonsWheelAndInvertY() {
    using namespace ps2host::bindings;
    ac2::ActionMasks a{};
    a.fire_weapon = Bit(kSquare);
    a.event_blade = Bit(kCircle);
    a.change_weapon = Bit(kTriangle);
    a.look_up = Bit(kR2);
    a.look_down = Bit(kL2);

    ac2::MouseWheelState wheel{};
    EXPECT(ac2::MapNativeMouseButtons(1u, 0.0f, wheel, a) == Bit(kSquare));              // LMB = fire
    EXPECT(ac2::MapNativeMouseButtons(4u, 0.0f, wheel, a) == Bit(kCircle));              // RMB = blade/event
    EXPECT(ac2::MapNativeMouseButtons(2u, 0.0f, wheel, a) == u16(Bit(kR2) | Bit(kL2)));  // MMB = center camera

    // Wheel swap: 2 notches pulse on frame 1, off frame 2 (rising-edge gap), on frame 3.
    EXPECT(ac2::MapNativeMouseButtons(0u, 2.0f, wheel, a) == Bit(kTriangle));
    EXPECT(ac2::MapNativeMouseButtons(0u, 0.0f, wheel, a) == 0u);
    EXPECT(ac2::MapNativeMouseButtons(0u, 0.0f, wheel, a) == Bit(kTriangle));
    EXPECT(ac2::MapNativeMouseButtons(0u, 0.0f, wheel, a) == 0u);

    // Mouse look sensitivity & invert Y.
    const float rad100 = ac2::MouseRadiansPerPixel(100);
    const float rad200 = ac2::MouseRadiansPerPixel(200);
    EXPECT(std::fabs(rad200 - 2.0f * rad100) < 1e-6f);
    const auto normal = ac2::ApplyMouseLookDelta(0.0f, 0.0f, -1.1781f, 1.1781f, 10.0f, -10.0f, rad100, false);
    const auto inverted = ac2::ApplyMouseLookDelta(0.0f, 0.0f, -1.1781f, 1.1781f, 10.0f, -10.0f, rad100, true);
    EXPECT(normal.dpitch > 0.0f);
    EXPECT(inverted.dpitch < 0.0f);
    EXPECT(std::fabs(normal.dpitch + inverted.dpitch) < 1e-6f);
}

void TestMouseCapturePersistsAcrossUnlockedNonStepFrames() {
    ac2::RegisterControlOverrides();
    g_focused = true;
    g_pc_menu_open = false;
    ps2host::SetSetting("mouse_look", "on");

    // Set up controllable Player 0 in mission mode.
    g_mem.Write(0x002FD2F0u + 0x11Cu, 0u, 1);  // input_locked = 0
    g_mem.Write(0x002FD2F0u + 0x11Du, 0u, 1);  // mission_state = 0
    g_mem.Write(0x002FD2F0u + 0x132u, 0u, 1);  // game_mode = 0 (Mission)
    g_mem.Write(0x00306F40u + 0x04u, 5000u, 4);
    g_mem.Write(0x002FC800u + 0x00u, 0u, 1);

    ps2host::g_high_fps_active = true;
    ps2host::g_high_fps_unlocked = true;
    g_frame = 200;

    lifted::Context c{};
    c.r[4] = 0;
    c.r[5] = 0;
    c.r[31] = 0x00109E08u;  // kRaSingleMain
    g_overrides.at(0x0013E6D8u)(c);
    EXPECT(g_mouse_captured);

    // Simulate 8 non-step display blanks (~480 FPS) between 60 Hz steps:
    // Ac2KeyboardMapper() must keep mouse capture active rather than dropping
    // capture and resetting warmup every step.
    for (int i = 1; i <= 8; ++i) {
        g_frame = 200 + u64(i);
        g_keyboard_mapper();
        EXPECT(g_mouse_captured);
    }

    ps2host::g_high_fps_active = false;
    ps2host::g_high_fps_unlocked = false;
}

}  // namespace

int main() {
    TestShouldResetStateTimer();
    TestMouseCameraPreservesActiveStateTimer();
    TestMouseFreeCamera();
    TestShouldUseMissionKeyboardMode();
    TestArenaDefeatEnablesMenuKeys();
    TestPauseMenuSelectAndAbortKeys();
    TestLimiterReleaseKeyboardBinding();
    TestModernTwinStickAndLeftStickDpadStrip();
    TestControllerLayoutsAndClassicAnalog();
    TestMouseButtonsWheelAndInvertY();
    TestMouseCapturePersistsAcrossUnlockedNonStepFrames();
    if (g_failures != 0) {
        std::fprintf(stderr, "FAILED: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("PASS: test_controls\n");
    return 0;
}
