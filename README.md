<h1>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/logo/deimos-logo-dark.svg">
    <img alt="Deimos" src="docs/brand/logo/deimos-logo-light.svg" height="64">
  </picture>
</h1>

<p>
  <a href="https://github.com/Zexyen/NEST"><img alt="Launch with NEST" src="https://img.shields.io/badge/NEST-Armored_Core_Launcher-18181b?style=for-the-badge" height="48"></a>
</p>

A native PC port of *Armored Core 2: Another Age* (PS2, NTSC-U, `SLUS-20249`),
built by static recompilation. The game's MIPS code is lifted to C++, checked
against the original machine code, and compiled into a native executable that
runs on [ps2-port-engine](https://github.com/danielgomesvieira2000/ps2-port-engine)'s
host. It runs directly on your machine, not in an emulator.

> **No game material here.** This repository holds no game code, assets, disc
> images or BIOS files. You need your own disc image of the game, and everything
> taken from it stays on your machine.

## Status

Early bring-up (`v0.1.0-dev`), scaffolded from [Phobos](https://github.com/Zexyen/Phobos)
(*Armored Core 2*) as part of the [NEST](https://github.com/Zexyen/NEST)
launcher ecosystem.

- **Shared runtime & launcher:** `ps2-port-engine` host, native Vulkan renderer,
  built-in Affogato launcher with `SLUS_202.49` SHA-256 verification and GitHub
  self-updater, F9 settings overlay, and the native IOP sound stack
  (`FSIOPSND`, `MODMIDI`, `MODHSYN`, `SDRDRV`).
- **AC2: Another Age porting:** `games/ac2aa/` is configured for `SLUS_202.49`
  with clean `config/functions.csv` and `config/names.csv`. AC2-specific
  guest-address hooks from Phobos (`controls`, `widescreen`, `high_fps`,
  `hd_fonts`, `cutscene_skip`, `fast_save`, `spatial_audio`, FMV/libmpeg) are
  kept in `games/ac2aa/port/` as reference implementations and gated behind
  `DEIMOS_ENABLE_AC2_HOOKS` (`OFF` by default) while their `SLUS_202.49`
  addresses are mapped.

What the binary has revealed so far is in
[games/ac2aa/docs/FINDINGS.md](games/ac2aa/docs/FINDINGS.md).

## Layout

```
engine/            ps2-port-engine, a git submodule
games/ac2aa/
  game.json        the executable, disc image path and memory layout
  config/          function names and per-function settings
  port/            the port's build, AC2:AA overrides, release files
  docs/            findings
```

The game's lifted C++ (`games/ac2aa/src/`), the extracted executable and all
build output are generated from your disc and are never committed.
`.gitignore` keeps them out.

## Requirements

- Linux x86-64 or Windows 10/11 x64
- Python 3.10+
- clang (Linux) or Visual Studio 2022 with C++ (Windows), plus CMake and Ninja
- A GPU with Vulkan 1.1 or later, and a 64-bit CPU with SSE4.1 (AVX2
  recommended; pass `--sse4` to `port.py` for an SSE4.1 build)
- Your own disc image of *Armored Core 2: Another Age* (USA), `SLUS-20249`, as
  an `.iso`, `.chd`, or `.cue`/`.bin`. The port reads CHD directly; the Python
  tools build libchdr with CMake the first time they open one (or set
  `PS2_LIBCHDR` to a libchdr you already have).

## Building

Clone with the engine:

```sh
git clone --recursive https://github.com/Zexyen/Deimos.git
cd Deimos
```

Put your disc image at the repository root as
`Armored Core 2 - Another Age (USA).iso` (the path is set in
`games/ac2aa/game.json`; point it at your `.chd` instead if that's what you
have), then run the pipeline:

```sh
python engine/tools/isotool.py extract "Armored Core 2 - Another Age (USA).iso" SLUS_202.49 -o games/ac2aa/extracted/
python engine/tools/analyze.py    --game games/ac2aa
python engine/tools/signatures.py --game games/ac2aa name
python engine/tools/lift.py       --game games/ac2aa --no-verify --emit   # fast build; use --structure --emit --csv for full verification
python engine/tools/port.py       --game games/ac2aa                      # build and run
```

(`engine/tools/derive.py --game games/ac2aa --emit --csv` is optional and only
needed for human-readable decompilation in `games/ac2aa/src/generated/`;
`port.py` compiles `games/ac2aa/src/lifted/` directly.)

For packaging and shipping prebuilt releases, see
[docs/RELEASING.md](docs/RELEASING.md).

### Bringing over your PS2 saves

1. Copy your memory card image (`.mcd`, `.mc2` or `.ps2`), or a single save as a
   `.psu`, into the `memcard` folder next to the game. The AppImage uses
   `~/.local/share/ac2aa/memcard`.
2. Start the game and choose LOAD GAME.

Saves already in the folder are never overwritten. An imported one takes the next
free slot (the game only lists 00 to 07). The original file is moved to
`memcard-imported`. Only USA saves work, from Another Age (`BASLUS-20249`) or
Armored Core 2 (`BASLUS-20014`, under CONVERT DATA (AC2)). If a save doesn't show
up, the `[import]` lines in `ac2aa.log` say why.

### Affogato Launcher

Launching `ac2aa` directly opens the built-in Affogato launcher inside the
game's own window (`--no-launcher` skips straight to the game).

For building the port from source in a GUI, `launcher/affogato.py` runs the
build pipeline, edits settings and launches the game:

```sh
python launcher/affogato.py
```

> **Engine submodule.** `engine/` tracks the
> [Zexyen/ps2-port-engine](https://github.com/Zexyen/ps2-port-engine) fork,
> shared with [Phobos](https://github.com/Zexyen/Phobos).

## Brand

The project is named **Deimos** (Mars's second moon, paired with **Phobos** for
*Armored Core 2*) under the [**Nest Program**](https://github.com/Zexyen/NEST)
([codenames](docs/brand/CODENAMES.md)).
The logo and mark live in [docs/brand/logo](docs/brand/logo/) and the app icon in
[docs/brand/icon](docs/brand/icon/).

## Credits

- [ps2-port-engine](https://github.com/danielgomesvieira2000/ps2-port-engine)
  by Daniel Gomes Vieira (MIT), the toolchain and runtime this port is built on.
- [Phobos](https://github.com/Zexyen/Phobos), the *Armored Core 2* static
  recompilation this project is built from.

## Legal

This is an unofficial fan project, not affiliated with or endorsed by
FromSoftware or Sony Interactive Entertainment. *Armored Core* is a trademark
of FromSoftware, Inc. and all other trademarks belong to their owners.

This repository contains original code and documentation only. It
redistributes no game code or assets and needs the player's own copy of the
game.

The original code and documentation in this repository are licensed under the
MIT License, see [LICENSE](LICENSE) (this does not cover *Armored Core 2:
Another Age*, its code, or its assets). The `engine` submodule has its own MIT
license.
