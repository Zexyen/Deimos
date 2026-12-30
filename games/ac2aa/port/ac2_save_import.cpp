/*
 * Armored Core 2: Another Age (Deimos): Armored Core 2 (Phobos) save & emblem import.
 */

#include "ac2_save_import.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <system_error>
#include <utility>
#include <vector>

#include "ps2host/host.h"
#include "ps2host/mc2.h"
#include "ps2host/memory.h"
#include "ps2host/platform.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"
#include "save_import.h"

#ifdef _WIN32
#include <shobjidl.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

extern void F_002D05B0(lifted::Context& c);

namespace ac2 {
namespace {

namespace fs = std::filesystem;

constexpr u32 kAddrSceMcInit = 0x002D05B0u;
constexpr u32 kMcservRpcSid = 0x80000400u;

constexpr s32 kNoEntry = -4;
constexpr s32 kRefused = -5;
constexpr s32 kTooMany = -7;

// Virtual file descriptor range for external read-only AC2 save files.
// engine/host/src/mcserv.cpp allocates descriptors 0..31; libmc passes fd
// opaquely to mcserv RPCs and only checks fd >= 0.
constexpr s32 kVirtualFdBase = 0x4000;
constexpr s32 kVirtualFdLimit = 32;

// Armored Core 2 (SLUS-20014) game save payload header constants.
constexpr u32 kAc2SavePayloadSize = 0x7430u;  // 29744 bytes
constexpr u64 kAc2SaveMinFileSize = 0x7460u;  // 29792 bytes (4-byte size + payload + 44-byte footer)
constexpr std::size_t kAc2PilotNameOffset = 0x34u;
constexpr std::size_t kAc2PilotNameMaxBytes = 32u;

std::string EnvStr(const char* name) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string();
}

std::string Trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

fs::path CanonicalOrLexical(const fs::path& p) {
    if (p.empty()) return {};
    std::error_code ec;
    const fs::path c = fs::weakly_canonical(p, ec);
    return ec ? p.lexically_normal() : c;
}

bool SamePath(const fs::path& a, const fs::path& b) {
    if (a.empty() || b.empty()) return false;
    return CanonicalOrLexical(a) == CanonicalOrLexical(b);
}

bool StartsWith(const std::string& s, const char* prefix) {
    const std::size_t n = std::strlen(prefix);
    return s.size() >= n && std::memcmp(s.data(), prefix, n) == 0;
}

bool MatchesWildcard(const char* pattern, const char* name) {
    if (!*pattern) return !*name;
    if (*pattern == '*') return MatchesWildcard(pattern + 1, name) || (*name && MatchesWildcard(pattern, name + 1));
    if (!*name) return false;
    return (*pattern == '?' || *pattern == *name) && MatchesWildcard(pattern + 1, name + 1);
}

u32 ReadLe32(const u8* p) {
    return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24);
}

u16 ReadLe16(const u8* p) {
    return u16(u16(p[0]) | (u16(p[1]) << 8));
}

u32 At(const std::vector<u8>& data, std::size_t offset) {
    u32 value = 0;
    if (offset + 4 <= data.size()) std::memcpy(&value, &data[offset], 4);
    return value;
}

std::vector<u8> Result(s32 value) {
    std::vector<u8> out(4);
    std::memcpy(out.data(), &value, 4);
    return out;
}

std::string PathAt(const std::vector<u8>& data, std::size_t offset) {
    std::string path;
    for (std::size_t i = offset; i < data.size() && data[i]; ++i) path += char(data[i]);
    return path;
}

// Split a card path into clean components; returns false if any component is "..".
bool SplitCardPath(const std::string& card_path, std::vector<std::string>* parts) {
    parts->clear();
    std::size_t at = 0;
    while (at <= card_path.size()) {
        std::size_t end = card_path.find('/', at);
        if (end == std::string::npos) end = card_path.size();
        const std::string part = card_path.substr(at, end - at);
        at = end + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") return false;
        parts->push_back(part);
    }
    return true;
}

bool IsAc2GetDirRequest(const std::string& card_path, std::string* out_pattern) {
    std::size_t at = 0;
    while (at < card_path.size() && card_path[at] == '/') ++at;
    const std::string rest = card_path.substr(at);
    if (rest.find('/') != std::string::npos) return false;
    if (!StartsWith(rest, "BASLUS-20014")) return false;
    if (out_pattern) *out_pattern = rest;
    return true;
}

void PutDate(u8* out, const fs::path& path) {
    std::error_code error;
    std::time_t when = std::time(nullptr);
    const auto stamp = fs::last_write_time(path, error);
    if (!error) {
        when = std::chrono::system_clock::to_time_t(
            std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                stamp - fs::file_time_type::clock::now() + std::chrono::system_clock::now()));
    }
    std::tm t{};
