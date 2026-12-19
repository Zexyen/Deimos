/*
 * Armored Core 2: Another Age (Deimos): Armored Core 2 (Phobos) save & emblem import.
 *
 * AC2:AA natively supports importing Armored Core 2 (SLUS-20014) game saves
 * (/BASLUS-20014S*) via LOAD GAME -> CONVERT DATA (AC2) and AC2 emblems
 * (/BASLUS-20014E*) via SYSTEM -> EMBLEM_LOAD. Because Phobos and Deimos keep
 * separate virtual PS2 memory cards (e.g. ~/.local/share/ac2/memcard vs
 * ~/.local/share/ac2aa/memcard on Linux AppImages, or separate portable folders),
 * this module discovers Phobos's memory card (or a user-selected AC2 save folder)
 * and exposes its /BASLUS-20014* entries read-only on Memory Card Slot 1
 * alongside Deimos's own /BASLUS-20249* saves.
 */

#ifndef AC2AA_AC2_SAVE_IMPORT_H
#define AC2AA_AC2_SAVE_IMPORT_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ac2 {

// Metadata decoded from a single Armored Core 2 (SLUS-20014) save or emblem folder.
struct Ac2SaveEntry {
    std::string folder_name;  // e.g. "BASLUS-20014S00" or "BASLUS-20014E00"
    std::string host_path;    // absolute host path to the save directory
    bool is_emblem = false;   // true for BASLUS-20014E*, false for BASLUS-20014S*
    bool from_local = false;  // true if already inside Deimos's own memcard/
    bool header_ok = false;   // payload file exists and passes basic size/header checks
    std::string pilot_name;   // decoded ASCII pilot name (game saves only)
    std::uint32_t credits = 0;
    std::uint16_t sorties = 0;
};

enum class Ac2SaveSourceKind {
    kNone,
    kLocalMemcard,  // BASLUS-20014* already present in Deimos's own memcard/
    kAutoPhobos,    // auto-detected Phobos / XDG / sibling memcard
    kCustom,        // explicitly set via ac2_save_dir setting or env override
};

struct Ac2SaveDiscovery {
    Ac2SaveSourceKind kind = Ac2SaveSourceKind::kNone;
    std::string configured_path;     // raw ac2_save_dir setting (if set)
    std::string source_dir;          // resolved root directory holding BASLUS-20014* (or the single save dir)
    bool single_folder_mode = false; // true when source_dir itself is a BASLUS-20014* folder
    std::vector<Ac2SaveEntry> entries;
    int save_count = 0;
    int emblem_count = 0;

    bool HasAny() const { return !entries.empty(); }
};

// Environment inputs for discovery (defaults to real process env when empty/null).
struct Ac2DiscoveryEnv {
    std::string player_dir;        // Deimos player dir (parent of Deimos's memcard/)
    std::string exe_dir;           // Deimos executable dir
    std::string deimos_memcard;    // explicit Deimos memcard/ dir (defaults to player_dir/memcard)
    std::string configured_dir;    // ac2_save_dir setting value
    std::string env_override;      // DEIMOS_AC2_SAVE_DIR / AC2_SAVE_DIR
    std::string xdg_data_home;     // $XDG_DATA_HOME
    std::string home_dir;          // $HOME
    std::string appimage_path;     // $APPIMAGE
};

// Returns true for valid AC2 save/emblem folder names ("BASLUS-20014S*" or "BASLUS-20014E*").
bool IsAc2SaveFolderName(const std::string& name, bool* is_emblem = nullptr);

// Decode Shift-JIS AC2 pilot name bytes (up to max_len) to printable ASCII.
std::string DecodeAc2PilotName(const std::uint8_t* bytes, std::size_t max_len);

// Inspect a single BASLUS-20014S* or BASLUS-20014E* directory and decode header info.
bool InspectAc2SaveFolder(const std::string& folder_path, bool from_local, Ac2SaveEntry* out);

// Normalize any user-supplied path (memcard/, Phobos root dir, or single BASLUS-20014* dir).
// Returns true if the path exists and can act as a root or single save folder.
bool NormalizeAc2SavePath(const std::string& raw_path, std::string* out_resolved, bool* out_single_folder);

// Discover AC2 saves/emblems across configured path, Phobos default locations, and Deimos's local memcard/.
Ac2SaveDiscovery DiscoverAc2Saves(const Ac2DiscoveryEnv& env);

// Convenience overload using current process environment and ps2host settings.
Ac2SaveDiscovery DiscoverAc2SavesFromHost(const std::string& player_dir = "",
                                          const std::string& exe_dir = "",
                                          const std::string& deimos_memcard = "");

// Format a short human-readable summary of discovered AC2 saves for the launcher UI.
std::string FormatAc2SaveSummary(const Ac2SaveDiscovery& info);

// Native cross-platform folder picker for choosing a Phobos / AC2 save directory.
std::string BrowseForAc2SaveFolder(const std::string& title);

// Type matching ps2host::RpcServer for standalone testing of the mcserv wrapper.
using McservRpcFn = std::function<std::vector<std::uint8_t>(std::uint32_t, const std::vector<std::uint8_t>&)>;

// Wrap an existing libmc RPC server (0x80000400) so Slot 1 reads /BASLUS-20014*
// from `external_source` (read-only) whenever not already present in `local_memcard`.
// Exposed for unit testing; runtime hooks install this automatically on sceMcInit.
McservRpcFn MakeAc2OverlayMcserv(McservRpcFn base_server,
                                 std::function<std::string()> local_memcard_fn,
                                 std::function<Ac2SaveDiscovery()> discovery_fn);

// Register the SLUS_202.49 sceMcInit (F_002D05B0) hook that installs the AC2 save
// read-through overlay over ps2host's mcserv RPC server.
void RegisterAc2SaveImportOverrides();

}  // namespace ac2

#endif  // AC2AA_AC2_SAVE_IMPORT_H
