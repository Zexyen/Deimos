# Release & Distribution Architecture

Deimos ships releases as **prebuilt native binaries** (Model A) using `ps2-port-engine`'s packager ([`engine/tools/package.py`](../engine/tools/package.py)) and built-in updater ([`engine/host/src/updater.cpp`](../engine/host/src/updater.cpp)).

## How releases work

- **Git repository stays strictly clean-room.** No lifted C++ (`games/ac2aa/src/`), extracted ELF (`games/ac2aa/extracted/`), VU manifests (`build/vu_programs.txt`), or disc assets are ever committed.
- **Release archives contain the compiled native port only.** Players download a single zip (Windows), `.tar.gz` (Linux), or `.AppImage` (Linux) with no Python, CMake, Ninja, or C++ compiler prerequisites.
- **Zero game assets are distributed.** On first launch, the executable prompts for the player's own `Armored Core 2 - Another Age (USA)` disc image (`.iso`, `.chd` or `.cue`/`.bin`), checks `SYSTEM.CNF` (`BOOT2 = SLUS_202.49`) **and** verifies the SHA-256 checksum of `SLUS_202.49` (`executable_sha256` in [`games/ac2aa/game.json`](../games/ac2aa/game.json)), remembers the path in `pc_settings.ini`, and reads all game assets directly from the disc image at runtime.
- **Why prebuilt binaries instead of shipping the lifter to players:**
  - `derive.py` is purely a decompilation/research tool; `port.py` never compiles `src/generated/`.
  - Prebuilt releases include **clang-cl + ThinLTO** (`"lto": true`), **AVX2 + SSE4.1 dual binaries** (automatic CPU dispatch via `cpu_check.cpp`), static hot-path branch/cold-path layout, and **ahead-of-time compiled VU1 microprograms** (`vurecomp.py`) recorded across playthroughs—none of which a fresh local build from a user's ISO produces automatically.
  - Every player runs the exact same binary, keeping crash logs and bug reports reproducible and enabling automatic update checks against GitHub Releases.

## Release archive layout

Configured by [`games/ac2aa/game.json`](../games/ac2aa/game.json) (`release.name = "AC2AA-PC"`, `release.github = "Zexyen/Deimos"`):

- **Windows**: `AC2AA-PC-<version>-windows-x64.zip`
  - `AC2AA-PC-<version>/ac2aa.exe` (AVX2, statically linked CRT, Deimos icon from `games/ac2aa/port/icon.ico`)
  - `AC2AA-PC-<version>/ac2aa-sse4.exe` (SSE4.1 fallback launched automatically on CPUs without AVX2)
  - `AC2AA-PC-<version>/recomplauncher.json` (RecompLauncher manifest from repo root)
  - `AC2AA-PC-<version>/README.txt` (from [`games/ac2aa/port/release/README.txt`](../games/ac2aa/port/release/README.txt))
  - `AC2AA-PC-<version>/THIRD-PARTY-NOTICES.txt`
- **Linux (tarball)**: `AC2AA-PC-<version>-linux-x64.tar.gz`
  - `AC2AA-PC-<version>/ac2aa` (AVX2, statically linked `libstdc++`/`libgcc_s`)
  - `AC2AA-PC-<version>/ac2aa-sse4` (SSE4.1 fallback)
  - `AC2AA-PC-<version>/recomplauncher.json` (RecompLauncher manifest from repo root)
  - `AC2AA-PC-<version>/README.txt`
  - `AC2AA-PC-<version>/THIRD-PARTY-NOTICES.txt`
- **Linux (AppImage)**: `AC2AA-PC-<version>-linux-x64.AppImage`
  - Single-file executable AppImage bundling `usr/bin/ac2aa` (AVX2) + `usr/bin/ac2aa-sse4` (automatic SSE4.1 fallback via `cpu_check.cpp`), Deimos icon (`assets/icon.png`), desktop entry (`ac2aa.desktop`), `/recomplauncher.json` at the AppDir root, `README.txt`, and `THIRD-PARTY-NOTICES.txt`.
  - Player files (`pc_settings.ini`, `memcard/`, logs) are stored in `RECOMPLAUNCHER_DATA` (or `--data <dir>`) when set, and otherwise in `$XDG_DATA_HOME/ac2aa` (`~/.local/share/ac2aa`), even under `--appimage-extract-and-run`, and first-launch disc discovery also checks beside the `.AppImage` file.

The archive names match what `updater.cpp` looks for on `https://github.com/Zexyen/Deimos/releases`.

## Cutting a release

Releases are built locally on the maintainer's Linux workstation via [`scripts/release.py`](../scripts/release.py), with [`.github/workflows/release-build.yml`](../.github/workflows/release-build.yml) kept as a manual `workflow_dispatch` fallback on the private Proxmox runner pool (never on public GitHub-hosted runners).

