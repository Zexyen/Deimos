# Armored Core 2: Another Age: findings

Initial binary and disc inspection for **Deimos** (*Armored Core 2: Another Age*, PS2, NTSC-U, `SLUS-20249`).

## Disc and executable

- **Disc image:** `Armored Core 2 - Another Age (USA).iso` (3,785,588,736 bytes, CRC32 `bd992f5c`)
- **`SYSTEM.CNF`:**
  - `BOOT2 = cdrom0:\SLUS_202.49;1`
  - `VER = 4.00`
  - `VMODE = NTSC`
- **Main ELF (`SLUS_202.49`):**
  - Size: 4,055,984 bytes
  - SHA-256: `9eff4b0d6adc9d7a937707c26d25ff9aefe7918220747ce79dce8bbd452c1f33`
  - Entry point: `0x00100008`
  - Single `PT_LOAD` segment: `vaddr = 0x00100000`, `filesz = 0x3D9EE4`, `memsz = 0x1C58530` (ends at `0x01D58530`)
  - Scratch / stack layout in `game.json`: `scratch = 0x01D90000`, `stack_top = 0x01F00000`
- **Data archive:** `AC25DATA.BIN` (1,143,963,648 bytes), `ADPCM/BRIEF.VVV`, `ADPCM/BRIEFE.VVV`, `ADS/ADS0000.ADX`..`ADS0031.ADX`, `MOVIE/`
- **Boot & SDK:** Uses PS2 SDK 2.1 original BIOS alarm syscalls (`0x18` `SetAlarm`, `0x19` `ReleaseAlarm`, `-0x1E` `iSetAlarm`, `-0x1F` `iReleaseAlarm` rather than later `libkernl` `0xFC`-`0xFF`), SDK 2.1 synchronous `fileio` (`0x80000001` `open` puts `flags` at `+0x00`, `mode` at `+0x04`, `path` at `+0x08`, and `read` passes a `ReadData*` at `+0x0C`), and 64-byte DMA block alignment on `sceSdVoiceTrans` return values (`(size + 63) & ~63`, verified in `IOP/LIBSD.IRX` and checked strictly by `F_002AE0A0` when loading SE/BGM banks). With these wired in `ps2-port-engine`, `SLUS_202.49` lifts 5,227 / 5,231 functions (4 refused: 2 unmodelled `cfc2`, 1 `vsqi.xyzw`, 1 `vlqi.xyzw`), discovers 18 VU programs, opens `MOVIE\OPENING.PSS` and `MOVIE\TITLE.PSS`, and enters the menus and missions with full audio.
- **Audio stack (`FSIOPSND` `0x1010`, `FSIOPAPM` `0x1234`, `SDRDRV` `0x80000701`):** AC2:AA's `FSIOPSND.IRX` drives its 240 Hz sequencer/synth tick with a 32-bit `TC_SYSCLOCK` hard timer (`SetTimerHandler` at `USec2SysClock(4167)` = exact 4,167 µs rather than AC2's 66 HBLANK lines), adds five RPCs beyond AC2 (`0x0110` `fsSnd_GetHdAdsr`, `0x0120` `fsSnd_SetHdAdsr`, `0x1090` `sceHSyn_GetChStat`, `0x1100` `sceHSyn_MSGetVoiceStateByID`, `0x2080` relative tempo via `sceMidi_MidiGetAbsoluteTempo`/`sceMidi_MidiSetRelativeTempo`), initializes both Core 0 (`0x1DFFFF`, `MMIX 0x0FC0`) and Core 1 (`0x1FFFFF`, `MMIX 0x0FCC`), and uses `0x0FFC`/`0x0FCC` for `0x3080`. Mission briefing voices use `FSIOPAPM.IRX` (`0x1234`) streaming mono 44.1 kHz `VAGp` ADPCM clips from `ADPCM/BRIEF*.VVV`. `ADS/ADS0000.ADX`..`ADS0031.ADX` use Sony `SShd`/`SSbd` 48 kHz stereo PCM identical to AC2.

## FMV player & `libmpeg` (`SLUS_202.49`)

- **FMV GIF field kick & vblank handler:**
  - `0x002A5868`: GIF DMA channel 2 kick (`D2_TADR = a0 & 0x0FFFFFFF`, `D2_CHCR = 0x105`)
  - `0x002A5898`: FMV vblank handler (reads `GS_CSR` field bit, kicks even field at `s0 + 0x1AB40` from `0x002A5954` with return `0x002A595C`, and odd field at `s0 + 0x40` from `0x002A5990` with return `0x002A5998`)
  - `0x002A4BC8`: FMV DMA packet builder (1,120 16x16 macroblock transfers = `0x1A400` bytes; odd-field sprite UV0/UV1 sit at `+0x1A4A0` / `+0x1A4C0` with `V = 0x18..0x1C18`)
  - `0x002A4158` -> `0x002A73A0` -> `0x002C90F0`: FMV teardown terminates decoder threads, removes handlers, and calls `sceMpegDelete` (`0x002A4200` `defaultThread` exits cleanly on teardown; `0x002A7498` `videoDecFlush` returns `1` immediately when `vd+0xA8` is already `VD_STATE_ABORT` `1` or `VD_STATE_END` `3` so fast-disc FMV skips cannot deadlock spinning on a full `viBuf` at `0x002A3DA0..0x002A3DB8`)