#ifdef _WIN32
    localtime_s(&t, &when);
#else
    localtime_r(&when, &t);
#endif
    out[0] = 0;
    out[1] = u8(t.tm_sec);
    out[2] = u8(t.tm_min);
    out[3] = u8(t.tm_hour);
    out[4] = u8(t.tm_mday);
    out[5] = u8(t.tm_mon + 1);
    const u16 year = u16(t.tm_year + 1900);
    std::memcpy(out + 6, &year, 2);
}

void PutDirEntry(u32 address, const fs::path& path, const std::string& name) {
    std::error_code error;
    u8 entry[64] = {};
    PutDate(entry, path);
    PutDate(entry + 8, path);
    const bool directory = fs::is_directory(path, error);
    const u32 size = directory ? 0u : u32(fs::file_size(path, error));
    const u16 attributes = directory ? 0x8427u : 0x8417u;
    std::memcpy(entry + 0x10, &size, 4);
    std::memcpy(entry + 0x14, &attributes, 2);
    std::memcpy(entry + 0x20, name.c_str(), std::min<std::size_t>(name.size(), 31));
    ps2host::Memory& m = ps2host::GuestMemory();
    for (u32 i = 0; i < 64; ++i) m.Write(address + i, entry[i], 1);
}

// Scan a directory (or single BASLUS-20014* folder) for AC2 saves/emblems.
void ScanSourceDirectory(const fs::path& dir, bool single_folder, bool from_local,
                         std::vector<Ac2SaveEntry>* out) {
    if (dir.empty()) return;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    if (single_folder) {
        Ac2SaveEntry e;
        if (InspectAc2SaveFolder(dir.u8string(), from_local, &e)) {
            out->push_back(std::move(e));
        }
        return;
    }
    for (auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        Ac2SaveEntry e;
        if (InspectAc2SaveFolder(it->path().u8string(), from_local, &e)) {
            out->push_back(std::move(e));
        }
    }
}

bool DirectoryHasAc2Saves(const fs::path& dir) {
    std::vector<Ac2SaveEntry> found;
    ScanSourceDirectory(dir, false, false, &found);
    return !found.empty();
}

void AddCandidate(std::vector<fs::path>* list, std::set<fs::path>* seen, const fs::path& candidate) {
    if (candidate.empty()) return;
    const fs::path norm = CanonicalOrLexical(candidate);
    if (seen->insert(norm).second) {
        list->push_back(candidate);
    }
}

void AppendSiblingCandidates(std::vector<fs::path>* list, std::set<fs::path>* seen, const fs::path& base_dir) {
    if (base_dir.empty()) return;
    const fs::path parent = CanonicalOrLexical(base_dir).parent_path();
    if (parent.empty() || parent == base_dir) return;

    static const char* const kKnownNames[] = {
        "ac2", "Phobos", "phobos", "AC2-PC", "AC2", "Armored Core 2",
    };
    for (const char* name : kKnownNames) {
        AddCandidate(list, seen, parent / name / "memcard");
    }

    // Bounded 1-level scan of sibling folders (handles versioned folders like
    // AC2-PC-0.1.4-windows-x64 or RecompLauncher sibling game data dirs).
    std::error_code ec;
    int scanned = 0;
    for (auto it = fs::directory_iterator(parent, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::directory_iterator() && scanned < 128; it.increment(ec)) {
        ++scanned;
        if (!it->is_directory(ec)) continue;
        const std::string name = it->path().filename().u8string();
        if (name.empty() || name[0] == '.') continue;
        const fs::path mc = it->path() / "memcard";
        if (fs::is_directory(mc, ec)) {
            AddCandidate(list, seen, mc);
        }
    }
}

void MergeEntries(std::vector<Ac2SaveEntry>* dst, const std::vector<Ac2SaveEntry>& local_entries,
                  const std::vector<Ac2SaveEntry>& external_entries) {
    std::map<std::string, Ac2SaveEntry> merged;
    for (const Ac2SaveEntry& e : external_entries) {
        merged[e.folder_name] = e;
    }
    // Local Deimos memcard entries always take precedence over external overlay entries.
    for (const Ac2SaveEntry& e : local_entries) {
        merged[e.folder_name] = e;
    }
    dst->clear();
    dst->reserve(merged.size());
    for (auto& kv : merged) {
        dst->push_back(std::move(kv.second));
    }
}

void RecountDiscovery(Ac2SaveDiscovery* info) {
    info->save_count = 0;
    info->emblem_count = 0;
    for (const Ac2SaveEntry& e : info->entries) {
        if (e.is_emblem) ++info->emblem_count;
        else ++info->save_count;
    }
}

bool g_mcserv_wrapped = false;

void SceMcInitOverride(lifted::Context& c) {
    if (!g_mcserv_wrapped) {
        ps2host::RpcServer base = ps2host::HostRpcServer(kMcservRpcSid);
        if (base) {
            auto local_fn = []() -> std::string { return ps2host::mc2::CardDirectory(); };
            auto disc_fn = []() -> Ac2SaveDiscovery {
                const std::string local_mc = ps2host::mc2::CardDirectory();
                std::string player_dir;
                if (!local_mc.empty()) {
                    player_dir = fs::u8path(local_mc).parent_path().u8string();
                } else if (!ps2host::SettingsPath().empty()) {
                    player_dir = fs::u8path(ps2host::SettingsPath()).parent_path().u8string();
                }
                return DiscoverAc2SavesFromHost(player_dir, "", local_mc);
            };
            ps2host::RegisterRpcServer(kMcservRpcSid,
                                       MakeAc2OverlayMcserv(std::move(base), local_fn, disc_fn));
            g_mcserv_wrapped = true;
            if (!local_fn().empty()) {
                std::vector<std::string> phobos;
                for (const Ac2SaveEntry& e : disc_fn().entries)
                    if (!e.from_local) phobos.push_back(e.folder_name);
                ImportSaves(fs::u8path(local_fn()), phobos);
            }
            const Ac2SaveDiscovery info = disc_fn();
            if (info.HasAny()) {
                std::fprintf(stderr, "[ac2-import] ready: %s (%s)\n",
                             FormatAc2SaveSummary(info).c_str(),
                             info.source_dir.empty() ? "local memcard" : info.source_dir.c_str());
            }
        }
    }
    F_002D05B0(c);
}

}  // namespace

