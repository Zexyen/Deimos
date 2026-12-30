Armored Core 2: Another Age (Deimos) - PC port, version {version}
=================================================================

An unofficial, fan-made native PC port of Armored Core 2: Another Age (PS2,
NTSC-U, SLUS-202.49). The game's PS2 program was statically recompiled to C++
and compiled for modern PCs; it runs natively on your machine, not in an
emulator.

This download contains NO game assets or disc data. You need your own copy of
the game: an ISO disc image you dumped from your own Armored Core 2: Another
Age (USA) disc (SLUS-202.49). Nothing of the game - no textures, models,
sounds, music, movies or disc files - is included, and none is downloaded.

Not affiliated with, endorsed by or sponsored by FromSoftware or Sony
Interactive Entertainment. Armored Core is a trademark of FromSoftware, Inc.
and all other trademarks belong to their owners.

This is an EARLY DEVELOPMENT build: expect bugs and incomplete features.


What you need
-------------

* Windows 10/11 (64-bit) or Linux (x86-64)
* A 64-bit CPU with AVX2 (an SSE4.1 fallback binary, ac2aa-sse4, is included
  and started automatically on older CPUs)
* A GPU with Vulkan 1.1 or later
* Your own disc image of Armored Core 2: Another Age (USA), SLUS-202.49 (.iso,
  .chd, or .cue/.bin)


Getting started
---------------

1. Extract this archive somewhere writable (on Windows, avoid Program Files):
   the port keeps its settings, saves and logs beside the executable. On Linux,
   if the install folder is read-only (or when running the .AppImage), player
   files go in ~/.local/share/ac2aa.
2. Run ac2aa.exe (Windows), ./ac2aa (Linux .tar.gz), or mark the AppImage
   executable and launch it (chmod +x AC2AA-PC-*.AppImage && ./AC2AA-PC-*.AppImage).
   On first launch, choose your Armored Core 2: Another Age (USA) disc image
   (or place it beside the executable / .AppImage); the port verifies
   SLUS_202.49 before booting and remembers the path in pc_settings.ini.

Shortcuts:
  F9 (or L3 + R3)   Open the in-game PC settings panel
  F1                Toggle FPS counter
  Alt+Enter         Toggle fullscreen


Importing Armored Core 2 (Phobos) saves
---------------------------------------

Deimos automatically detects Armored Core 2 saves and emblems from Phobos
(~/.local/share/ac2/memcard on Linux AppImage, or sibling Phobos/AC2-PC
folders for portable installs). You can also point to any Phobos or PS2
memcard folder in the launcher under ASSEMBLY -> AC2 SAVE DATA (or set
ac2_save_dir in pc_settings.ini).

Detected saves appear read-only on Memory Card Slot 1 in-game under
LOAD GAME -> CONVERT DATA (AC2) and SYSTEM -> EMBLEM_LOAD. Your original
Phobos save files are never modified.


Files beside the executable
---------------------------

  pc_settings.ini   Your settings and the path to your disc image
  memcard/          Virtual PS2 memory card (game saves)
                    To bring over PS2 saves, copy a card image (.mcd, .mc2, .ps2)
                    or a .psu in here and start the game (USA saves only)
  memcard-imported/ The files your imported saves came from
  texture pack/     Optional HD texture replacement pack folder
  ac2aa.log         Last run log (attach this when reporting bugs)
  ac2aa.prev.log    Previous run log (preserved if a run crashes or hangs)


Source and bug reports
----------------------

Source code (original engine and port code only, no game material):
  https://github.com/Zexyen/Deimos


Licences
--------

Third-party licences are in THIRD-PARTY-NOTICES.txt.