- **Sony SDK 2.1 `libmpeg` (`PsIIlibmpeg 2100`):**
  - `0x002C8E08` `sceMpegInit`
  - `0x002C8EB0` `sceMpegCreate`
  - `0x002C90F0` `sceMpegDelete`
  - `0x002C9130` `sceMpegGetPicture`
  - `0x002C9178` `sceMpegGetPictureRAW8`
  - `0x002C9210` `sceMpegSetDecodeMode`
  - `0x002C9248` `sceMpegIsEnd`
  - `0x002C9258` `sceMpegIsRefIErr`
  - `0x002C9268` `sceMpegReset`
  - `0x002C9310` `sceMpegAddCallback`
  - (`0x002C85C8` is `sceMpegAddStrCallback`, kept lifted alongside `sceMpegDemuxPssRing` so guest PSS audio streaming to SPU2 Core 0 stays native to the game.)

## Graphics & resolution scaling (`1x`–`6x`)

- **Framebuffers & RTTs:** AC2:AA renders menus and 3D gameplay in interlaced field mode (`640x224` per field, `FBP 0x00` / `0x46`, `FBW=10`, `PSMCT32`, `ZBUF 0x8C` `PSMZ24`). During missions it uses two small RTT passes: `FBP 0x1DA` (`FBW=4`, `256x256` `PSMCT16`, `tbp 0x3B40`) for the AC's projected ground shadow silhouette, and `FBP 0x1E0` (`FBW=1`, `64x64` `PSMCT32`, `tbp 0x3C00`, with `ZBUF 0x1DE` `PSMZ24`) for the metallic AC reflection map.
- **`255`-divided 2D sprite UV convention:** FromSoftware's 2D sprite emitter divides texel extents `0..256` by `255.0` rather than `256.0`, producing `st = 256/255 = 1.00392` on 64-line title strips (`1024x64` `tbp 0x1A40`, `CLAMP=REPEAT`) and bottom-row HUD glyphs (`24/24`, `C`, `H`, `17"`), as well as `128/255`, `220/255`, and `232/255` on 1:1 HUD atlas sprites (`SMALL MISSILE`, `ARM UNIT R`, `199/`). At `1x` the last GS pixel center stays inside the sprite's intended texel span; at `>=2x`/`>=4x` sub-pixels crossed `1.0` (wrapping to row 0 under `REPEAT` and producing horizontal seams across the `ANOTHER AGE` title logo) or stepped 1 texel into the adjacent HUD atlas glyph. Fixed in `engine/gpu/src/gs_renderer.cpp` (`VulkanGsRenderer::DrawTriangles` non-target sprite range fitting) and verified across `1x`–`6x` plus live `--setting-at` / F9 Settings Panel switching.

## IOP modules

On disc under `IOP/`:
- Sound stack: `MODMIDI.IRX`, `MODHSYN.IRX`, `SDRDRV.IRX`, `FSIOPSND.IRX`, `LIBSD.IRX` (same four-module structure as Armored Core 2)
- System / I/O: `IOPRP214.IMG`, `SIO2MAN.IRX`, `PADMAN.IRX`, `MCMAN.IRX`, `MCSERV.IRX`, `USBD.IRX`
- FromSoftware & networking: `FSIOPAPM.IRX`, `FSIOPCOM.IRX`, `FSIOPUMS.IRX`, `FSIOPUSB.IRX`, `ILINK.IRX`, `ILSAMPLE.IRX`, `ILSOCK.IRX`, `INET.IRX`, `INETCTL.IRX`, `LIBNET.IRX`, `NETCNF.IRX`, `PPP.IRX`

## Porting status (from Phobos / AC2)

