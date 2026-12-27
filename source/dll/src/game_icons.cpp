// The game's UI pictures, from its texture store (data\ttdb\ui\ttdb_ui.ttpf).
//
// The store (magic "RDS5"):
//   +0x04 u32 n: chunk entries (+0x10 counts as the first); +0x08 size of the uncompressed space
//   +0x18 (n - 1) chunk entries of 8 bytes, the last one ends the store:
//         u32 a: (a & 0x3FFFFFF) << 8 = where the chunk is in the file; (a >> 24) & 0x3C = codec
//                (0x20 zlib, 0x00 stored, others: the Xbox's BCPack, not read here);
//                a >> 30 = 4 KB pages added to its place in the uncompressed space
//         u32 b: place in the uncompressed space = 0x1000 + (b & 0xFFFFF) * 0x4000 + (a >> 30) * 0x1000;
//                b >> 20 = bytes after the chunk's data. A chunk runs to the next one.
//   at align_up(0x10 + 8 n, 0x100): "ETPF", +8 u32 count, +0x10 count x 16-byte descriptors,
//         then count x u64 ids, sorted (descriptor i is the picture with id i).
//   descriptor: u32 d0: bits 0-13 width - 1, 14-27 height - 1
//               u32 d1: bits 3-9 DXGI format, 20-23 kind (2 = 2D), 24-27 tile mode
//                       (0 = AMD SW_64KB_D, 1-3 = AMD SW_4KB_S)
//               u64 loc: bits 0-20: the picture's first 4 KB page after the 0x1000 header page.
//   The picture's full size image is at that page, in the AMD Gfx10 tiled layout: 4 KB
//   (or 64 KB) blocks, row by row, with a fixed order of the x/y bits of each element
//   inside a block (the element is a 4x4 block of pixels for BC formats).
// The format is from the stores themselves and from SixNG's notes on them
// (github.com/holdmysocks/SixNG, ttpf.rs and gfx10.rs); the code is this mod's own.
#include "game_icons.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"
#define STBIW_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../third_party/stb/stb_image_write.h"
#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#include "../third_party/bcdec/bcdec.h"

#ifdef _WIN32
#include <windows.h>
#include "log.h"
#endif