### Fast local release workflow (recommended)

Building on a Linux dev machine keeps persistent caches across releases (Docker image & volumes, `ccache`, shared `FetchContent` deps in `~/.cache/ps2port/deps`, `xwin` sysroot in `~/.cache/ps2port/xwin`, Rust `ee_core`, incremental Ninja builds, and `verdicts.json` in `~/.local/share/ac2aa-release/`), turning multi-step releases into a few-minute incremental build.

> **Linux glibc compatibility:** Always leave `--linux-mode docker` (the default) enabled for public Linux releases so binaries link against Ubuntu 22.04's **glibc 2.35** (compatible with Ubuntu 22.04+, Debian 12+, SteamOS, and Fedora 36+). Building `--linux-mode native` on rolling distros (e.g. Arch/CachyOS with glibc 2.44) produces binaries that will not start on older distros.

#### One-time machine setup

1. Start Docker (`sudo systemctl enable --now docker`) so `linux.py` can build inside the Ubuntu 22.04 container.
2. Ensure `clang-cl`, `lld-link`, `llvm-rc`, `llvm-lib`, `glslang`, `cmake`, `ninja`, `cargo`, and `gh` (authenticated via `gh auth login`) are available.
3. Stage your verified `SLUS_202.49` (and optional `vu_programs.txt`) outside the repository:
   ```sh
   python3 scripts/release.py stage --from "/path/to/Armored Core 2 - Another Age (USA).iso"
   # Optionally also stage a recorded VU1 manifest:
   # python3 scripts/release.py stage --from /path/to/SLUS_202.49 --vu-manifest /path/to/vu_programs.txt
   ```
4. Verify everything is ready:
   ```sh
   python3 scripts/release.py doctor
   ```

#### Building and publishing a release

1. Bump `"version"` in [`games/ac2aa/game.json`](../games/ac2aa/game.json), update `Known issues` in [`games/ac2aa/port/release/README.txt`](../games/ac2aa/port/release/README.txt), commit, and merge to `main`.
2. Build, verify, package, checksum, tag, and upload a draft GitHub Release in one command:
   ```sh
   python3 scripts/release.py build --publish --tag
   ```
   Useful flags:
   - `python3 scripts/release.py build` — build & package locally into `games/ac2aa/build/release/` without publishing.
   - `--linux-only` / `--windows-only` — build a single platform.
   - `--no-verify` or `--skip-lift` — fast local test builds (blocked from `--publish` unless `--allow-unverified` is passed).
   - `--no-draft` — publish immediately instead of creating a draft release.
   - `--scrub` — remove `games/ac2aa/extracted/` and `games/ac2aa/src/` after packaging (omitted by default locally to preserve incremental builds).
   - `--jobs N --lto-jobs M` — override compile / ThinLTO link parallelism.

## CI & fallback release builder

- **Clean-room PR CI** ([`.github/workflows/ci.yml`](../.github/workflows/ci.yml)): runs on GitHub runners for PRs and ephemeral Proxmox LXC runners (`[self-hosted, linux, x64, proxmox]`) for pushes to `main` with zero game material. Builds `ee_core` and `derive_core`, runs the full engine, Affogato, and release-script Python test suites, validates `game.json` / `settings.json` / `gen_settings_assets.py`, and builds & runs `ps2host_tests` and `ps2gpu_tests` (on Mesa lavapipe).
- **Manual fallback release builder** ([`.github/workflows/release-build.yml`](../.github/workflows/release-build.yml)): triggered manually via `workflow_dispatch` on `[self-hosted, linux, x64, proxmox]` (tag pushes no longer auto-trigger it).
  - Toggleable artifacts: **Linux `.tar.gz`**, **Linux `.AppImage`**, and **Windows `.zip`** (via `win_cross.py`), plus `SHA256SUMS.txt` and optional draft GitHub Release publishing.
  - **Runner setup**: on the Proxmox runner host (`gh-runner-pool`), `SLUS_202.49` and `vu_programs.txt` live under `/var/lib/gh-runner-pool/repo-files/Zexyen/Deimos/opt/ac2aa/` and are pushed into `/opt/ac2aa/` only for `Zexyen/Deimos` jobs (or override with repository variables `AC2AA_ELF_PATH` / `AC2AA_DISC_PATH` / `AC2AA_VU_MANIFEST_PATH`). `/var/cache/gh-runner` persists `verdicts.json`, `deps/`, and `xwin/` across ephemeral runs.
  - `games/ac2aa/extracted/` and `games/ac2aa/src/` are scrubbed in an `always()` cleanup step at the end of every run.

