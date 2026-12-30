/*
 * Armored Core 2: Another Age: brings PS2 saves into the port's memory card folder.
 *
 * A card image (.mcd, .mc2, .ps2) or a .psu dropped into memcard/ is unpacked
 * into the folder-per-save layout the port reads, when the game sets up its
 * memory card library. Phobos's own saves are ac2_save_import.h's.
 */

#ifndef AC2AA_SAVE_IMPORT_H
#define AC2AA_SAVE_IMPORT_H

#include <filesystem>
#include <string>
#include <vector>

namespace ac2 {

/* Unpacks every card image and .psu lying directly in `card`, then moves the
   originals to `card`-imported. Saves already there are never overwritten.
   `taken` are save names to leave free, as one in `card` would hide them.
   Returns how many saves were added. */
int ImportSaves(const std::filesystem::path& card, const std::vector<std::string>& taken = {});

}  // namespace ac2

#endif  /* AC2AA_SAVE_IMPORT_H */
