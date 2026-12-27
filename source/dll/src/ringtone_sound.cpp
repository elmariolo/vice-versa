// The game's ringtones for the phone app. Once the game has audio.rpf open, every ringtone's
// track is taken from it and wrapped as an Ogg Opus file, as it is (the Opus packets are not
// decoded). The app gets them all when it connects; when a call rings, it is told which one.
//
// audio.rpf holds the ringtone banks as they are (AWC, "ADAT"), at fixed places. The file is
// the one the game itself has open: its path comes from the game's own handle to it.
#include "ringtone_sound.h"

#include "log.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace vrp {
namespace {

// cue (joaat of the script's name) -> bank in audio.rpf and the track of the ringtone in it.
// The other track of a bank is the phone's vibration, in time with the ringtone.
struct Ringtone {
    uint32_t cue;
    uint64_t bank;  // place in audio.rpf
    uint32_t size;  // bytes of the bank
    uint32_t track; // id of the ringtone's track
};
constexpr Ringtone kRingtones[] = {
    {0x843AEBEEu, 0x6902be000ull, 276576u, 0x0c9ce4ecu},
    {0xC53DEDF7u, 0x690302000ull, 415872u, 0x111d3411u},
    {0x21752790u, 0x690368000ull, 260224u, 0x1e812d35u},
    {0x969790AFu, 0x6903a8000ull, 166016u, 0x093754dau},
    {0x5F82227Du, 0x6903d1000ull, 129152u, 0x14ba4f51u},
    {0xB3064988u, 0x6903f1000ull, 133248u, 0x11b5a6fdu},
    {0xA8503420u, 0x690412000ull, 465024u, 0x10759149u},
    {0x40CCE513u, 0x690484000ull, 262272u, 0x1d4a159fu},
    {0x55960EA5u, 0x6904c5000ull, 510080u, 0x123f01f1u},
    {0x1AAC98D3u, 0x690542000ull, 555136u, 0x1d2445ebu},
};

const Ringtone* find(uint32_t cue)
{
    for (const Ringtone& r : kRingtones)
        if (r.cue == cue)
            return &r;
    return nullptr;
}

// --- audio.rpf, by the game's own handle to it ---------------------------------------------

std::wstring find_audio_rpf()
{
    // The game's handles are small numbers (multiples of 4): each one that is a file on a disk
    // says its path. GetFileType does not wait on pipes, unlike asking a pipe for its name.
    for (uintptr_t v = 4; v < 0x100000; v += 4) {
        const HANDLE h = reinterpret_cast<HANDLE>(v);
        if (GetFileType(h) != FILE_TYPE_DISK)
            continue;
        wchar_t path[MAX_PATH]{};
        const DWORD n = GetFinalPathNameByHandleW(h, path, MAX_PATH, FILE_NAME_NORMALIZED);
        if (!n || n >= MAX_PATH || n < 10 || _wcsicmp(path + n - 10, L"\\audio.rpf") != 0)
            continue;
        return path;
    }
    return {};
}

bool read_bank(const Ringtone& r, std::vector<uint8_t>& bank)
{
    static std::wstring path;
    if (path.empty()) {
        path = find_audio_rpf();
        if (path.empty())
            return false;
        log_line("ringtone: the game's audio.rpf is %ls", path.c_str());
    }
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    bank.resize(r.size);
    LARGE_INTEGER at{};
    at.QuadPart = static_cast<LONGLONG>(r.bank);
    DWORD got = 0;
    const bool ok = SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, bank.data(), r.size, &got, nullptr) &&
                    got == r.size;
    CloseHandle(f);
    return ok;
}

// --- the bank --------------------------------------------------------------------------------

uint16_t u16(const std::vector<uint8_t>& b, size_t at) { uint16_t v; memcpy(&v, b.data() + at, 2); return v; }
uint32_t u32(const std::vector<uint8_t>& b, size_t at) { uint32_t v; memcpy(&v, b.data() + at, 4); return v; }
uint64_t u64(const std::vector<uint8_t>& b, size_t at) { uint64_t v; memcpy(&v, b.data() + at, 8); return v; }

struct Chunk {
    uint32_t size = 0, offset = 0;
    bool there = false;
};