bool IsAc2SaveFolderName(const std::string& name, bool* is_emblem) {
    if (name.size() < 14) return false;
    for (char ch : name) {
        if (ch == '/' || ch == '\\' || ch == '\0') return false;
    }
    if (StartsWith(name, "BASLUS-20014S")) {
        if (is_emblem) *is_emblem = false;
        return true;
    }
    if (StartsWith(name, "BASLUS-20014E")) {
        if (is_emblem) *is_emblem = true;
        return true;
    }
    return false;
}

std::string DecodeAc2PilotName(const std::uint8_t* bytes, std::size_t max_len) {
    if (!bytes || max_len == 0) return {};
    std::string out;
    std::size_t i = 0;
    while (i < max_len && bytes[i] != 0) {
        const u8 b0 = bytes[i];
        if (b0 >= 0x20 && b0 <= 0x7E) {
            out += char(b0);
            ++i;
            continue;
        }
        if (i + 1 < max_len && (b0 == 0x81 || b0 == 0x82)) {
            const u8 b1 = bytes[i + 1];
            if (b0 == 0x82) {
                if (b1 >= 0x4F && b1 <= 0x58) out += char('0' + (b1 - 0x4F));
                else if (b1 >= 0x60 && b1 <= 0x79) out += char('A' + (b1 - 0x60));
                else if (b1 >= 0x81 && b1 <= 0x9A) out += char('a' + (b1 - 0x81));
                else out += '?';
            } else {
                // Common Shift-JIS 0x81 punctuation used in AC2 pilot names.
                switch (b1) {
                    case 0x40: out += ' '; break;
                    case 0x43: out += ','; break;
                    case 0x44: out += '.'; break;
                    case 0x46: out += ':'; break;
                    case 0x47: out += ';'; break;
                    case 0x48: out += '?'; break;
                    case 0x49: out += '!'; break;
                    case 0x51: out += '_'; break;
                    case 0x5B: case 0x5D: case 0x7C: out += '-'; break;
                    case 0x5E: out += '/'; break;
                    case 0x69: out += '('; break;
                    case 0x6A: out += ')'; break;
                    case 0x6D: out += '['; break;
                    case 0x6E: out += ']'; break;
                    case 0x7B: out += '+'; break;
                    case 0x81: out += '='; break;
                    case 0x93: out += '%'; break;
                    case 0x94: out += '#'; break;
                    case 0x95: out += '&'; break;
                    case 0x96: out += '*'; break;
                    case 0x97: out += '@'; break;
                    default: out += '?'; break;
                }
            }
            i += 2;
            continue;
        }
        // Skip any other Shift-JIS lead byte pair cleanly.
        if (i + 1 < max_len && ((b0 >= 0x81 && b0 <= 0x9F) || (b0 >= 0xE0 && b0 <= 0xFC))) {
            out += '?';
            i += 2;
        } else {
            ++i;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool InspectAc2SaveFolder(const std::string& folder_path, bool from_local, Ac2SaveEntry* out) {
    std::error_code ec;
    const fs::path dir = fs::u8path(folder_path);
    if (!fs::is_directory(dir, ec)) return false;

    const std::string name = dir.filename().u8string();
    bool is_emblem = false;
    if (!IsAc2SaveFolderName(name, &is_emblem)) return false;

    const fs::path payload = dir / fs::u8path(name);
    if (!fs::is_regular_file(payload, ec)) return false;
    const u64 fsize = u64(fs::file_size(payload, ec));
    if (ec || fsize == 0) return false;

    Ac2SaveEntry entry;
    entry.folder_name = name;
    entry.host_path = dir.u8string();
    entry.is_emblem = is_emblem;
    entry.from_local = from_local;

    if (is_emblem) {
        entry.header_ok = (fsize >= 0x400u);
    } else {
        u8 hdr[0x80] = {};
        std::ifstream in(payload, std::ios::binary);
        in.read(reinterpret_cast<char*>(hdr), sizeof hdr);
        if (in.gcount() >= 0x54) {
            const u32 declared_size = ReadLe32(hdr + 0x00);
            entry.header_ok = (fsize >= kAc2SaveMinFileSize && declared_size == kAc2SavePayloadSize);
            entry.credits = ReadLe32(hdr + 0x04);
            entry.sorties = ReadLe16(hdr + 0x0C);
            entry.pilot_name = DecodeAc2PilotName(hdr + kAc2PilotNameOffset, kAc2PilotNameMaxBytes);
        }
    }

    if (out) *out = std::move(entry);
    return true;
}

bool NormalizeAc2SavePath(const std::string& raw_path, std::string* out_resolved, bool* out_single_folder) {
    if (out_resolved) out_resolved->clear();
    if (out_single_folder) *out_single_folder = false;

    std::string trimmed = Trim(raw_path);
    while (trimmed.size() > 1 && (trimmed.back() == '/' || trimmed.back() == '\\')) {
        trimmed.pop_back();
    }
    if (trimmed.empty()) return false;

    std::error_code ec;
    const fs::path p = fs::u8path(trimmed);
    if (!fs::is_directory(p, ec)) return false;

    // 1. Direct BASLUS-20014S* or BASLUS-20014E* save folder.
    Ac2SaveEntry single_check;
    if (InspectAc2SaveFolder(p.u8string(), false, &single_check)) {
        if (out_resolved) *out_resolved = p.u8string();
        if (out_single_folder) *out_single_folder = true;
        return true;
    }

    // 2. Directory directly containing BASLUS-20014* folders (e.g. memcard/ or PCSX2 folder card).
    if (DirectoryHasAc2Saves(p)) {
        if (out_resolved) *out_resolved = p.u8string();
        if (out_single_folder) *out_single_folder = false;
        return true;
    }

    // 3. Phobos root/data folder containing a memcard/ subfolder.
    const fs::path sub_mc = p / "memcard";
    if (fs::is_directory(sub_mc, ec)) {
        if (out_resolved) *out_resolved = sub_mc.u8string();
        if (out_single_folder) *out_single_folder = false;
        return true;
    }

    // 4. Existing directory with no AC2 saves yet (keep so UI can report 0 saves).
    if (out_resolved) *out_resolved = p.u8string();
    if (out_single_folder) *out_single_folder = false;
    return true;
}

Ac2SaveDiscovery DiscoverAc2Saves(const Ac2DiscoveryEnv& env) {
    Ac2SaveDiscovery info;
    info.configured_path = Trim(env.configured_dir);

    fs::path local_mc;
    if (!env.deimos_memcard.empty()) {
        local_mc = fs::u8path(env.deimos_memcard);
    } else if (!env.player_dir.empty()) {
        local_mc = fs::u8path(env.player_dir) / "memcard";
    }

    std::vector<Ac2SaveEntry> local_entries;
    if (!local_mc.empty()) {
        ScanSourceDirectory(local_mc, false, /*from_local=*/true, &local_entries);
    }

    // 1. Explicit override (env var takes precedence over pc_settings.ini ac2_save_dir).
    const std::string explicit_raw = !Trim(env.env_override).empty() ? Trim(env.env_override) : info.configured_path;
    if (!explicit_raw.empty()) {
        info.kind = Ac2SaveSourceKind::kCustom;
        std::string resolved;
        bool single_folder = false;
        std::vector<Ac2SaveEntry> ext_entries;
        if (NormalizeAc2SavePath(explicit_raw, &resolved, &single_folder)) {
            info.source_dir = resolved;
            info.single_folder_mode = single_folder;
            const fs::path ext_path = fs::u8path(resolved);
            if (single_folder || !SamePath(ext_path, local_mc)) {
                ScanSourceDirectory(ext_path, single_folder, /*from_local=*/false, &ext_entries);
            }
        }
        MergeEntries(&info.entries, local_entries, ext_entries);
        RecountDiscovery(&info);
        return info;
    }

    // 2. Auto-discovery: default Phobos AppImage/XDG location + sibling portable folders.
    std::vector<fs::path> candidates;
    std::set<fs::path> seen;

    if (!env.xdg_data_home.empty()) {
        AddCandidate(&candidates, &seen, fs::u8path(env.xdg_data_home) / "ac2" / "memcard");
    }
    if (!env.home_dir.empty()) {
        AddCandidate(&candidates, &seen, fs::u8path(env.home_dir) / ".local" / "share" / "ac2" / "memcard");
    }
    if (!env.player_dir.empty()) {
        AppendSiblingCandidates(&candidates, &seen, fs::u8path(env.player_dir));
    }
    if (!env.exe_dir.empty()) {
        AppendSiblingCandidates(&candidates, &seen, fs::u8path(env.exe_dir));
    }
    if (!env.appimage_path.empty()) {
        const fs::path ai_dir = fs::u8path(env.appimage_path).parent_path();
        if (!ai_dir.empty()) {
            AddCandidate(&candidates, &seen, ai_dir / "ac2" / "memcard");
            AddCandidate(&candidates, &seen, ai_dir / "Phobos" / "memcard");
            AddCandidate(&candidates, &seen, ai_dir / "AC2-PC" / "memcard");
            AppendSiblingCandidates(&candidates, &seen, ai_dir);
        }
    }

    std::vector<Ac2SaveEntry> ext_entries;
    for (const fs::path& cand : candidates) {
        if (!local_mc.empty() && SamePath(cand, local_mc)) continue;
        std::vector<Ac2SaveEntry> probed;
        ScanSourceDirectory(cand, false, /*from_local=*/false, &probed);
        if (!probed.empty()) {
            info.kind = Ac2SaveSourceKind::kAutoPhobos;
            info.source_dir = cand.u8string();
            info.single_folder_mode = false;
            ext_entries = std::move(probed);
            break;
        }
    }

    MergeEntries(&info.entries, local_entries, ext_entries);
    RecountDiscovery(&info);
    if (info.kind == Ac2SaveSourceKind::kNone && !local_entries.empty()) {
        info.kind = Ac2SaveSourceKind::kLocalMemcard;
        info.source_dir = local_mc.u8string();
    }
    return info;
}

Ac2SaveDiscovery DiscoverAc2SavesFromHost(const std::string& player_dir,
                                          const std::string& exe_dir,
                                          const std::string& deimos_memcard) {
    Ac2DiscoveryEnv env;
    env.player_dir = player_dir;
    env.exe_dir = exe_dir;
    env.deimos_memcard = deimos_memcard;
    env.configured_dir = ps2host::Setting("ac2_save_dir", "");
    env.env_override = EnvStr("DEIMOS_AC2_SAVE_DIR");
    if (env.env_override.empty()) env.env_override = EnvStr("AC2_SAVE_DIR");
    env.xdg_data_home = EnvStr("XDG_DATA_HOME");
    env.home_dir = EnvStr("HOME");
    env.appimage_path = EnvStr("APPIMAGE");
    return DiscoverAc2Saves(env);
}

std::string FormatAc2SaveSummary(const Ac2SaveDiscovery& info) {
    if (!info.HasAny()) {
        if (info.kind == Ac2SaveSourceKind::kCustom) {
            return "No AC2 saves (BASLUS-20014) found in the selected folder.";
        }
        return "No Armored Core 2 (Phobos) save data found.";
    }

    // Find the first game save to highlight its pilot name / stats.
    const Ac2SaveEntry* first_save = nullptr;
    for (const Ac2SaveEntry& e : info.entries) {
        if (!e.is_emblem) {
            first_save = &e;
            break;
        }
    }

    std::string out;
    if (info.save_count == 1 && first_save) {
        out = first_save->pilot_name.empty() ? first_save->folder_name : first_save->pilot_name;
        if (first_save->header_ok) {
            char extra[64];
            std::snprintf(extra, sizeof extra, " (Sortie %u, %uC)",
                          unsigned(first_save->sorties), unsigned(first_save->credits));
            out += extra;
        }
        if (info.emblem_count > 0) {
            out += " + " + std::to_string(info.emblem_count) +
                   (info.emblem_count == 1 ? " emblem" : " emblems");
        }
        return out;
    }

    if (info.save_count > 0) {
        out = std::to_string(info.save_count) + (info.save_count == 1 ? " save" : " saves");
        if (first_save && !first_save->pilot_name.empty()) {
            out += " (" + first_save->pilot_name + (info.save_count > 1 ? ", ..." : "") + ")";
        }
    }
    if (info.emblem_count > 0) {
        if (!out.empty()) out += " \xc2\xb7 ";
        out += std::to_string(info.emblem_count) + (info.emblem_count == 1 ? " emblem" : " emblems");
    }
    return out;
}

std::string BrowseForAc2SaveFolder(const std::string& title) {
#if defined(__ANDROID__)
    (void)title;
    return {};
#elif defined(_WIN32)
    std::string chosen;
    const HRESULT hr_init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool did_init = SUCCEEDED(hr_init);
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog,
                                   reinterpret_cast<void**>(&dialog))) &&
        dialog) {
        DWORD opts = 0;
        if (SUCCEEDED(dialog->GetOptions(&opts))) {
            dialog->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        if (!title.empty()) {
            std::wstring wtitle(title.begin(), title.end());
            dialog->SetTitle(wtitle.c_str());
        }
        if (SUCCEEDED(dialog->Show(nullptr))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                PWSTR wpath = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wpath)) && wpath) {
                    const fs::path p(wpath);
                    chosen = p.u8string();
                    CoTaskMemFree(wpath);
                }
                item->Release();
            }
        }
        dialog->Release();
    }
    if (did_init) CoUninitialize();
    return chosen;
