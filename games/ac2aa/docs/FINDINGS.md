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
  - `0x002A4158` -> `0x002A73A0` -> `0x002C90F0`: FMV teardown terminates decoder threads, removes handlers, and calls `sceMpegDelete`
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
| `sound/*` (`FSIOPSND`, `FSIOPAPM`, `MODMIDI`, `MODHSYN`, `SDRDRV`, native mixer) | Active | Native host drivers for all 5 IOP sound modules (`0x1010`, `0x1234` VAGp ADPCM briefing voices, `0x80000701`); set `AC2AA_SOUND_VM=1` to fall back to IOP VM |
| `prompts.cpp` | Active | Host-side controller/keyboard prompt detection, 64×64 button prompt atlas (`54d45c3933f86c95-3501a0753e54416f-00001994`), and `SLUS_202.49` Key Assign RAM patching (`0x004988E8`, `0x004D9C10`–`0x004D9C78`) |
| `controls.cpp` (mouse look, modern twin-stick, keyboard maps) | Active | Mapped to `SLUS_202.49` (`F_0013E6D8`, `F_001448E8`, `F_00103ED8`, `F_00103830`) with AC2:AA left-stick D-pad stripping and 2P Co-op (`game_mode == 4`) support |
| `overrides.cpp` (FMV UV fix & `sceMpeg*` native video HLE) | Active | Mapped to `SLUS_202.49` (`0x002A5868` field kick, `0x002C8E08`–`0x002C9310` `libmpeg`); progressive GPU YUV420 active with shake-free IPU fallback |
| `widescreen.cpp` | Active | Arbitrary aspect ratio (Hor+ / Vert+ / custom `W:H`), 3D projection, HUD/VS layout, extended/centered menus, and FMV 4:3 pillarboxing mapped to `SLUS_202.49` |
| `high_fps.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `hd_fonts.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `cutscene_skip.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `fast_save.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `spatial_audio.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |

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
| Key Assign screen & font measure | `0x0029B138` / `0x0028A568` | Reads 14 label pointers from `0x004988E8`; 47-entry glyph table at `0x00497F00` (`A-Z 0-9 a-h / % -`) |

### Guest RAM structs & tables

- **AC entity array:** base `0x00306F40`, stride `0x3CA0` (grew from AC2's `0x38E0`). Verified field offsets: `+0x04` AP (`s32`), `+0x0C` AC state (`u16`, `0` = standing idle), `+0x24` pitch lock timer (`s32`), `+0x30` pitch angle (`f32`), `+0x40` pitch velocity (`f32`), `+0x64` yaw angle (`f32`), `+0xA8` yaw velocity (`f32`), `+0x730..0x74A` 14× `u16` Key Config action masks, `+0xCE4` per-state frame timer (`s32`).
- **Pitch constants:** `0x0049A1B8` (`+0x10 = -1.1781f`, `+0x14 = +1.1781f`).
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
