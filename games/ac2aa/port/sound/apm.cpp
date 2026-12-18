/*
 * FSIOPAPM (IOP server 0x00001234), native: FromSoftware's ADPCM streaming
 * driver used by Armored Core 2: Another Age for mission briefing voices
 * (ADPCM/BRIEF.VVV and ADPCM/BRIEFE.VVV).
 *
 * Each clip on disc is a standard Sony PS2 VAGp mono 4-bit ADPCM stream
 * (64-byte header with big-endian data size at +0x0C and sample rate at +0x10,
 * followed by 16-byte ADPCM blocks starting at +0x40).
 *
 * We decode the VAGp clip directly to host PCM16 on open (0x8500 / 0x8600)
 * and mix it at 48 kHz through mixer::SetAuxMixCallback, avoiding any SPU2 RAM
 * or MODHSYN voice collisions while preserving the exact status state machine
 * polled by the EE (0x1000 idle, 0x3000 preloaded, 0x4002 playing, 0x7000
 * paused, 0x8000 ended).
 */

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "mixer.h"
#include "sound.h"

#include "ps2host/disc.h"
#include "ps2host/iop_vm.h"

namespace ac2::sound::apm {
namespace {

constexpr u32 kStatusIdle      = 0x1000u;
constexpr u32 kStatusPreloaded = 0x3000u;
constexpr u32 kStatusPlaying   = 0x4002u;
constexpr u32 kStatusPaused    = 0x7000u;
constexpr u32 kStatusEnded     = 0x8000u;

constexpr u32 kMaxVagBytes = 16u * 1024u * 1024u;  // sanity cap per briefing clip

struct State {
    std::mutex mu;
    u32 status = kStatusIdle;
    u32 volume = 0x3FFFu;
    bool repeat = false;
    std::vector<s16> pcm;
    u64 pos_fp = 0;       // 48.16 fixed-point sample index into pcm
    u64 step_fp = 0x10000ull;  // (sample_rate << 16) / 48000
};

State& S() {
    static State s;
    return s;
}

u32 ReadBe32(const u8* p) {
    return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
}

u32 ReadLe32(const std::vector<u8>& data, std::size_t off) {
    u32 v = 0;
    if (off + 4 <= data.size()) std::memcpy(&v, data.data() + off, 4);
    return v;
}

s16 Clamp16(s32 x) {
    if (x < -32768) return -32768;
    if (x > 32767) return 32767;
    return s16(x);
}

void DecodeVagAdpcm(const u8* data, std::size_t size, std::vector<s16>& out) {
    static constexpr s32 kF0[5] = {0, 60, 115, 98, 122};
    static constexpr s32 kF1[5] = {0, 0, -52, -55, -60};

    out.clear();
    const std::size_t blocks = size / 16u;
    out.reserve(blocks * 28u);

    s32 hist1 = 0;
    s32 hist2 = 0;

    for (std::size_t b = 0; b < blocks; ++b) {
        const u8* blk = data + b * 16u;
        const u8 flags = blk[1];
        if (flags == 0x07u) break;  // explicit silent end-of-stream block

        int shift = int(blk[0] & 0x0Fu);
        if (shift > 12) shift = 9;
        int filter = int((blk[0] >> 4) & 0x0Fu);
        if (filter > 4) filter = 0;
        const s32 f0 = kF0[filter];
        const s32 f1 = kF1[filter];

        for (int i = 0; i < 14; ++i) {
            const u8 byte = blk[2 + i];
            for (int nib_idx = 0; nib_idx < 2; ++nib_idx) {
                int nib = (nib_idx == 0) ? int(byte & 0x0Fu) : int((byte >> 4) & 0x0Fu);
                if (nib >= 8) nib -= 16;
                s32 sample = (nib << 12) >> shift;
                sample += (hist1 * f0 + hist2 * f1 + 32) >> 6;
                const s16 clamped = Clamp16(sample);
                out.push_back(clamped);
                hist2 = hist1;
                hist1 = clamped;
            }
        }
        if (flags & 0x01u) break;  // end-of-stream flag
    }
}

bool LoadVagFromLsn(u32 lsn, std::vector<s16>& out_pcm, u32& out_rate) {
    out_pcm.clear();
    out_rate = 44100u;
    if (!ps2host::GuestDisc().IsOpen()) return false;

    u8 hdr[ps2host::kSectorSize] = {};
    if (!ps2host::GuestDisc().Read(lsn, 1, hdr)) return false;

    // Standard Sony VAGp header ("VAGp" at +0x00, BE32 size at +0x0C, BE32 rate at +0x10).
    if (std::memcmp(hdr, "VAGp", 4) != 0) return false;

    const u32 data_size = std::min(ReadBe32(hdr + 0x0Cu), kMaxVagBytes);
    const u32 rate = ReadBe32(hdr + 0x10u);
    if (rate >= 4000u && rate <= 96000u) out_rate = rate;
    if (data_size < 16u) return true;

    const u32 total_bytes = 0x40u + data_size;
    const u32 sectors = (total_bytes + ps2host::kSectorSize - 1u) / ps2host::kSectorSize;
    std::vector<u8> raw(std::size_t(sectors) * ps2host::kSectorSize);
    if (!ps2host::GuestDisc().Read(lsn, sectors, raw.data())) return false;

    DecodeVagAdpcm(raw.data() + 0x40u, data_size, out_pcm);
    return true;
}

}  // namespace

void Reset() {
    State& st = S();
    std::lock_guard<std::mutex> lock(st.mu);
    st.status = kStatusIdle;
    st.volume = 0x3FFFu;
    st.repeat = false;
    st.pcm.clear();
    st.pos_fp = 0;
    st.step_fp = (44100ull << 16) / 48000ull;
}

void Mix(s32* dry_l, s32* dry_r, u32 frames) {
    State& st = S();
    std::lock_guard<std::mutex> lock(st.mu);
    if (st.status != kStatusPlaying) return;
    if (st.pcm.empty()) {
        st.status = kStatusEnded;
        return;
    }

    const std::size_t n = st.pcm.size();
    const s32 vol = s32(std::min<u32>(st.volume, 0x3FFFu));
    for (u32 k = 0; k < frames; ++k) {
        const std::size_t idx = std::size_t(st.pos_fp >> 16);
        if (idx >= n) {
            if (st.repeat) {
                st.pos_fp = 0;
                continue;
            }
            st.status = kStatusEnded;
            break;
        }
        const s32 s0 = st.pcm[idx];
        const s32 s1 = (idx + 1u < n) ? st.pcm[idx + 1u] : (st.repeat ? st.pcm[0] : 0);
        const s32 frac = s32(st.pos_fp & 0xFFFFu);
        const s32 interp = s0 + (((s1 - s0) * frac) >> 16);
        const s32 scaled = (interp * vol) >> 14;
        dry_l[k] += scaled;
        dry_r[k] += scaled;
        st.pos_fp += st.step_fp;
    }
}

std::vector<u8> Rpc(u32 procedure, const std::vector<u8>& data) {
    ps2host::iop::SoundCatchUp();
    const u32 cmd = procedure & 0xFFF0u;
    u32 ret = 0;

    switch (cmd) {
        case 0x8000u:  // no-op / ping
            ret = 0;
            break;

        case 0x8500u: {  // AdpcmCdStInit(lsn, 0, buf_sectors, ring_sectors)
            const u32 lsn = ReadLe32(data, 0);
            std::vector<s16> decoded;
            u32 rate = 44100u;
            LoadVagFromLsn(lsn, decoded, rate);
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            st.pcm = std::move(decoded);
            st.pos_fp = 0;
            st.step_fp = std::max<u64>(1ull, (u64(rate) << 16) / 48000ull);
            st.status = kStatusPreloaded;
            ret = 0;
            break;
        }

        case 0x8600u: {  // AdpcmFileStInit(filename)
            const char* begin = reinterpret_cast<const char*>(data.data());
            const std::string raw_path(begin, strnlen(begin, data.size()));
            const std::size_t colon = raw_path.find(':');
            const std::string rest = (colon == std::string::npos) ? raw_path : raw_path.substr(colon + 1);
            std::vector<s16> decoded;
            u32 rate = 44100u;
            ps2host::Disc::File file;
            if (ps2host::GuestDisc().IsOpen() && ps2host::GuestDisc().Find(rest, &file)) {
                LoadVagFromLsn(file.lsn, decoded, rate);
            }
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            st.pcm = std::move(decoded);
            st.pos_fp = 0;
            st.step_fp = std::max<u64>(1ull, (u64(rate) << 16) / 48000ull);
            st.status = kStatusPreloaded;
            ret = 0;
            break;
        }

        case 0x8100u: {  // AdpcmStart(repeat)
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            st.repeat = (ReadLe32(data, 0) != 0u);
            st.pos_fp = 0;
            st.status = st.pcm.empty() ? kStatusEnded : kStatusPlaying;
            ret = 0;
            break;
        }

        case 0x8200u: {  // AdpcmPause
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            if (st.status == kStatusPlaying) st.status = kStatusPaused;
            ret = 0;
            break;
        }

        case 0x8A00u: {  // AdpcmRestart
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            if (st.status == kStatusPaused) st.status = kStatusPlaying;
            ret = 0;
            break;
        }

        case 0x8300u: {  // AdpcmStop
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            st.status = (st.status == kStatusIdle) ? kStatusIdle : kStatusEnded;
            ret = 0;
            break;
        }

        case 0x8900u: {  // AdpcmClose
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            st.pcm.clear();
            st.pos_fp = 0;
            st.status = kStatusIdle;
            ret = 0;
            break;
        }

        case 0x8400u: {  // AdpcmGetStatus
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            ret = st.status;
            break;
        }

        case 0x8800u: {  // AdpcmSetVol(vol)
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            st.volume = std::min<u32>(ReadLe32(data, 0), 0x3FFFu);
            ret = 0;
            break;
        }

        case 0x9000u: {  // AdpcmSetRepeat(repeat)
            State& st = S();
            std::lock_guard<std::mutex> lock(st.mu);
            st.repeat = (ReadLe32(data, 0) != 0u);
            ret = 0;
            break;
        }

        case 0x8B00u:  // AdpcmSetCoreVoice
        case 0x8C00u:  // AdpcmSetReservVoice
        case 0x8D00u:  // AdpcmSetSpuAddr
        case 0x8F00u:  // AdpcmSetVmix
        case 0x9100u:  // AdpcmSetDmaCh
            ret = 0;
            break;

        default:
            ret = 0;
            break;
    }

    return Reply(ret);
}

}  // namespace ac2::sound::apm