#else
    const std::string prompt = title.empty() ? "Choose your Armored Core 2 (Phobos) save folder" : title;
    const char* home = std::getenv("HOME");
    auto run_picker = [](const std::vector<std::string>& argv, std::string* out) -> bool {
        int fds[2];
        if (pipe(fds) != 0) return false;
        const pid_t pid = fork();
        if (pid < 0) {
            close(fds[0]);
            close(fds[1]);
            return false;
        }
        if (pid == 0) {
            close(fds[0]);
            dup2(fds[1], STDOUT_FILENO);
            close(fds[1]);
            const int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > STDERR_FILENO) close(devnull);
            }
            std::vector<char*> args;
            args.reserve(argv.size() + 1);
            for (const std::string& s : argv) args.push_back(const_cast<char*>(s.c_str()));
            args.push_back(nullptr);
            execvp(args[0], args.data());
            _exit(127);
        }
        close(fds[1]);
        std::string captured;
        char chunk[512];
        ssize_t n = 0;
        while ((n = read(fds[0], chunk, sizeof chunk)) > 0) captured.append(chunk, std::size_t(n));
        close(fds[0]);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        if (WIFEXITED(status) && WEXITSTATUS(status) == 127) return false;
        while (!captured.empty() && (captured.back() == '\n' || captured.back() == '\r')) captured.pop_back();
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) *out = captured;
        else out->clear();
        return true;
    };
    std::string chosen;
    if (run_picker({"zenity", "--file-selection", "--directory", "--title=" + prompt}, &chosen)) {
        return chosen;
    }
    if (run_picker({"kdialog", "--getexistingdirectory", home && *home ? std::string(home) : std::string("."),
                    "--title", prompt},
                   &chosen)) {
        return chosen;
    }
    return {};