This repository was scaffolded from [Phobos](https://github.com/Zexyen/Phobos) (*Armored Core 2*).
The AC2-specific guest-address hooks are kept in `games/ac2aa/port/` as reference implementations and are gated behind the CMake option `DEIMOS_ENABLE_AC2_HOOKS` (default `OFF`) until their `SLUS_202.49` addresses are mapped and verified:

| Module | Status | Notes |
| --- | --- | --- |
| `launcher.cpp`, `launcher_sfx.cpp`, `github_updater.cpp`, `settings_panel.cpp` | Active | Guest-address-free native Affogato launcher, updater, and F9 settings UI |
| `ac2_save_import.cpp` | Active | Auto-discovers Armored Core 2 (Phobos) `BASLUS-20014S*`/`BASLUS-20014E*` saves & emblems (`~/.local/share/ac2/memcard`, sibling portable folders, or `ac2_save_dir`) and serves them read-only on Memory Card Slot 1 via `F_002D05B0` (`sceMcInit`) / `mcserv` (`0x80000400`) |
| `save_import.cpp` | Active | Unpacks PS2 card images (`.mcd`, `.mc2`, `.ps2`) and `.psu` files dropped into `memcard/`, called from `ac2_save_import.cpp`'s `F_002D05B0` hook. Takes `BASLUS-20249` and `BASLUS-20014` saves and emblems, slots 00 to 07, and skips slots a discovered Phobos save uses. Ported from Phobos. |
| `sound/*` (`FSIOPSND`, `FSIOPAPM`, `MODMIDI`, `MODHSYN`, `SDRDRV`, native mixer) | Active | Native host drivers for all 5 IOP sound modules (`0x1010`, `0x1234` VAGp ADPCM briefing voices, `0x80000701`); set `AC2AA_SOUND_VM=1` to fall back to IOP VM |
| `prompts.cpp` | Active | Host-side controller/keyboard prompt detection, 64×64 button prompt atlas (`54d45c3933f86c95-3501a0753e54416f-00001994`), and `SLUS_202.49` Key Assign RAM patching (`0x004988E8`, `0x004D9C10`–`0x004D9C78`) |
| `controls.cpp` (mouse look, modern twin-stick, keyboard maps) | Active | Mapped to `SLUS_202.49` (`F_0013E6D8`, `F_001448E8`, `F_00103ED8`, `F_00103830`) with AC2:AA left-stick D-pad stripping and 2P Co-op (`game_mode == 4`) support |
| `overrides.cpp` (FMV UV fix & `sceMpeg*` native video HLE) | Active | Mapped to `SLUS_202.49` (`0x002A5868` field kick, `0x002C8E08`–`0x002C9310` `libmpeg`); progressive GPU YUV420 active with shake-free IPU fallback |
| `widescreen.cpp` | Active | Arbitrary aspect ratio (Hor+ / Vert+ / custom `W:H`), 3D projection, HUD/VS layout, extended/centered menus, and FMV 4:3 pillarboxing mapped to `SLUS_202.49` |
| `high_fps.cpp` | Active | 60 / 120 / 144 / Display / Unlocked FPS in 1P mission/arena/replay loop (`F_001083B0`) with 60 Hz simulation + interpolated rendering; 60 Hz fallback in menus, Garage, FMVs, 2P VS (`F_001092E8`), and iLink/co-op (`game_mode` 1 or 5) |
| `hd_fonts.cpp` | Active | Phobos Type HD fonts mapped to `SLUS_202.49`: body/pilot-name glyphs via `F_002746D8`/`F_00289688` from the font archive at `*(u32*)0x004682F0` (AC2's banks 9/10/13 are AA's entries 4/5/8), dialogue font at `0x01C6DA80` (CLUT hash `5fe0a7264323966e`), menu atlas `8f7a3f31d4ea88f8` (adds `# * ( )` to the 12x16 row), HUD sheets unchanged from AC2 |
| `cutscene_skip.cpp` | Active | Start-to-skip in-game scripted mission cutscenes (`F_001083B0`) mapped to `SLUS_202.49` and composed with `high_fps.cpp` (`F_00130C60` fade progression, `F_001A1508`/`F_001A1680`/`F_001A0248` dialogue/voice stop, `F_001BDA20`/`F_0019F428` BGM fade-out) |
| `fast_save.cpp` | Active | Steps the memory card wrapper `F_002B3198` (AC2 `F_0027D7E8`) to completion in one call instead of 3 frames per 1 KB chunk; `AC2AA_FAST_SAVE=0` restores PS2 pacing |
| `spatial_audio.cpp` | Active | Steam Audio 3D HRTF / 5.1 / 7.1 SE emitters and camera listener mapped to `SLUS_202.49` (`0x00457D10` SE slots, `F_0019FA40`/`F_0019F548`/`F_001BCEF8`); split-screen (`game_state + 0x154`) stays 2D |

## Mapped `SLUS_202.49` addresses (Controls & Prompts)

Verified against `SLUS_202.49` disassembly and live headless runs in AC Test and menus:

### Functions & call sites

| Role | `SLUS_202.49` | Notes |
| --- | --- | --- |
| Live AC gameplay input update | `0x0013E6D8` (`F_0013E6D8(player, buttons)`) | Calls `F_0013E8C0` (platform delta), `F_0013EA28` (button edges), `F_001448E8` (pitch), `F_0013EC80` (movement/turning/aim), and tail-calls `F_0015E258` (camera) |
| Live single-screen call site (`ra`) | `0x00109E08` (in `F_00109CF8`) | Called from `F_001083B0` when `is_replay == 0`; excludes replay sites `0x00109DCC`/`0x00109DF0` and i.Link (`F_00107F40`, `0x00108248`/`0x00108268`) |
| Live 2P splitscreen call site (`ra`) | `0x00109F90` (in `F_00109F28`) | Called from `F_001092E8` (2P VS & 2P Co-op) when `is_replay == 0`; excludes replay site `0x00109F5C` |
| AC pitch update | `0x001448E8` (`F_001448E8(ac_base)`) | Digital vertical look & pitch clamping (`[-1.1781, +1.1781]`); native mouse camera hooks right after |
| Pause menu loop | `0x00103ED8` (`F_00103ED8`) | Called from `F_001089F8` and `F_001099C8` on Start press (`0x8`) |
| Map overlay loop | `0x00103830` (`F_00103830`) | Called from `F_001089F8` on Select press (`0x1`) |
| Camera update | `0x0015E258` | Mode dispatch table at `0x00449120` (Mode 0 3rd-person `F_0015E828`, Mode 1 1st-person `F_0015EF80`) |
| AC turning / idle timer / action masks | `0x00146BA8` / `0x001416B8` / `0x0014B810` | Yaw integration (`+0xA8` -> `+0x64`), 30 s idle timeout (`+0xCE4 < 0x709`), 14 action masks copied into `ac + 0x730..0x74A` |
| Over Boost & Limiter Release | `0x00147DA8` (called at `0x0013ECE0` in `F_0013EC80`) | Limiter Release (`0x00147E10`–`0x00147E74`) requires all four shoulder masks (`strafe_left` `+0x740`, `strafe_right` `+0x742`, `look_up` `+0x744`, `look_down` `+0x746`) held in `ac + 0xB4` plus `over_boost` (`+0x74A`) rising edge in `ac + 0xB8` |
| Key Assign screen & font measure | `0x0029B138` / `0x0028A568` | Reads 14 label pointers from `0x004988E8`; 47-entry glyph table at `0x00497F00` (`A-Z 0-9 a-h / % -`) |

### Mouse free camera

`port/controls.cpp`, off by default: the mouse moves only the camera, up to 90 degrees
ahead of the AC. The lead is added to `ac->yaw` and `ac->pitch` only while `F_0015E258`
runs. The port holds AC2:AA's turn button so the AC enters its own turn states, and
replaces `F_00146BA8(ac, f12 = acceleration, f13 = top speed)`'s step to stop on the
target; AC2:AA acts on that button for a few frames after its release (`F_0013EA28`
reads held buttons through an 8-entry ring at `ac + 0xC0`). The lock-on box uses the
AC's own angles, so it shows where the AC really aims while it catches up. Forward stays
the AC's forward. While a turn booster runs (`ac + 0x19D4 != 0`, `F_00148C68`),
`F_00146BA8` does not turn the AC, so the port leaves the turn alone and the camera goes
with the AC.

### Guest RAM structs & tables

- **AC entity array:** base `0x00306F40`, stride `0x3CA0` (grew from AC2's `0x38E0`). Verified field offsets: `+0x04` AP (`s32`), `+0x0C` AC state (`u16`, `0` = standing idle), `+0x24` pitch lock timer (`s32`), `+0x30` pitch angle (`f32`), `+0x40` pitch velocity (`f32`), `+0x64` yaw angle (`f32`), `+0xA8` yaw velocity (`f32`), `+0x730..0x74A` 14× `u16` Key Config action masks, `+0xCE4` per-state frame timer (`s32`).
- **Pitch constants:** `0x0049A1B8` (`+0x04 = 0.00136f` acceleration, `+0x0C = 0.027f` top speed, `+0x10 = -1.1781f`, `+0x14 = +1.1781f`).
- **Camera array:** base `0x002FC800`, stride `0x100`. Verified offsets: `+0x00` mode (`u8`, `0` = 3rd-person, `1` = 1st-person), `+0x08` frame counter (`u32`), `+0x10` `prev_eye` (`f32[3]`), `+0x30` `prev_target` (`f32[3]`), `+0x54` `height_off` (`f32`).
- **Game state:** base `0x002FD2F0`. Verified offsets: `+0x11C` `input_locked` (`s8`), `+0x11D` `mission_state` (`u8`; `3`/`4`/`5` = end fade-out / post-battle prompt), `+0x132` `game_mode` (`s8`: `0` = Mission/Test, `1` = i.Link VS, `2` = 1P VS COM, `3` = 2P Splitscreen VS, `4` = 2P Splitscreen Co-op, `5` = i.Link Co-op).
- **Raw DS2 pad buffer (`F_00102BD0`):** base `0x002EB780`, stride `0x24` per port (`+0x00` status, `+0x01` mode/id `0x73`/`0x79`, `+0x02` active-high buttons, `+0x04..+0x07` sticks `rsx, rsy, lsx, lsy`). Note that AC2:AA's `F_001089F8` and `F_001099C8` synthesize D-pad bits (`0x10`/`0x40`/`0x80`/`0x20`) from the left stick (`pad + 6`/`+ 7`, thresholds `< -64` / `>= +65`) before calling `F_0013E6D8`; `controls.cpp` strips those synthesized D-pad bits in Modern layout so left-stick strafing does not also trigger Classic turning.
- **Key Assign strings & button prompt atlas:** pointer table `0x004988E8..0x0049891C` -> 14 × 8-byte slots at `0x004D9C78` down to `0x004D9C10`; 64×64 menu button icon atlas uses the same hash as AC2 (`54d45c3933f86c95-3501a0753e54416f-00001994`).

## Arbitrary aspect ratio & widescreen (`SLUS_202.49`)

Mapped from Phobos (`SLUS_200.14`) to `SLUS_202.49` in `games/ac2aa/port/widescreen.cpp` and enabled unconditionally in `games/ac2aa/port/CMakeLists.txt` and `games/ac2aa/port/overrides.cpp`:

- **3D projection & culling:**
  - `sceVu0ViewScreenMatrix`: `0x002C4D80` (main projection `0x002FBF80`; offscreen shadow `0x002FC000` with `ay = -1.0f` and 64×64 offscreen render target `0x01C1B4B0` with `ay = 1.0f` are left untouched).
  - `MenuViewScreenMatrix`: `0x001C73C0` (writes `0x0045FFB0`; off-center left preview callers `[0x001DCA18, 0x001DCD48)`, `[0x001F2F70, 0x001F322C)`, `[0x001F36D0, 0x001F3938)`; Shop/Depository preview caller `[0x00253958, 0x00253C3C)`).
  - Cutscene / event-script FOV opcode: `0x001BE1B8`.
  - VSync swap hooks (drive `WidescreenOnFrame()` while `cutscene_skip.cpp` is still gated): `0x0010AE08` (main), `0x0010AD90` (alt).
  - Frustum / culling: `F_001339E0` / `F_00133D18` only Z-sort chunks in view space (`0x002FC180`), while VU1 clips against `ViewProj` (`0x002FC500`), so Hor+/Vert+ projection changes expand the frustum without edge pop-in.
- **GIF PATH3, PATH2 & menu UI:**
  - `GifSprSend`: `0x0010AF30`; `MenuGifSend`: `0x00272730` (`gp - 0x4798` buffer index, `gp - 0x4FB0` buffer table); `MenuGifReg`: `0x002724E8`.
  - Submenu 2D/3D (Emblem, Save/Load, Reports): `SubMenuGifSend` `0x00289638`, `SubMenu3DDraw` `0x00283138`, `SubMenu3DSubmit` `0x00283A60` (`XYOFFSET = (1536, 1984)`).
  - Menu VIF1 / window / text classification: `MenuFrameStart` `0x00207200`, `MenuVifKick1` `0x0020A3F8`, `MenuVifKick2` `0x0020A2C0`, `MenuWin3Slice` `0x001C9048`, `MenuWinBorder` `0x001CA100`, `MenuWinAlt` `0x001CAA98`, `MenuStringDraw` `0x001CEE68`, `MenuVignette1` `0x0021A8D0`, `MenuVignette2` `0x0021AA98`.
  - Menu 3D AC detection (Garage / Assembly / Color / VS): `0x001E75E8`, `0x001F87F0`, `0x001FBD00`.
  - Menu guest RAM state: DMA state `0x00468330` (sprite write pointer at `+0x2D0`, shifted `+0x10` vs AC2), window table `0x01CD1680` (`192` slots, active byte at `ptr + 0x89`), string cursor X `0x01CD19E0`.
- **In-game HUD, VS HUD, reticles, overlays, title & FMV:**
  - `HudRender` (`kCtxHud`): `0x00116628`, 34-slot table at `0x0043E820` (stride `0x40`, handlers `0x001173F8`..`0x0011FE58` and `0x0011D060`).
  - `HudVs` `0x001167F8`, `HudVsShared` `0x00116998`, `HudReplay` `0x00116A08`, 13 VS split-screen slot handlers `0x001211B8`..`0x001237F0`.
  - `RadarBlips`: `0x001202B0`; `Project3D`: `0x00125D60`; lock-on reticles `0x00163618`, `0x00164098`, `0x00163298` (main), `0x00164AC8` (sub), `0x00165128` (send); 3D FCS box `0x00164C80`.
  - `MsgRender` `0x001A16D0` (`MsgTextDraw` `0x001A08C0`, `MsgBoxDraw` `0x001A0BF0`); `PauseMain` `0x00103ED8` (`PauseDraw` `0x001045B8`).
  - `TitleLoop` `0x001A9AE8`, `TitleMenu` `0x001A9090`, `SplashBlit` `0x001A73D0` (clips off-screen `y = 224..256` 640×512 padding strip under Vert+), `FmvPlay` `0x002A3A40` (native 4:3 pillarboxing during `.PSS` playback).
  - UV/ST precision & CLAMP fixes (`gp - 0x4B40` HUD packet ptr): `0x0010DB00`, `0x00115A00`, `0x00115C38`, `0x00115D60`, `0x00115FF8`, `0x001A72D0`, `0x001B0488`, `0x00272C38`.
- **Host narrow/portrait aspect support:** Relaxed `SettingAspect()` in `engine/host/src/window.cpp` from `[1.0, 4.0]` to `[0.5, 5.0]` so narrow/portrait custom `W:H` ratios (e.g., `3:4`, `9:16`) activate Vert+ instead of falling back to `4:3`.

## High FPS (`SLUS_202.49`) address map

Ported in `games/ac2aa/port/high_fps.cpp` (unit tests in `games/ac2aa/port/test_high_fps.cpp`).

### Main loop, VBlank, and idle loops
- **1P mission / arena / replay loop:** `F_001083B0` (2P split-screen uses `F_001092E8`, which stays at 60 Hz automatically).
- **VBlank swap:** `F_0010AE08` (called at `ra = 0x00108480` inside `F_001083B0`).
- **`sceGsSyncV` & INTC poll idle loops:** `F_002BACF8` polls `INTC_STAT` bit 2 in `F_002BC6E0` (`0x002BC6F0`) and `F_002BC720` (`0x002BC748`).
- **Step gating:** `gp - 0x5864` (`0xFFFFA79C`, freeze counter). Holding it at `1` sets `game_state + 0x13C = 0` (`step_flag`, new in AC2:AA replacing AC2's `$s6`) and skips all physics, AI, projectiles, particles, collision, Event VM (`F_001BAD98`), and stage hooks (`F_00168360`).

### Game state & camera matrices
- **Game state (`0x002FD2F0`):**
  - `+0x11D..+0x123`: fade state machine & mission exit flag (advanced by `F_00130C60` at `ra = 0x0010886C`, preserved on non-step pictures)
  - `+0x12C`: `frame_counter` (u32, restored on non-step pictures)
  - `+0x132`: `game_mode` (`1` and `5` are iLink/co-op lockstep modes -> forced to 60 Hz)
  - `+0x133..+0x134`: replay transition flags (preserved across `F_00130C60` on non-step pictures)
  - `+0x135`: `msg_hide_flag` (`0x002FD425`)
  - `+0x13C`: `step_flag` (s8)
  - `+0x140`: active camera/player index passed as `a1` to `F_00134170`
- **Camera matrices:**
  - `0x002FBF80`: `Proj`
  - `0x002FC100`: `RenderView` (copied from `0x002FC180` and uploaded to VU1 mem `0x01C` alongside `RenderViewProj` via `gp - 0x57F8` at `ra = 0x001084DC`)
  - `0x002FC180`: `View`
  - `0x002FC200`: `InvViewRot`
  - `0x002FC380`: `ViewProj`
  - `0x002FC500`: `RenderViewProj`

### Entities, bones, particles, HUD, and messages
- **AC structs:** `0x00306F40`, stride `0x3CA0` (up to 4 ACs, changed from AC2's `0x38E0` / 2 ACs). Offsets `+0x10` (HUD flags), `+0x30` (pitch), `+0x50` (pos), `+0x64` (yaw), `+0x108/+0x10C/+0x110/+0x114/+0x120` (FCS aim/base/origin), `+0x130` (12 lock slots, stride `0x80`: `+0x00` target, `+0x0E` flags, `+0x30` world pos, `+0x40/+0x44` angles, `+0x70/+0x74` smoothed GS screen X/Y).
- **AC object table:** `0x0031B380` (stride `0x180`, bone stride `0x100`).
- **AC part tables:** `0x00332580` (24 entries: 6 part tables × 4 ACs, stride `0x180`).
- **Map object arrays:** `map_hdr = *(gp - 0x56D8)`: scene objects `*(gp - 0x57AC)` (count `*(map_hdr + 0)`), prop objects `*(gp - 0x57A8)` (count `*(map_hdr + 2)`, new third array in AC2:AA), enemy objects `*(gp - 0x57A4)` (count `*(map_hdr + 4)`).
- **Particles & booster flames:** pointer list at `0x0043D500` (count `gp - 0x5654`, built by `F_0018E868`, consumed by `F_00113260`), pool `0x00342900..0x00372900` (512 × `0x180`; `+0x0C` flags `0x80`/`0x40` -> `*(+0x20)` world/parent matrix, `+0x60/+0x80/+0x90/+0xA0` TRS).
- **HUD & message box:** HUD slots `0x0043E820` (`34 * 0x40` bytes, `F_00116628` at `ra = 0x001088DC`); message box `0x00459E00` (`+0xF8` state, `+0xFC` counter), show flag `0x0031A993`, `F_001A16D0` (`ra = 0x00108920`) -> `F_001A0BF0` (`ra = 0x001A1794`/`0x001A1874`/`0x001A18D0`) & `F_001A08C0` (`ra = 0x001A1888`).
- **Stage hook table:** `0x0044B8C0` (200 entries, indexed by `gp - 0x589C`, dispatched by `F_00168360` at `ra = 0x00108850`). Fullscreen distortion stages 72 (`F_0016A0A0`) and 74 (`F_0016A428`) redraw on non-step frames while preserving their 8-byte decay ramp at `0x0044BC80`.
- **No AC2-style snow/weather overlay stages (Phobos PR #75 not applicable):** AC2 stages 30/31 (`F_0015B4F8` / `F_0015B830`) call `F_001104A0(0,1,0,1,0,1)` then draw two fullscreen translucent sprites straight to the framebuffer via `F_0010C950` (XY `0x6C0..0xBC0`, scroll `= (gp - 0x4E30) mod 0x280 / 0xE0`). The AA equivalents are `F_001115C8` (same argument pattern) and `F_0010CEB8` (prologue identical to `F_0010C950` except its table base `gp - 0x5688` vs `gp - 0x4CD0`), and the stage frame counter is `gp - 0x58B0` (`stage_id - 0x14`, same layout as AC2's `-0x4E1C`/`-0x4E30`). Disassembling all 51 distinct hooks in `0x0044B8C0`: every `F_0010CEB8` call sits between `F_0010EA40` (render-target switch, e.g. `a3 = 0x2F40`) and `F_0010EC70`/`F_0010ED08` (restore), i.e. persistent VRAM texture animation that must stay at 60 Hz, except `0x0016A3B4` (stage 72), `0x0016A78C` (stage 74) and `0x0016C898` (stage 172, `F_0016C3C0`). No hook uses the `0x6C0`/`0xBC0` fullscreen extent or the `0x280`/`0xE0` scroll divisors. Stage 172 is a 16x14 sprite-grid wavy distortion (same `gp - 0x5670`/`-0x57D4` inputs as stages 72/74, no global writes) rather than a weather layer; it isn't redrawn on non-step frames yet because the mission that uses it hasn't been identified for runtime testing.

### Mission-loop call sites & AC2:AA pipeline differences
- Deferred until `HighFpsOnSceneRender` (after collision finishes on canonical RAM and `PlaceSceneBetween(t)` runs):
  - `F_00133E30` (`ra = 0x00108504`): object Z-sort into `gp - 0x5780/-0x5784/-0x5788`
  - `F_0010EEC0(gp - 0x57F8)` (`ra = 0x001084DC`): VU1 camera upload (`0x002FC500` & `0x002FC100`)
  - `F_00134170(a0, a1)` (`ra = 0x001084E8`) + `F_0010EEC0(gp - 0x57F0)`: bone copy + primary 3D VIF1 chain
- `F_00130BD8` (`ra = 0x00108820`, `SceneRender`): runs with `a0 = 1` on non-step frames (when not genuinely frozen), then restores canonical RAM before Event VM (`F_001BAD98`) and stage hooks (`F_00168360`).
- Post-`SceneRender` 3D overlays (moved out of `SceneRender` in AC2:AA):
  - `F_00123C10` (`ra = 0x00108864`, world markers/flares): re-places interpolated scene around call and restores immediately after.
  - `F_00130C60` (`ra = 0x0010886C`, fade state machine): split out from `SceneRender`; preserves `0x002FD2F0 + 0x11D..0x123` and `+0x133..0x134` on non-step frames.
  - `F_00163128` (`ra = 0x0010889C`, FCS box `F_00164C80`, aim diamond `F_00164AC8`, and 3 lock-on reticle modes `F_00163618` / `F_00164098` / `F_00163298` calling `F_00125D60` at `0x00163688` / `0x00164110` / `0x00163340`): re-places interpolated scene around call, advances canonical reticle smoothing once per 60 Hz step, injects interpolated screen coords into `F_00125D60`, and restores immediately after.
- Non-step skips inside `F_001083B0`: `F_002AC610` (`ra = 0x00108530`), `F_00102BD0` (`ra = 0x00108538`), `F_001089F8` (`ra = 0x00108638`), `F_0019EAA0` (`ra = 0x001087E4`), `F_0019F2A0` (`ra = 0x001087EC`).

## 3D spatial / surround audio (`SLUS_202.49`)

Ported in `games/ac2aa/port/spatial_audio.cpp` from Phobos PR #74. Every SE function was matched against `SLUS_200.14` by masked instruction pattern (opcodes and registers equal, immediates and `jal` targets masked): each AC2:AA body has the same length and instruction layout as its AC2 counterpart, and only the guest addresses below differ. The six SE functions also sit in AC2's order and spacing (`F_0019F548` and `F_0019FA40` are `0x10` and `0x8` bytes shorter; the rest are the same size).

| Role | `SLUS_200.14` | `SLUS_202.49` | Evidence |
| --- | --- | --- | --- |
| Play 3D SE | `F_00197EF8` | `F_0019FA40` | Unique 24-instruction hit |
| Play 2D/UI SE | `F_001985B8` | `F_001A00F8` | Unique 24-instruction hit |
| Per-frame SE update | `F_001979F0` | `F_0019F548` | Unique 12-instruction hit; calls ambient `F_001BCEF8` first like AC2 calls `F_001AA700` |
| Set SE position | `F_00198A90` | `F_001A05D0` | Unique hit; identical body (`slot < 63`, mode `== 2`, writes `+0x08`, `+0x10..+0x18`) |
| Stop SE | `F_00198708` | `F_001A0248` | Unique hit |
| Stop all SEs | `F_00197E80` | `F_0019F9C8` | Unique hit |
| Stage ambient emitters | `F_001AA700` | `F_001BCEF8` | Unique 12-instruction hit; identical loop over `0x20`-byte entries (`+0x10` slot, `+0x14` radius) |
| SE slot table (63 × `0x80`) | `0x003E6B90` | `0x00457D10` | `lui 0x45; lb 0x7D10` in the free-slot scan (`sll 7`, `0x38`/`0x3F` bound) of `F_0019FA40`/`F_001A00F8`; same slot fields (`+0x01`, `+0x04`, `+0x08`, `+0x10`, `+0x36`) |
| SE request pointer | `gp - 0x409C` (`0xFFFFBF64`) | `gp - 0x4AC8` (`0xFFFFB538`) | Same loads in `F_0019FA40`/`F_001A00F8` |
| Ambient point table (stride `0x20`) | `0x01D09B20` | `0x01CBFAA0` | `lui 0x1CC; addiu -0x560` in `F_001BCEF8` |
| Ambient point count | `gp - 0x405C` (`0xFFFFBFA4`) | `gp - 0x4A90` (`0xFFFFB570`) | Loop bound in `F_001BCEF8` |
| Active player (camera index) | `gp - 0x4D48` (`0xFFFFB2B8`) | `gp - 0x57BC` (`0xFFFFA844`) | `sll 8` + player camera base in `F_0019FA40`/`F_0019F548`/`F_001BCEF8` |
| Player cameras (stride `0x100`) | `0x002B6080` | `0x002FC800` | Eye `+0x10` (`0x002FC810`) passed to the distance helper, yaw `+0x24` read in `F_001BCEF8`; matches `controls.cpp` |
| Spectator/replay camera | `0x003C3580` | `0x002FCC00` | Eye `0x002FCC10`, yaw `0x002FCC24` in the same functions |
| Spectator select | `game_state + 0x144 == 2` | `game_state + 0x144 >= 2` | AC2:AA branches on `slti 2` instead of `== 2` |
| Split-screen check | `game_state + 0x132 == 3` | `game_state + 0x154 != 0` | `F_0019FA40`/`F_0019F548` pick the two-camera path on `lb 0x154 != 0`; `F_001000E8` writes `+0x154 = (game_mode - 3) < 2` at `0x0010051C`, i.e. 2P VS (`3`) and 2P Co-op (`4`) |

Camera pitch/yaw stay at `+0x20`/`+0x24`: AC2's camera update `F_00154630` and AC2:AA's `F_0015E258` match instruction for instruction and both store to `+0x20`/`+0x24` at the same positions.

## Armored Core 2 save & emblem import (`SLUS_202.49`)

- **Memory card path table (`0x0045DEE0`, stride `0x20`):**
  - `0x0045DEE0`: `/BASLUS-20249S*` (AC2:AA saves)
  - `0x0045DF00`: `/BASLUS-20014S*` (AC2 saves, read by `LOAD GAME -> CONVERT DATA (AC2)` and `SYSTEM -> DATA_LOAD`)
  - `0x0045DF20`: `/BASLUS-20249E*` (AC2:AA emblems)
  - `0x0045DF40`: `/BASLUS-20014E*` (AC2 emblems, read by `SYSTEM -> EMBLEM_LOAD`)
  - `0x0045DF60` / `0x0045DF80`: `/BASLUS-20249` / `/BASLUS-20014` base prefixes
- **Mode switch & `libmc` entry point:** `gp - 0x51D8` (`0xFFFFAE28`) selects AC2:AA (`0`) vs AC2 (`1`) in `F_001C15F0`/`F_001C1CE0`; `F_002D05B0` (`sceMcInit`) binds `mcserv` RPC `0x80000400`.
- **Host read-through overlay (`ac2_save_import.cpp`):** Hooks `F_002D05B0` (`sceMcInit`) to wrap `mcserv` (`0x80000400`) after `InstallIopServers()`. On Memory Card Slot 1 (`port=0, slot=0`), `/BASLUS-20014*` `getdir` (`0x0D`) merges local Deimos `memcard/` entries (taking precedence) with the discovered Phobos/AC2 source directory, and read-only `open`/`seek`/`read`/`close` (`0x02`/`0x04`/`0x05`/`0x03`) serves external files through virtual descriptors (`>= 0x4000`) without writing to Phobos's directory.
- **AC2 save header layout (`BASLUS-20014Sxx/BASLUS-20014Sxx`, 29,792 bytes):** `+0x00` payload size (`0x7430`), `+0x04` credits (`u32`), `+0x0C` sortie count (`u16`), `+0x34` Shift-JIS pilot name.

## Fast memory card save/load (`SLUS_202.49`)

Mapped from Phobos `F_0027D7E8` by comparing `SLUS_200.14` and `SLUS_202.49` disassembly function by function (branch targets and `lui` immediates masked):

- **Memory card wrapper step:** `F_002B3198` (AC2 `F_0027D7E8`). Identical 82-instruction body: loads op from `state + 0x88`, `sltiu 0xE` bounds check, jump table at `0x004D3C10` (AC2 `0x0043AC10`) with the same op -> case layout (ops 0..2 idle/error, 3..13 -> handlers below), and the same epilogue (`v0 <= 0` = finished/error, clears `+0x88`/`+0x8C`). Called directly from 27 sites in the save/load menus at `ra = 0x001C1224`..`0x001C4714` (`F_001C15F0`/`F_001C1CE0` and siblings).
- **Wrapper state block:** `0x01D4E0B8` (`lui 0x1D5` + `0xFFFFE0B8`; AC2 `0x01D6A200`). Offsets match AC2: `+0x88` active op, `+0x8C` primary state, `+0x90` GetInfo helper sub-state (loaded into `$t1` before `jal F_002B0260` and stored back from `$v0`), `+0x98` helper scratch, `+0x9C` retry counter. Load/store counts on `+0x88/+0x8C/+0x90/+0x9C` match exactly in the six small handlers and differ by at most two in the five large handlers.
- **Op handlers (AC2 -> AA, instruction counts):**
  - op 3 `F_0027AC90` -> `F_002B0498` (108/108)
  - op 4 `F_0027AE40` -> `F_002B0648` (92/92)
  - op 5 checksummed save writer `F_0027AFB0` -> `F_002B07B8` (520/546)
  - op 6 save reader/slot scan `F_0027B7D0` -> `F_002B1040` (458/486)
  - op 7 raw file writer `F_0027BEF8` -> `F_002B17D8` (358/374)
  - op 8 `F_0027C490` -> `F_002B1DB0` (400/420)
  - op 9 `F_0027CF20` -> `F_002B28D0` (70/70)
  - op 10 `F_0027D038` -> `F_002B29E8` (76/76)
  - op 11 `F_0027D168` -> `F_002B2B18` (70/70)
  - op 12 `F_0027CAD0` -> `F_002B2440` (276/292)
  - op 13 `F_0027D280` -> `F_002B2C30` (346/346)
  - The larger AA bodies come from AC2's `$gp`-relative globals becoming `lui`-relative loads/stores; the 1 KB chunk logic (`addiu -0x3FB`) is unchanged.
- **GetInfo helper:** `F_002B0260` (AC2 `F_0027AA58`), 142/142 instructions, only relocations differ (`+0x98` stores at `-0x1EB0` vs AC2 `-0x5D68`).
- **`mcserv` no-card code (Phobos #57):** the engine submodule already contains `de8f4bb` (`mcserv` returns `-12` for an empty slot). A no-card op ends with `v0 <= 0` from the wrapper, which `fast_save.cpp` treats as finished and returns to the menu unchanged.
