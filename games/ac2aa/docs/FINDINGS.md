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
| `overrides.cpp` (FMV UV fix & `sceMpeg*` native video HLE) | Needs `SLUS_202.49` addresses | Gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `widescreen.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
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
