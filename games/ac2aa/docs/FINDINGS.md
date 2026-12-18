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
| `prompts.cpp` | Partial | Host-side controller/keyboard prompt detection active; Key Assign guest RAM & texture hash gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `overrides.cpp` (FMV UV fix & `sceMpeg*` native video HLE) | Needs `SLUS_202.49` addresses | Gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `controls.cpp` (mouse look, modern twin-stick, keyboard maps) | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `widescreen.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `high_fps.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `hd_fonts.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `cutscene_skip.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `fast_save.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
| `spatial_audio.cpp` | Needs `SLUS_202.49` addresses | Reference kept; gated behind `DEIMOS_ENABLE_AC2_HOOKS` |
