/*
 * Unit tests for games/ac2aa/port/ac2_save_import.cpp (Armored Core 2 / Phobos
 * save discovery, header decoding, and read-through mcserv Slot 1 overlay).
 *
 * Build & run:
 *   clang++ -std=c++17 -Wall -Wextra -Werror \
 *       -Iengine/host/include -Iengine/runtime/include \
 *       games/ac2aa/port/ac2_save_import.cpp games/ac2aa/port/save_import.cpp \
 *       games/ac2aa/port/test_ac2_save_import.cpp \
 *       -o /tmp/test_ac2_save_import && /tmp/test_ac2_save_import
 */

#include "ac2_save_import.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#include "ps2host/host.h"
#include "ps2host/mc2.h"
#include "ps2host/memory.h"
#include "ps2host/run.h"
#include "ps2host/settings.h"

namespace fs = std::filesystem;

namespace {

ps2host::Memory g_mem;
std::map<u32, ps2host::GuestFunction> g_overrides;
std::map<u32, ps2host::RpcServer> g_rpc_servers;
std::map<std::string, std::string> g_settings;
std::string g_settings_path;
std::string g_card_dir;
int g_f002d05b0_calls = 0;

int g_failures = 0;

void Expect(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define EXPECT(x) Expect(static_cast<bool>(x), #x, __LINE__)

void WriteLe32(std::vector<u8>& buf, std::size_t off, u32 val) {
    buf[off + 0] = u8(val & 0xFFu);
    buf[off + 1] = u8((val >> 8) & 0xFFu);
    buf[off + 2] = u8((val >> 16) & 0xFFu);
    buf[off + 3] = u8((val >> 24) & 0xFFu);
}

void WriteLe16(std::vector<u8>& buf, std::size_t off, u16 val) {
    buf[off + 0] = u8(val & 0xFFu);
    buf[off + 1] = u8((val >> 8) & 0xFFu);
}

void PutReq32(std::vector<u8>& buf, std::size_t off, u32 val) {
    std::memcpy(&buf[off], &val, 4);
}

void PutReqPath(std::vector<u8>& buf, std::size_t off, const char* path) {
    const std::size_t n = std::strlen(path);
    std::memcpy(&buf[off], path, std::min<std::size_t>(n, buf.size() - off - 1));
}

s32 Res32(const std::vector<u8>& ans, std::size_t off = 0) {
    s32 v = 0;
    if (off + 4 <= ans.size()) std::memcpy(&v, &ans[off], 4);
    return v;
}

std::string ReadGuestStr(u32 addr, std::size_t max_len) {
    std::string s;
    for (std::size_t i = 0; i < max_len; ++i) {
        const char ch = char(g_mem.Read(addr + u32(i), 1));
        if (!ch) break;
        s += ch;
    }
    return s;
}

// Create a synthetic Armored Core 2 (SLUS-20014) game save folder.
fs::path MakeAc2Save(const fs::path& memcard_dir, const std::string& folder_name,
                     const std::vector<u8>& pilot_sjis, u32 credits, u16 sorties, u8 fill_byte = 0x5A) {
    const fs::path dir = memcard_dir / folder_name;
    fs::create_directories(dir);
    std::vector<u8> payload(0x7460u, fill_byte);
    WriteLe32(payload, 0x00, 0x7430u);
    WriteLe32(payload, 0x04, credits);
    WriteLe16(payload, 0x0C, sorties);
    std::memset(&payload[0x34], 0, 32);
    if (!pilot_sjis.empty()) {
        std::memcpy(&payload[0x34], pilot_sjis.data(), std::min<std::size_t>(pilot_sjis.size(), 31));
    }
    std::ofstream out(dir / folder_name, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(payload.data()), std::streamsize(payload.size()));
    std::ofstream icon(dir / "icon.sys", std::ios::binary | std::ios::trunc);
    icon.write("PS2D", 4);
    return dir;
}

fs::path MakeAc2Emblem(const fs::path& memcard_dir, const std::string& folder_name, u8 fill_byte = 0x33) {
    const fs::path dir = memcard_dir / folder_name;
    fs::create_directories(dir);
    std::vector<u8> payload(0x4440u, fill_byte);
    std::ofstream out(dir / folder_name, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(payload.data()), std::streamsize(payload.size()));
    std::ofstream icon(dir / "icon.sys", std::ios::binary | std::ios::trunc);
    icon.write("PS2D", 4);
    return dir;
}

}  // namespace

// Minimal stubs for ps2host symbols referenced by ac2_save_import.cpp.
void F_002D05B0(lifted::Context&) { ++g_f002d05b0_calls; }

namespace ps2host {

Memory::Memory() : rdram_(kRdramSize, 0u) {}

u64 Memory::Read(u32 address, u32 size) {
    const u32 phys = address & 0x01FFFFFFu;
    u64 v = 0;
    if (phys + size <= rdram_.size()) {
        std::memcpy(&v, rdram_.data() + phys, size);
    }
    return v;
}

void Memory::Write(u32 address, u64 value, u32 size) {
    const u32 phys = address & 0x01FFFFFFu;
    if (phys + size <= rdram_.size()) {
        std::memcpy(rdram_.data() + phys, &value, size);
    }
}

Memory& GuestMemory() { return g_mem; }

void Override(u32 address, GuestFunction fn, const char*) { g_overrides[address] = fn; }

void RegisterRpcServer(u32 sid, RpcServer server) { g_rpc_servers[sid] = std::move(server); }

RpcServer HostRpcServer(u32 sid) {
    auto it = g_rpc_servers.find(sid);
    return it == g_rpc_servers.end() ? RpcServer() : it->second;
}

std::string Setting(const std::string& key, const std::string& fallback) {
    auto it = g_settings.find(key);
    return it == g_settings.end() ? fallback : it->second;
}

const std::string& SettingsPath() { return g_settings_path; }

namespace mc2 {
const std::string& CardDirectory() { return g_card_dir; }
}  // namespace mc2

}  // namespace ps2host

namespace {

void TestFolderNamesAndPilotDecoding() {
    bool is_emblem = false;
    EXPECT(ac2::IsAc2SaveFolderName("BASLUS-20014S00", &is_emblem) && !is_emblem);
    EXPECT(ac2::IsAc2SaveFolderName("BASLUS-20014S07", &is_emblem) && !is_emblem);
    EXPECT(ac2::IsAc2SaveFolderName("BASLUS-20014E00", &is_emblem) && is_emblem);
    EXPECT(!ac2::IsAc2SaveFolderName("BASLUS-20249S00", &is_emblem));
    EXPECT(!ac2::IsAc2SaveFolderName("BASLUS-20014", &is_emblem));
    EXPECT(!ac2::IsAc2SaveFolderName("BASLUS-20014S00/../x", &is_emblem));

    // Real Shift-JIS full-width bytes for "Zexyen" from Phobos save.
    const u8 sjis_zexyen[] = {0x82, 0x79, 0x82, 0x85, 0x82, 0x98, 0x82, 0x99, 0x82, 0x85, 0x82, 0x8E, 0x00};
    EXPECT(ac2::DecodeAc2PilotName(sjis_zexyen, sizeof sjis_zexyen) == "Zexyen");

    // Mixed digits, uppercase, punctuation, and trailing full-width space.
    const u8 sjis_mixed[] = {0x82, 0x60, 0x82, 0x62, 0x81, 0x7C, 0x82, 0x51, 0x81, 0x40, 0x00};
    EXPECT(ac2::DecodeAc2PilotName(sjis_mixed, sizeof sjis_mixed) == "AC-2");

    // Plain ASCII fallback.
    const u8 ascii_name[] = "RAVEN-01  ";
    EXPECT(ac2::DecodeAc2PilotName(ascii_name, sizeof ascii_name) == "RAVEN-01");
}

void TestInspectAndNormalize(const fs::path& root) {
    const fs::path phobos_root = root / "phobos_install";
    const fs::path phobos_mc = phobos_root / "memcard";
    const std::vector<u8> zexyen = {0x82, 0x79, 0x82, 0x85, 0x82, 0x98, 0x82, 0x99, 0x82, 0x85, 0x82, 0x8E};
    const fs::path save0 = MakeAc2Save(phobos_mc, "BASLUS-20014S00", zexyen, 26264u, 21u);
    const fs::path emb0 = MakeAc2Emblem(phobos_mc, "BASLUS-20014E00");

    ac2::Ac2SaveEntry e;
    EXPECT(ac2::InspectAc2SaveFolder(save0.u8string(), false, &e));
    EXPECT(!e.is_emblem);
    EXPECT(e.header_ok);
    EXPECT(e.pilot_name == "Zexyen");
    EXPECT(e.credits == 26264u);
    EXPECT(e.sorties == 21u);

    ac2::Ac2SaveEntry ee;
    EXPECT(ac2::InspectAc2SaveFolder(emb0.u8string(), false, &ee));
    EXPECT(ee.is_emblem);
    EXPECT(ee.header_ok);

    // Normalize handles: (1) Phobos root -> memcard/, (2) memcard/ directly, (3) single save dir.
    std::string resolved;
    bool single = false;
    EXPECT(ac2::NormalizeAc2SavePath(phobos_root.u8string(), &resolved, &single));
    EXPECT(!single);
    EXPECT(fs::weakly_canonical(fs::u8path(resolved)) == fs::weakly_canonical(phobos_mc));

    EXPECT(ac2::NormalizeAc2SavePath(phobos_mc.u8string(), &resolved, &single));
    EXPECT(!single);
    EXPECT(fs::weakly_canonical(fs::u8path(resolved)) == fs::weakly_canonical(phobos_mc));

    EXPECT(ac2::NormalizeAc2SavePath(save0.u8string(), &resolved, &single));
    EXPECT(single);
    EXPECT(fs::weakly_canonical(fs::u8path(resolved)) == fs::weakly_canonical(save0));

    EXPECT(!ac2::NormalizeAc2SavePath((root / "does_not_exist").u8string(), &resolved, &single));
}

void TestDiscoveryPrecedence(const fs::path& root) {
    const fs::path home = root / "home";
    const fs::path appimage_ac2_mc = home / ".local" / "share" / "ac2" / "memcard";
    const fs::path deimos_dir = root / "deimos_data";
    const fs::path deimos_mc = deimos_dir / "memcard";
    fs::create_directories(deimos_mc);

    const std::vector<u8> zexyen = {0x82, 0x79, 0x82, 0x85, 0x82, 0x98, 0x82, 0x99, 0x82, 0x85, 0x82, 0x8E};
    MakeAc2Save(appimage_ac2_mc, "BASLUS-20014S00", zexyen, 26264u, 21u);
    MakeAc2Emblem(appimage_ac2_mc, "BASLUS-20014E00");

    // 1. Default AppImage ~/.local/share/ac2/memcard auto-discovery.
    ac2::Ac2DiscoveryEnv env;
    env.player_dir = deimos_dir.u8string();
    env.home_dir = home.u8string();
    const ac2::Ac2SaveDiscovery d1 = ac2::DiscoverAc2Saves(env);
    EXPECT(d1.kind == ac2::Ac2SaveSourceKind::kAutoPhobos);
    EXPECT(d1.save_count == 1 && d1.emblem_count == 1);
    EXPECT(fs::weakly_canonical(fs::u8path(d1.source_dir)) == fs::weakly_canonical(appimage_ac2_mc));
    EXPECT(ac2::FormatAc2SaveSummary(d1).find("Zexyen") != std::string::npos);

    // 2. Sibling portable Phobos install discovery when XDG/HOME has no save.
    const fs::path portable_root = root / "portable";
    const fs::path deimos_portable = portable_root / "AC2AA-PC";
    const fs::path phobos_portable_mc = portable_root / "AC2-PC-0.1.4" / "memcard";
    fs::create_directories(deimos_portable / "memcard");
    MakeAc2Save(phobos_portable_mc, "BASLUS-20014S01", {'P', 'O', 'R', 'T'}, 50000u, 7u);

    ac2::Ac2DiscoveryEnv env_sib;
    env_sib.player_dir = deimos_portable.u8string();
    env_sib.home_dir = (root / "empty_home").u8string();
    const ac2::Ac2SaveDiscovery d_sib = ac2::DiscoverAc2Saves(env_sib);
    EXPECT(d_sib.kind == ac2::Ac2SaveSourceKind::kAutoPhobos);
    EXPECT(d_sib.save_count == 1);
    EXPECT(d_sib.entries[0].pilot_name == "PORT");

    // 3. Explicit configured_dir overrides auto-discovery and merges with local memcard (local wins duplicates).
    MakeAc2Save(deimos_mc, "BASLUS-20014S00", {'L', 'O', 'C', 'A', 'L'}, 99999u, 99u, 0x11);
    ac2::Ac2DiscoveryEnv env_custom;
    env_custom.player_dir = deimos_dir.u8string();
    env_custom.home_dir = home.u8string();
    env_custom.configured_dir = phobos_portable_mc.u8string();
    const ac2::Ac2SaveDiscovery d_custom = ac2::DiscoverAc2Saves(env_custom);
    EXPECT(d_custom.kind == ac2::Ac2SaveSourceKind::kCustom);
    EXPECT(d_custom.save_count == 2);
    EXPECT(d_custom.entries[0].folder_name == "BASLUS-20014S00" && d_custom.entries[0].from_local);
    EXPECT(d_custom.entries[0].pilot_name == "LOCAL");
    EXPECT(d_custom.entries[1].folder_name == "BASLUS-20014S01" && !d_custom.entries[1].from_local);

    // 4. Self-exclusion: if local memcard is ~/.local/share/ac2/memcard itself, it reports kLocalMemcard.
    ac2::Ac2DiscoveryEnv env_self;
    env_self.deimos_memcard = appimage_ac2_mc.u8string();
    env_self.home_dir = home.u8string();
    const ac2::Ac2SaveDiscovery d_self = ac2::DiscoverAc2Saves(env_self);
    EXPECT(d_self.kind == ac2::Ac2SaveSourceKind::kLocalMemcard);
    EXPECT(d_self.save_count == 1 && d_self.entries[0].from_local);
}

void TestMcservOverlay(const fs::path& root) {
    const fs::path local_mc = root / "overlay_local";
    const fs::path ext_mc = root / "overlay_phobos";
    fs::create_directories(local_mc);

    // Local has BASLUS-20014S00 (byte 0x11); External has BASLUS-20014S00 (byte 0x22), S01 (byte 0x33), E00 (byte 0x44).
    MakeAc2Save(local_mc, "BASLUS-20014S00", {'L', 'O', 'C'}, 1000u, 1u, 0x11);
    MakeAc2Save(ext_mc, "BASLUS-20014S00", {'E', 'X', 'T'}, 2000u, 2u, 0x22);
    MakeAc2Save(ext_mc, "BASLUS-20014S01", {'P', 'H', 'O', 'B', 'O', 'S'}, 33333u, 12u, 0x33);
    MakeAc2Emblem(ext_mc, "BASLUS-20014E00", 0x44);

    int base_calls = 0;
    u32 last_base_proc = 0;
    std::string last_base_path;
    auto base = [&](u32 proc, const std::vector<u8>& data) -> std::vector<u8> {
        ++base_calls;
        last_base_proc = proc;
        last_base_path.clear();
        for (std::size_t i = 0x14; i < data.size() && data[i]; ++i) last_base_path += char(data[i]);
        std::vector<u8> out(4, 0);
        const s32 ok = (proc == 0x02u) ? 7 : 0;  // base open returns fd 7
        std::memcpy(out.data(), &ok, 4);
        return out;
    };

    auto disc_fn = [&]() -> ac2::Ac2SaveDiscovery {
        ac2::Ac2DiscoveryEnv env;
        env.deimos_memcard = local_mc.u8string();
        env.configured_dir = ext_mc.u8string();
        return ac2::DiscoverAc2Saves(env);
    };

    auto wrapped = ac2::MakeAc2OverlayMcserv(base, [&]() { return local_mc.u8string(); }, disc_fn);

    constexpr u32 kTable = 0x00102000u;
    constexpr u32 kBuf = 0x00103000u;
    constexpr u32 kEnds = 0x00104000u;

    // 1. getdir /BASLUS-20249S* passes straight through to base.
    {
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 0);
        PutReq32(req, 0xC, 8);
        PutReq32(req, 0x10, kTable);
        PutReqPath(req, 0x14, "/BASLUS-20249S*");
        const int before = base_calls;
        wrapped(0x0Du, req);
        EXPECT(base_calls == before + 1 && last_base_proc == 0x0Du && last_base_path == "/BASLUS-20249S*");
    }

    // 2. getdir /BASLUS-20014S* with maxent=1 tests merge, deduplication, and go_on pagination.
    {
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 0);   // start
        PutReq32(req, 0xC, 1); // maxent = 1
        PutReq32(req, 0x10, kTable);
        PutReqPath(req, 0x14, "/BASLUS-20014S*");
        EXPECT(Res32(wrapped(0x0Du, req)) == 1);
        EXPECT(ReadGuestStr(kTable + 0x20, 32) == "BASLUS-20014S00");
        EXPECT((g_mem.Read(kTable + 0x14, 2) & 0xFFFFu) == 0x8427u);  // directory attribute

        PutReq32(req, 8, 1);   // go_on = 1
        EXPECT(Res32(wrapped(0x0Du, req)) == 1);
        EXPECT(ReadGuestStr(kTable + 0x20, 32) == "BASLUS-20014S01");

        EXPECT(Res32(wrapped(0x0Du, req)) == 0);  // exhausted
    }

    // 3. getdir /BASLUS-20014E* lists emblem only.
    {
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 0);
        PutReq32(req, 0xC, 8);
        PutReq32(req, 0x10, kTable);
        PutReqPath(req, 0x14, "/BASLUS-20014E*");
        EXPECT(Res32(wrapped(0x0Du, req)) == 1);
        EXPECT(ReadGuestStr(kTable + 0x20, 32) == "BASLUS-20014E00");
    }