## Manual step-by-step build (advanced)

### 1. Prepare metadata

1. Bump `"version"` in [`games/ac2aa/game.json`](../games/ac2aa/game.json) (e.g. `"0.1.0-alpha"`).
2. Update `Known issues` in [`games/ac2aa/port/release/README.txt`](../games/ac2aa/port/release/README.txt).
3. Ensure `games/ac2aa/build/port/icon.ico` does **not** exist—`package.py` refuses disc-derived icons and embeds the original Deimos icon at [`games/ac2aa/port/icon.ico`](../games/ac2aa/port/icon.ico).

### 2. Generate verified lifted sources and VU1 manifest

```sh
python engine/tools/isotool.py extract "Armored Core 2 - Another Age (USA).iso" SLUS_202.49 -o games/ac2aa/extracted/
python engine/tools/analyze.py    --game games/ac2aa
python engine/tools/signatures.py --game games/ac2aa name
python engine/tools/lift.py       --game games/ac2aa --structure --emit --csv
```

Record VU1 microprograms across scripted runs (and manual mission play) so `port.py` compiles them ahead of time via `vurecomp.py`:

```sh
python engine/tools/port.py --game games/ac2aa build
# Run with --vu-interpret --vu-record games/ac2aa/build/vu_programs.txt across missions/menus
```

### 3. Build and package Windows (x64 AVX2 + SSE4.1)

**From Linux (recommended — Vulkan-only, uses `clang-cl` + `lld-link` + `llvm-rc` + `xwin`):**

```sh
python engine/tools/win_cross.py setup                        # one-time: downloads MSVC CRT & Windows SDK
python engine/tools/win_cross.py --game games/ac2aa build
python engine/tools/win_cross.py --game games/ac2aa build --sse4
python engine/tools/win_cross.py --game games/ac2aa package
```

**Or natively on Windows (includes optional D3D11 fallback & PGO):**

```sh
python engine/tools/port.py --game games/ac2aa build            # or `pgo` once port/runs/*.args exist
python engine/tools/port.py --game games/ac2aa build --sse4
python engine/tools/package.py --game games/ac2aa
```

Output: `games/ac2aa/build/release/AC2AA-PC-<version>-windows-x64.zip`

### 4. Build and package Linux (x64 AVX2 + SSE4.1)

Using Docker ([`engine/tools/linux.py`](../engine/tools/linux.py)) for Ubuntu 22.04 / glibc 2.35 compatibility (or pass `--native` on an Ubuntu 22.04 host without Docker):

```sh
python engine/tools/linux.py --game games/ac2aa build
python engine/tools/linux.py --game games/ac2aa build --sse4
python engine/tools/package.py --game games/ac2aa --platform linux --format tar.gz    # .tar.gz only (default)
python engine/tools/package.py --game games/ac2aa --platform linux --format appimage  # .AppImage only
python engine/tools/package.py --game games/ac2aa --platform linux --format all       # both .tar.gz and .AppImage
```

Outputs:
- `games/ac2aa/build/release/AC2AA-PC-<version>-linux-x64.tar.gz`
- `games/ac2aa/build/release/AC2AA-PC-<version>-linux-x64.AppImage`

`package.py` automatically downloads and SHA-256-verifies `appimagetool` (`1.9.1`) into `~/.local/bin/appimagetool` if it is not already on `PATH` or set via `PS2_APPIMAGETOOL` / `--appimagetool`, and runs it with `APPIMAGE_EXTRACT_AND_RUN=1` so FUSE is not required in CI or containers.

`package.py` automatically verifies that:
- C/C++ runtimes are statically linked (pure-Python PE32+ import parser on Windows binaries—works on both Linux and Windows—and ELF `DT_NEEDED` parser on Linux).
- No local developer/container paths are embedded in the binaries.
- No disc-derived icon (`build/port/icon.ico`) was bundled.
- All third-party notices are present.

### 5. Publish to GitHub Releases

1. Tag the commit `v<version>` (matching `game.json`'s `"version"`).
2. Create a GitHub Release on `Zexyen/Deimos` for tag `v<version>` and attach both archives (plus SHA-256 checksums for the release zips).

## Using Affogato with a release build

Launching `ac2aa(.exe)` directly opens the built-in Affogato launcher right inside the game's native window (disc setup with SHA-256 verification, HD/custom texture mods, and all settings) and transitions straight into the game in the same window on **SORTIE** (pass `--no-launcher` to skip straight to the game).

For developers who also want the browser-based build pipeline frontend:

```sh
python launcher/affogato.py --release --exe /path/to/ac2aa
```

Affogato also enters release mode automatically whenever `engine/tools/port.py` is absent.