namespace vrp {
namespace {

uint32_t le32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint64_t le64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

// Order of the element's x/y bits inside a block, low bit first: pairs like "y0y1x0x1...".
const char* equation(uint32_t tile, uint32_t bpe)
{
    const bool s4k = tile >= 1 && tile <= 3;
    if (tile != 0 && !s4k)
        return nullptr;
    switch (bpe) {
    case 16: return s4k ? "y0y1x0x1y2x2y3x3" : "x0y0x1y1y2x2y3x3y4x4y5x5";
    case 8: return s4k ? "x0y0y1x1x2y2x3y3x4" : "x0y0x1x2y1y2x3y3x4y4x5y5x6";
    case 4: return s4k ? "x0x1y0y1y2x2y3x3y4x4" : "x0x1y0y1x2y2y3x3y4x4y5x5y6x6";
    default: return nullptr;
    }
}

struct Format {
    uint32_t bpe;    // bytes per element
    bool bc;         // the element is a 4x4 block of pixels
    int kind;        // 1 BC1, 2 BC2, 3 BC3, 7 BC7, 0 RGBA8, 9 BGRA8
};
bool format_of(uint32_t dxgi, Format& f)
{
    switch (dxgi) {
    case 71: case 72: f = {8, true, 1}; return true;     // BC1
    case 74: case 75: f = {16, true, 2}; return true;    // BC2
    case 77: case 78: f = {16, true, 3}; return true;    // BC3
    case 98: case 99: f = {16, true, 7}; return true;    // BC7
    case 28: case 29: f = {4, false, 0}; return true;    // R8G8B8A8
    case 87: case 91: f = {4, false, 9}; return true;    // B8G8R8A8
    default: return false;
    }
}

} // namespace

bool IconStore::open(const StoreRead& read)
{
    read_ = read;
    uint8_t h[24];
    if (!read_(0, sizeof(h), h) || std::memcmp(h, "RDS5", 4) != 0)
        return false;
    const uint32_t n = le32(h + 4);
    if (n < 2 || n > 4000000)
        return false;
    std::vector<uint8_t> t(size_t(n - 1) * 8);
    if (!read_(0x18, uint32_t(t.size()), t.data()))
        return false;
    chunks_.clear();
    for (size_t i = 0; i + 8 <= t.size(); i += 8) {
        const uint32_t a = le32(&t[i]), b = le32(&t[i + 4]);
        if (a == 0 && b == 0)
            break;
        chunks_.push_back({uint64_t(a & 0x3FFFFFFu) << 8,
                           0x1000u + uint64_t(b & 0xFFFFFu) * 0x4000u + uint64_t(a >> 30) * 0x1000u,
                           uint8_t((a >> 24) & 0x3Cu), b >> 20});
    }
    const uint64_t index = (0x10u + 8ull * n + 0xFFu) & ~0xFFull;
    uint8_t e[16];
    if (!read_(index, sizeof(e), e) || std::memcmp(e, "ETPF", 4) != 0)
        return false;
    const uint32_t count = le32(e + 8);
    if (!count || count > 1000000)
        return false;
    descs_.resize(size_t(count) * 16);
    std::vector<uint8_t> ids(size_t(count) * 8);
    if (!read_(index + 0x10, uint32_t(descs_.size()), descs_.data()) ||
        !read_(index + 0x10 + descs_.size(), uint32_t(ids.size()), ids.data()))
        return false;
    hashes_.resize(count);
    for (uint32_t i = 0; i < count; ++i)
        hashes_[i] = le64(&ids[size_t(i) * 8]);
    return true;
}

bool IconStore::read_virtual(uint64_t at, uint32_t size, std::vector<uint8_t>& out, const char** why)
{
    out.assign(size, 0);
    uint32_t done = 0;
    while (done < size) {
        const uint64_t pos = at + done;
        // The chunk that holds pos.
        auto it = std::upper_bound(chunks_.begin(), chunks_.end(), pos,
                                   [](uint64_t p, const Chunk& c) { return p < c.virt; });
        if (it == chunks_.begin() || it == chunks_.end())
            return *why = "out of the store", false;
        const size_t k = size_t(it - chunks_.begin()) - 1;
        const Chunk& c = chunks_[k];
        const Chunk& next = chunks_[k + 1];
        if (cached_ != k) {
            const uint64_t stored = next.file - c.file;
            const uint64_t plain = next.virt - c.virt;
            if (stored > (8u << 20) || plain > (64u << 20) || stored < c.pad)
                return *why = "a chunk too big", false;
            std::vector<uint8_t> in(size_t(stored - c.pad));
            if (!read_(c.file, uint32_t(in.size()), in.data()))
                return *why = "the store does not read", false;
            if (c.codec == 0x20) {
                cache_.assign(size_t(plain), 0);
                if (stbi_zlib_decode_buffer(reinterpret_cast<char*>(cache_.data()), int(plain),
                                            reinterpret_cast<const char*>(in.data()), int(in.size())) < 0)
                    return *why = "zlib does not decode", false;
            } else if (c.codec == 0) {
                in.resize(size_t(plain));
                cache_.swap(in);
            } else {
                return *why = "compressed with BCPack", false;
            }
            cached_ = k;
        }
        const uint64_t from = pos - c.virt;
        const uint32_t n = uint32_t(std::min<uint64_t>(size - done, cache_.size() - from));
        std::memcpy(out.data() + done, cache_.data() + from, n);
        done += n;
    }
    return true;
}

bool IconStore::png(uint64_t id, std::vector<uint8_t>& out, const char** why_out)
{
    const char* why = "not in the store";
    struct Why {
        const char*& w;
        const char** o;
        ~Why() { if (o) *o = w; }
    } tell{why, why_out};
    auto it = std::lower_bound(hashes_.begin(), hashes_.end(), id);
    if (it == hashes_.end() || *it != id)
        return false;
    const uint8_t* d = &descs_[size_t(it - hashes_.begin()) * 16];
    const uint32_t d0 = le32(d), d1 = le32(d + 4);
    const uint64_t loc = le64(d + 8);
    const uint32_t w = (d0 & 0x3FFFu) + 1u, h = ((d0 >> 14) & 0x3FFFu) + 1u;
    const uint32_t dxgi = (d1 >> 3) & 0x7Fu, kind = (d1 >> 20) & 0xFu, tile = (d1 >> 24) & 0xFu;
    Format f{};
    if (kind != 2)
        return why = "not a 2D picture", false;
    if (!format_of(dxgi, f))
        return why = "a format this does not read", false;
    if (w > 1024 || h > 1024)
        return why = "too big", false;
    const char* eq = equation(tile, f.bpe);
    if (!eq)
        return why = "a tile mode this does not read", false;
    // The block's size in elements, from its equation.
    uint32_t bx = 0, by = 0;
    for (const char* p = eq; *p; p += 2)
        (p[0] == 'x' ? bx : by)++;
    const uint32_t block_w = 1u << bx, block_h = 1u << by, block_bytes = f.bpe << (bx + by);
    const uint32_t ew = f.bc ? (w + 3) / 4 : w, eh = f.bc ? (h + 3) / 4 : h;
    const uint32_t per_row = (ew + block_w - 1) / block_w, rows = (eh + block_h - 1) / block_h;
    std::vector<uint8_t> tiled;
    if (!read_virtual(0x1000u + (loc & 0x1FFFFFu) * 0x1000u, per_row * rows * block_bytes, tiled, &why))
        return false;
    std::vector<uint8_t> rgba(size_t(w) * h * 4);
    std::vector<uint8_t> px(16 * 4);
    for (uint32_t y = 0; y < eh; ++y)
        for (uint32_t x = 0; x < ew; ++x) {
            uint32_t in = 0, bit = 0;
            for (const char* p = eq; *p; p += 2, ++bit)
                in |= (((p[0] == 'x' ? x : y) >> (p[1] - '0')) & 1u) << bit;
            const uint8_t* e = &tiled[size_t((y / block_h) * per_row + x / block_w) * block_bytes + size_t(in) * f.bpe];
            if (!f.bc) {
                uint8_t* o = &rgba[(size_t(y) * w + x) * 4];
                o[0] = e[f.kind == 9 ? 2 : 0], o[1] = e[1], o[2] = e[f.kind == 9 ? 0 : 2], o[3] = e[3];
                continue;
            }
            switch (f.kind) {
            case 1: bcdec_bc1(e, px.data(), 16); break;
            case 2: bcdec_bc2(e, px.data(), 16); break;
            case 3: bcdec_bc3(e, px.data(), 16); break;
            default: bcdec_bc7(e, px.data(), 16); break;
            }
            for (uint32_t j = 0; j < 4 && y * 4 + j < h; ++j)
                for (uint32_t i = 0; i < 4 && x * 4 + i < w; ++i)
                    std::memcpy(&rgba[(size_t(y * 4 + j) * w + x * 4 + i) * 4], &px[(j * 4 + i) * 4], 4);
        }
    int len = 0;
    unsigned char* png = stbi_write_png_to_mem(rgba.data(), int(w * 4), int(w), int(h), 4, &len);
    if (!png)
        return why = "PNG does not write", false;
    out.assign(png, png + len);
    STBIW_FREE(png);
    return true;
}

#ifdef _WIN32

namespace {

std::mutex g_lock;
IconStore g_store;
bool g_ready = false;
std::unordered_map<uint64_t, std::vector<uint8_t>> g_pngs;  // empty: there is no picture

// The game's open file whose name ends with `name` (like "\\audio.rpf").
std::wstring open_file_named(const wchar_t* name)
{
    const size_t len = wcslen(name);
    for (uintptr_t v = 4; v < 0x100000; v += 4) {
        const HANDLE h = reinterpret_cast<HANDLE>(v);
        if (GetFileType(h) != FILE_TYPE_DISK)
            continue;
        wchar_t path[MAX_PATH]{};
        const DWORD n = GetFinalPathNameByHandleW(h, path, MAX_PATH, FILE_NAME_NORMALIZED);
        if (n && n < MAX_PATH && n >= len && _wcsicmp(path + n - len, name) == 0)
            return path;
    }
    return {};
}

std::wstring find_store()
{
    std::wstring path = open_file_named(L"\\ttdb_ui.ttpf");
    if (!path.empty())
        return path;
    // Not open (yet): it is in data\ttdb\ui of the folder that has audio.rpf.
    std::wstring audio = open_file_named(L"\\audio.rpf");
    if (audio.empty())
        return {};
    audio.resize(audio.size() - wcslen(L"audio.rpf"));
    path = audio + L"data\\ttdb\\ui\\ttdb_ui.ttpf";
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES ? path : std::wstring{};
}

} // namespace

void game_icons_start()
{
    CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
        // The game opens its files a few seconds after it starts.
        for (int tries = 0; tries < 300; ++tries, Sleep(2000)) {
            const std::wstring path = find_store();
            if (path.empty())
                continue;
            const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) {
                log_line("icons: %ls does not open (error %lu)", path.c_str(), GetLastError());
                return 0;
            }
            // The handle stays open for the whole game.
            const StoreRead read = [f](uint64_t at, uint32_t size, uint8_t* out) {
                OVERLAPPED o{};
                o.Offset = DWORD(at), o.OffsetHigh = DWORD(at >> 32);
                DWORD got = 0;
                return ReadFile(f, out, size, &got, &o) && got == size;
            };
            std::lock_guard lock(g_lock);
            if (!g_store.open(read)) {
                log_line("icons: %ls is not a texture store this reads", path.c_str());
                CloseHandle(f);
                return 0;
            }
            g_ready = true;
            log_line("icons: the game's UI pictures are in %ls (%zu pictures)", path.c_str(), g_store.count());
            return 0;
        }
        log_line("icons: the game's ttdb_ui.ttpf was not found");
        return 0;
    }, nullptr, 0, nullptr);
}

bool game_icons_ready()
{
    std::lock_guard lock(g_lock);
    return g_ready;
}

bool game_icon_png(uint64_t id, std::vector<uint8_t>& out)
{
    if (!id)
        return false;
    std::lock_guard lock(g_lock);
    if (!g_ready)
        return false;
    auto it = g_pngs.find(id);
    if (it == g_pngs.end()) {
        std::vector<uint8_t> png;
        const char* why = "";
        if (!g_store.png(id, png, &why)) {
            log_line("icons: picture 0x%016llX: %s", static_cast<unsigned long long>(id), why);
            png.clear();
        }
        it = g_pngs.emplace(id, std::move(png)).first;
    }
    out = it->second;
    return !out.empty();
}

#endif

} // namespace vrp