// GTA VI's AWC header: "ADAT", u16 version 1, u16 flags, u16 waves, u16 0, u32 header size;
// (flag 0x1) a u16 per wave; a u32 per wave and one more; a u32 per wave (3 bits: its chunks,
// 29 bits: its id); a u64 per chunk (8 bits type, 28 size, 28 offset), ending at the header size.
// For the streamed wave: its 0x48 chunk (the tracks) and its 0x55 chunk (the data).
bool stream_chunks(const std::vector<uint8_t>& b, Chunk& format, Chunk& data)
{
    if (b.size() < 16 || memcmp(b.data(), "ADAT", 4) != 0 || u16(b, 4) != 1u)
        return false;
    const uint32_t flags = u16(b, 6), waves = u16(b, 8), header = u32(b, 12);
    if (!waves || header > b.size())
        return false;
    const uint32_t extras[] = {4u * (waves + 1u), 0u, 4u, 8u, 12u, 16u};
    for (uint32_t extra : extras) {
        const size_t infos = 16u + ((flags & 1u) ? 2u * waves : 0u) + extra;
        if (infos + 4u * waves > header)
            continue;
        uint32_t chunks = 0;
        for (uint32_t w = 0; w < waves; ++w)
            chunks += u32(b, infos + 4u * w) >> 29;
        const size_t end = infos + 4u * waves + 8u * chunks;
        if (end > header || end + 16u <= header)
            continue;
        size_t at = infos + 4u * waves;
        for (uint32_t w = 0; w < waves; ++w) {
            Chunk f, d;
            for (uint32_t c = 0; c < (u32(b, infos + 4u * w) >> 29); ++c, at += 8) {
                const uint64_t q = u64(b, at);
                const Chunk ch{static_cast<uint32_t>((q >> 28) & 0x0FFFFFFFu), static_cast<uint32_t>(q & 0x0FFFFFFFu), true};
                if ((q >> 56) == 0x48u)
                    f = ch;
                if ((q >> 56) == 0x55u)
                    d = ch;
            }
            if (f.there && d.there && uint64_t(f.offset) + f.size <= b.size() && uint64_t(d.offset) + d.size <= b.size()) {
                format = f, data = d;
                return true;
            }
        }
        return false;
    }
    return false;
}

// The Opus packets of one track: the data is in blocks; each block starts with 24 bytes per
// track (+4: its 2 KB frames) and their seek tables, to a 2 KB boundary; then each track's
// frames in turn. A frame holds packets as [u16 length][packet], until a length of 0.
bool track_packets(const std::vector<uint8_t>& b, uint32_t track, std::vector<std::vector<uint8_t>>& packets)
{
    Chunk format, data;
    if (!stream_chunks(b, format, data) || format.size < 12)
        return false;
    const uint32_t tracks = u32(b, format.offset + 8);
    if (!tracks || tracks > 16 || 12u + 16u * tracks > format.size)
        return false;
    int which = -1;
    for (uint32_t t = 0; t < tracks; ++t)
        if (u32(b, format.offset + 12 + 16 * t) == track)
            which = static_cast<int>(t);
    if (which < 0)
        return false;
    for (size_t block = data.offset; block + 24u * tracks <= uint64_t(data.offset) + data.size;) {
        uint32_t frames[16]{}, seek = 0;
        for (uint32_t t = 0; t < tracks; ++t)
            seek += frames[t] = u32(b, block + 24 * t + 4);
        size_t at = block + ((24u * tracks + 4u * seek + 0x7FFu) & ~size_t(0x7FF));
        for (uint32_t t = 0; t < tracks; ++t) {
            const size_t end = at + size_t(frames[t]) * 0x800;
            if (end > b.size())
                return false;
            if (static_cast<int>(t) == which)
                for (size_t f = at; f < end; f += 0x800)
                    for (size_t i = f; i + 2 <= f + 0x800;) {
                        const uint32_t n = u16(b, i);
                        if (!n || i + 2 + n > f + 0x800)
                            break;
                        packets.emplace_back(b.begin() + i + 2, b.begin() + i + 2 + n);
                        i += 2 + n;
                    }
            at = end;
        }
        if (at <= block)
            break;
        block = at;
    }
    return !packets.empty();
}

// --- Ogg Opus ----------------------------------------------------------------------------------

uint32_t g_crc[256];

void crc_table()
{
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i << 24;
        for (int k = 0; k < 8; ++k)
            c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
        g_crc[i] = c;
    }
}

// Samples (at 48 kHz) in an Opus packet, from its first byte (RFC 6716, 3.1).
uint32_t packet_samples(const std::vector<uint8_t>& p)
{
    if (p.empty())
        return 0;
    const uint32_t config = p[0] >> 3;
    uint32_t per;
    if (config < 12)
        per = (config & 3u) == 0 ? 480 : (config & 3u) == 1 ? 960 : (config & 3u) == 2 ? 1920 : 2880;
    else if (config < 16)
        per = (config & 1u) ? 960 : 480;
    else
        per = 120u << (config & 3u);
    const uint32_t code = p[0] & 3u;
    const uint32_t count = code == 0 ? 1 : code < 3 ? 2 : (p.size() > 1 ? (p[1] & 0x3Fu) : 1);
    return per * count;
}