    // 3b. Subdirectory getdir inside an external AC2 save folder (e.g. "/BASLUS-20014S01/icon.sys").
    {
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 0);
        PutReq32(req, 0xC, 1);
        PutReq32(req, 0x10, kTable);
        PutReqPath(req, 0x14, "/BASLUS-20014S01/icon.sys");
        EXPECT(Res32(wrapped(0x0Du, req)) == 1);
        EXPECT(ReadGuestStr(kTable + 0x20, 32) == "icon.sys");
        EXPECT((g_mem.Read(kTable + 0x14, 2) & 0xFFFFu) == 0x8417u);  // regular file attribute
        EXPECT(g_mem.Read(kTable + 0x10, 4) == 4u);                   // icon.sys size
    }

    // 4. Read-only open on duplicate S00 delegates to base (local wins).
    {
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 1);  // read-only
        PutReqPath(req, 0x14, "/BASLUS-20014S00/BASLUS-20014S00");
        const int before = base_calls;
        EXPECT(Res32(wrapped(0x02u, req)) == 7);
        EXPECT(base_calls == before + 1);
    }

    // 5. Read-only open on external S01 returns virtual fd >= 0x4000; seek/read/close work; write is refused.
    {
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 1);
        PutReqPath(req, 0x14, "/BASLUS-20014S01/BASLUS-20014S01");
        const s32 fd = Res32(wrapped(0x02u, req));
        EXPECT(fd >= 0x4000);

        // Read first 4 bytes (payload size 0x7430) + verify ends record zeroed.
        for (u32 k = 0; k < 16; ++k) g_mem.Write(kEnds + k, 0xFF, 1);
        std::vector<u8> rreq(0x30, 0);
        PutReq32(rreq, 0, u32(fd));
        PutReq32(rreq, 0xC, 4);
        PutReq32(rreq, 0x18, kBuf);
        PutReq32(rreq, 0x1C, kEnds);
        EXPECT(Res32(wrapped(0x05u, rreq)) == 4);
        EXPECT(g_mem.Read(kBuf, 4) == 0x7430u);
        bool ends_zero = true;
        for (u32 k = 0; k < 16; ++k) ends_zero = ends_zero && (g_mem.Read(kEnds + k, 1) == 0);
        EXPECT(ends_zero);

        // Seek to offset 0x04 (credits = 33333) and read 4 bytes.
        std::vector<u8> sreq(0x30, 0);
        PutReq32(sreq, 0, u32(fd));
        PutReq32(sreq, 0x10, 4);
        PutReq32(sreq, 0x14, 0);  // SEEK_SET
        EXPECT(Res32(wrapped(0x04u, sreq)) == 4);
        EXPECT(Res32(wrapped(0x05u, rreq)) == 4);
        EXPECT(g_mem.Read(kBuf, 4) == 33333u);

        // Seek SEEK_END - 16 and verify fill byte 0x33.
        PutReq32(sreq, 0x10, u32(-16));
        PutReq32(sreq, 0x14, 2);  // SEEK_END
        EXPECT(Res32(wrapped(0x04u, sreq)) == 0x7450);
        EXPECT(Res32(wrapped(0x05u, rreq)) == 4);
        EXPECT(g_mem.Read(kBuf, 1) == 0x33u);

        // Write on virtual fd must be refused (-5).
        std::vector<u8> wreq(0x30, 0);
        PutReq32(wreq, 0, u32(fd));
        EXPECT(Res32(wrapped(0x06u, wreq)) == -5);

        // Close virtual fd, then subsequent read returns -4 (no entry).
        std::vector<u8> creq(0x30, 0);
        PutReq32(creq, 0, u32(fd));
        EXPECT(Res32(wrapped(0x03u, creq)) == 0);
        EXPECT(Res32(wrapped(0x05u, rreq)) == -4);
    }

    // 6. Write-mode open on external path passes to base (never touches external source).
    {
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 2 | 0x200);  // write + create
        PutReqPath(req, 0x14, "/BASLUS-20014S01/BASLUS-20014S01");
        const int before = base_calls;
        EXPECT(Res32(wrapped(0x02u, req)) == 7);
        EXPECT(base_calls == before + 1);
    }

    // 7. Path traversal is never served from external source.
    {
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 1);
        PutReqPath(req, 0x14, "/BASLUS-20014S01/../BASLUS-20014S01/BASLUS-20014S01");
        const int before = base_calls;
        wrapped(0x02u, req);
        EXPECT(base_calls == before + 1);
    }

    // 8. RegisterAc2SaveImportOverrides hooks F_002D05B0 and wraps RPC 0x80000400.
    {
        g_overrides.clear();
        g_rpc_servers.clear();
        g_f002d05b0_calls = 0;
        g_card_dir = local_mc.u8string();
        g_settings["ac2_save_dir"] = ext_mc.u8string();
        ps2host::RegisterRpcServer(0x80000400u, base);
        ac2::RegisterAc2SaveImportOverrides();
        EXPECT(g_overrides.count(0x002D05B0u) == 1);

        lifted::Context ctx{};
        g_overrides[0x002D05B0u](ctx);
        EXPECT(g_f002d05b0_calls == 1);

        auto installed = ps2host::HostRpcServer(0x80000400u);
        std::vector<u8> req(0x414, 0);
        PutReq32(req, 0, 0);
        PutReq32(req, 4, 0);
        PutReq32(req, 8, 0);
        PutReq32(req, 0xC, 8);
        PutReq32(req, 0x10, kTable);
        PutReqPath(req, 0x14, "/BASLUS-20014S*");
        EXPECT(Res32(installed(0x0Du, req)) == 2);
    }
}

}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "deimos_test_ac2_save_import";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    TestFolderNamesAndPilotDecoding();
    TestInspectAndNormalize(root);
    TestDiscoveryPrecedence(root);
    TestMcservOverlay(root);

    fs::remove_all(root, ec);

    if (g_failures > 0) {
        std::fprintf(stderr, "test_ac2_save_import: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_ac2_save_import: all tests passed\n");
    return 0;
}