#endif
}

McservRpcFn MakeAc2OverlayMcserv(McservRpcFn base_server,
                                 std::function<std::string()> local_memcard_fn,
                                 std::function<Ac2SaveDiscovery()> discovery_fn) {
    struct VirtualFile {
        fs::path host_path;
        u32 position = 0;
    };
    struct DirItem {
        std::string name;
        fs::path host_path;
    };
    struct OverlayState {
        std::map<s32, VirtualFile> files;
        bool listing_active = false;
        std::vector<DirItem> listing;
        std::size_t listed = 0;
    };

    auto state = std::make_shared<OverlayState>();

    return [base = std::move(base_server),
            local_fn = std::move(local_memcard_fn),
            disc_fn = std::move(discovery_fn),
            state](u32 procedure, const std::vector<u8>& data) -> std::vector<u8> {
        const bool log_mc = std::getenv("PS2HOST_MC_LOG") != nullptr;
        std::error_code ec;

        // 0xFE: init - clear overlay descriptors/listings and forward.
        if (procedure == 0xFEu) {
            state->files.clear();
            state->listing_active = false;
            state->listing.clear();
            state->listed = 0;
            return base(procedure, data);
        }

        // 0x03 close / 0x04 seek / 0x05 read / 0x06 write / 0x0A flush on virtual fds.
        if (procedure == 0x03u || procedure == 0x04u || procedure == 0x05u ||
            procedure == 0x06u || procedure == 0x0Au) {
            const s32 fd = s32(At(data, 0));
            if (fd >= kVirtualFdBase) {
                auto it = state->files.find(fd);
                if (procedure == 0x03u) {
                    state->files.erase(fd);
                    if (log_mc) std::fprintf(stderr, "[mc/ac2] close fd=%d -> 0\n", int(fd));
                    return Result(0);
                }
                if (procedure == 0x0Au) return Result(0);
                if (procedure == 0x06u) return Result(kRefused);  // strictly read-only
                if (it == state->files.end()) return Result(kNoEntry);

                if (procedure == 0x04u) {
                    const s32 offset = s32(At(data, 0x10));
                    const u32 origin = At(data, 0x14);
                    const s64 fsize = s64(fs::file_size(it->second.host_path, ec));
                    s64 to = origin == 0 ? offset
                           : origin == 1 ? s64(it->second.position) + offset
                                         : fsize + offset;
                    if (to < 0) to = 0;
                    it->second.position = u32(to);
                    if (log_mc) std::fprintf(stderr, "[mc/ac2] seek fd=%d -> %d\n", int(fd), int(to));
                    return Result(s32(to));
                }

                // 0x05 read
                const u32 size = At(data, 0xC);
                const u32 buffer = At(data, 0x18);
                const u32 ends = At(data, 0x1C);
                std::ifstream in(it->second.host_path, std::ios::binary);
                in.seekg(it->second.position);
                std::vector<char> bytes(size);
                in.read(bytes.data(), std::streamsize(size));
                const u32 got = u32(in.gcount());
                ps2host::Memory& m = ps2host::GuestMemory();
                for (u32 i = 0; i < got; ++i) m.Write(buffer + i, u8(bytes[i]), 1);
                if (ends) {
                    for (u32 k = 0; k < 16; ++k) m.Write(ends + k, 0, 1);
                }
                it->second.position += got;
                if (log_mc) std::fprintf(stderr, "[mc/ac2] read fd=%d size=%u -> %u\n", int(fd), unsigned(size), unsigned(got));
                return Result(s32(got));
            }
            return base(procedure, data);
        }

        // 0x0D getdir: merge local Slot 1 + external AC2 source for /BASLUS-20014* queries.
        if (procedure == 0x0Du) {
            const u32 port = At(data, 0);
            const u32 slot = At(data, 4);
            const u32 go_on = At(data, 8);
            const s32 most = s32(At(data, 0xC));
            const u32 table = At(data, 0x10);
            const std::string name = PathAt(data, 0x14);

            if (go_on != 0 && state->listing_active && port == 0 && slot == 0) {
                s32 count = 0;
                while (state->listed < state->listing.size() && count < most) {
                    const DirItem& item = state->listing[state->listed++];
                    PutDirEntry(table + 64u * u32(count), item.host_path, item.name);
                    ++count;
                }
                if (log_mc) std::fprintf(stderr, "[mc/ac2] getdir (cont) -> %d\n", int(count));
                return Result(count);
            }

            state->listing_active = false;
            state->listing.clear();
            state->listed = 0;

            std::string pattern;
            std::vector<std::string> parts;
            const std::string local_mc = local_fn ? local_fn() : std::string();
            if (go_on == 0 && port == 0 && slot == 0 && !local_mc.empty()) {
                if (IsAc2GetDirRequest(name, &pattern)) {
                    const Ac2SaveDiscovery disc = disc_fn ? disc_fn() : Ac2SaveDiscovery{};
                    bool has_external = false;
                    for (const Ac2SaveEntry& e : disc.entries) {
                        if (!e.from_local) {
                            has_external = true;
                            break;
                        }
                    }
                    if (has_external) {
                        // Entries are already merged (local taking precedence) and sorted by folder_name.
                        for (const Ac2SaveEntry& e : disc.entries) {
                            if (MatchesWildcard(pattern.c_str(), e.folder_name.c_str())) {
                                state->listing.push_back({e.folder_name, fs::u8path(e.host_path)});
                            }
                        }
                        state->listing_active = true;
                        s32 count = 0;
                        while (state->listed < state->listing.size() && count < most) {
                            const DirItem& item = state->listing[state->listed++];
                            PutDirEntry(table + 64u * u32(count), item.host_path, item.name);
                            ++count;
                        }
                        if (log_mc) {
                            std::fprintf(stderr, "[mc/ac2] getdir \"%s\" -> %d (merged)\n", name.c_str(), int(count));
                        }
                        return Result(count);
                    }
                } else if (SplitCardPath(name, &parts) && parts.size() >= 2 && IsAc2SaveFolderName(parts[0])) {
                    // Subdirectory getdir inside an AC2 save folder (e.g. "/BASLUS-20014S00/icon.sys").
                    const fs::path local_folder = fs::u8path(local_mc) / fs::u8path(parts[0]);
                    if (!fs::is_directory(local_folder, ec)) {
                        const Ac2SaveDiscovery disc = disc_fn ? disc_fn() : Ac2SaveDiscovery{};
                        for (const Ac2SaveEntry& e : disc.entries) {
                            if (e.from_local || e.folder_name != parts[0]) continue;
                            fs::path dir_path = fs::u8path(e.host_path);
                            for (std::size_t i = 1; i + 1 < parts.size(); ++i) dir_path /= fs::u8path(parts[i]);
                            if (!fs::is_directory(dir_path, ec)) return Result(kNoEntry);
                            const std::string& sub_pat = parts.back();
                            if (MatchesWildcard(sub_pat.c_str(), ".")) state->listing.push_back({".", dir_path});
                            if (MatchesWildcard(sub_pat.c_str(), "..")) state->listing.push_back({"..", dir_path});
                            for (auto it = fs::directory_iterator(dir_path, ec);
                                 !ec && it != fs::directory_iterator(); it.increment(ec)) {
                                const std::string ename = it->path().filename().u8string();
                                if (MatchesWildcard(sub_pat.c_str(), ename.c_str())) {
                                    state->listing.push_back({ename, it->path()});
                                }
                            }
                            state->listing_active = true;
                            s32 count = 0;
                            while (state->listed < state->listing.size() && count < most) {
                                const DirItem& item = state->listing[state->listed++];
                                PutDirEntry(table + 64u * u32(count), item.host_path, item.name);
                                ++count;
                            }
                            if (log_mc) {
                                std::fprintf(stderr, "[mc/ac2] getdir \"%s\" -> %d (sub)\n", name.c_str(), int(count));
                            }
                            return Result(count);
                        }
                    }
                }
            }
            return base(procedure, data);
        }

        // 0x02 open: read-only open of /BASLUS-20014* falls through to external AC2 source
        // when not already present on Deimos's local Slot 1 memory card.
        if (procedure == 0x02u) {
            const u32 port = At(data, 0);
            const u32 slot = At(data, 4);
            const u32 mode = At(data, 8);
            const std::string name = PathAt(data, 0x14);
            const bool read_only = (mode & (2u | 0x40u | 0x200u | 0x400u)) == 0;
            const std::string local_mc = local_fn ? local_fn() : std::string();

            std::vector<std::string> parts;
            if (port == 0 && slot == 0 && read_only && !local_mc.empty() &&
                SplitCardPath(name, &parts) && !parts.empty() && IsAc2SaveFolderName(parts[0])) {
                // Check local Slot 1 memcard first so local files always win.
                fs::path local_path = fs::u8path(local_mc);
                for (const std::string& p : parts) local_path /= fs::u8path(p);
                if (!fs::is_regular_file(local_path, ec)) {
                    const Ac2SaveDiscovery disc = disc_fn ? disc_fn() : Ac2SaveDiscovery{};
                    for (const Ac2SaveEntry& e : disc.entries) {
                        if (e.from_local || e.folder_name != parts[0]) continue;
                        fs::path ext_path = fs::u8path(e.host_path);
                        for (std::size_t i = 1; i < parts.size(); ++i) ext_path /= fs::u8path(parts[i]);
                        if (fs::is_regular_file(ext_path, ec)) {
                            s32 fd = kVirtualFdBase;
                            while (state->files.count(fd)) ++fd;
                            if (fd >= kVirtualFdBase + kVirtualFdLimit) return Result(kTooMany);
                            state->files[fd] = {ext_path, 0};
                            if (log_mc) {
                                std::fprintf(stderr, "[mc/ac2] open \"%s\" -> fd=%d (%s)\n",
                                             name.c_str(), int(fd), ext_path.u8string().c_str());
                            }
                            return Result(fd);
                        }
                    }
                }
            }
            return base(procedure, data);
        }

        return base(procedure, data);
    };
}

void RegisterAc2SaveImportOverrides() {
    g_mcserv_wrapped = false;
    ps2host::Override(kAddrSceMcInit, SceMcInitOverride,
                      "AC2:AA save import: read-through /BASLUS-20014* from Phobos/AC2 memcard on Slot 1");
}

}  // namespace ac2