void page(std::vector<uint8_t>& out, uint32_t serial, uint32_t seq, uint64_t granule, uint8_t type,
          const std::vector<uint8_t>& packet)
{
    std::vector<uint8_t> laces;
    size_t n = packet.size();
    while (n >= 255)
        laces.push_back(255), n -= 255;
    laces.push_back(static_cast<uint8_t>(n));
    const size_t start = out.size();
    const uint8_t head[] = {'O', 'g', 'g', 'S', 0, type};
    out.insert(out.end(), head, head + 6);
    for (int k = 0; k < 8; ++k)
        out.push_back(static_cast<uint8_t>(granule >> (8 * k)));
    for (int k = 0; k < 4; ++k)
        out.push_back(static_cast<uint8_t>(serial >> (8 * k)));
    for (int k = 0; k < 4; ++k)
        out.push_back(static_cast<uint8_t>(seq >> (8 * k)));
    for (int k = 0; k < 4; ++k)
        out.push_back(0); // the checksum, below
    out.push_back(static_cast<uint8_t>(laces.size()));
    out.insert(out.end(), laces.begin(), laces.end());
    out.insert(out.end(), packet.begin(), packet.end());
    uint32_t crc = 0;
    for (size_t i = start; i < out.size(); ++i)
        crc = (crc << 8) ^ g_crc[((crc >> 24) ^ out[i]) & 0xFFu];
    for (int k = 0; k < 4; ++k)
        out[start + 22 + k] = static_cast<uint8_t>(crc >> (8 * k));
}

void ogg_opus(const std::vector<std::vector<uint8_t>>& packets, std::vector<uint8_t>& out)
{
    static std::once_flag once;
    std::call_once(once, crc_table);
    const uint8_t channels = (packets[0][0] & 4u) ? 2 : 1;
    const uint32_t serial = 0x56565253u; // "VVRS"
    std::vector<uint8_t> head = {'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, channels, 0x38, 0x01, // pre-skip 312
                                 0x80, 0xBB, 0, 0, 0, 0, 0};                                      // 48000 Hz, gain 0, mapping 0
    const std::vector<uint8_t> tags = {'O', 'p', 'u', 's', 'T', 'a', 'g', 's', 10, 0, 0, 0, // vendor: 10 bytes
                                       'V', 'i', 'c', 'e', '-', 'V', 'e', 'r', 's', 'a', 0, 0, 0, 0};
    out.clear();
    page(out, serial, 0, 0, 2, head);
    page(out, serial, 1, 0, 0, tags);
    uint64_t granule = 0;
    for (size_t k = 0; k < packets.size(); ++k) {
        granule += packet_samples(packets[k]);
        page(out, serial, static_cast<uint32_t>(2 + k), granule, k + 1 == packets.size() ? 4 : 0, packets[k]);
    }
}

// FNV-1a: the app keeps each file by it, and asks again for one it does not have.
uint32_t sum_of(const std::vector<uint8_t>& b)
{
    uint32_t h = 2166136261u;
    for (uint8_t c : b)
        h = (h ^ c) * 16777619u;
    return h;
}

std::mutex g_lock;
std::vector<RingtoneFile> g_files; // every ringtone, once ready
std::atomic<bool> g_ready{false};

bool make(const Ringtone& r, std::vector<uint8_t>& out)
{
    std::vector<uint8_t> bank;
    if (!read_bank(r, bank)) {
        log_line("ringtone: cue 0x%08X: could not read its bank %llx", r.cue, static_cast<unsigned long long>(r.bank));
        return false;
    }
    std::vector<std::vector<uint8_t>> packets;
    if (!track_packets(bank, r.track, packets)) {
        log_line("ringtone: cue 0x%08X: bank %llx does not hold track %08x as expected", r.cue,
                 static_cast<unsigned long long>(r.bank), r.track);
        return false;
    }
    ogg_opus(packets, out);
    return true;
}

DWORD WINAPI prepare(LPVOID)
{
    // The game opens audio.rpf a few seconds after it starts.
    while (find_audio_rpf().empty())
        Sleep(2000);
    std::vector<RingtoneFile> files;
    size_t bytes = 0;
    for (const Ringtone& r : kRingtones) {
        RingtoneFile f;
        f.cue = r.cue;
        try {
            if (!make(r, f.ogg))
                continue;
        } catch (...) {
            continue;
        }
        f.sum = sum_of(f.ogg);
        bytes += f.ogg.size();
        files.push_back(std::move(f));
    }
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_files = std::move(files);
    }
    g_ready = true;
    log_line("ringtone: %zu of %zu ringtones of the game ready for the app (%zu KB)", g_files.size(),
             sizeof kRingtones / sizeof kRingtones[0], bytes >> 10);
    return 0;
}

} // namespace

bool ringtone_known(uint32_t cue) noexcept
{
    return find(cue) != nullptr;
}

void ringtone_prepare() noexcept
{
    if (HANDLE t = CreateThread(nullptr, 0, prepare, nullptr, 0, nullptr))
        CloseHandle(t);
}

bool ringtone_files(std::vector<RingtoneFile>& out) noexcept
{
    if (!g_ready)
        return false;
    std::lock_guard<std::mutex> lock(g_lock);
    out = g_files;
    return true;
}

} // namespace vrp
