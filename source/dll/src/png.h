// CAPTURA: escribe un PNG sin comprimir (deflate "stored"): no necesita ninguna biblioteca.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

inline uint32_t crc32(const uint8_t *p, size_t n, uint32_t c = 0) {
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t v = i;
            for (int k = 0; k < 8; ++k) v = v & 1 ? 0xedb88320u ^ v >> 1 : v >> 1;
            table[i] = v;
        }
    c = ~c;
    while (n--) c = table[(c ^ *p++) & 255] ^ c >> 8;
    return ~c;
}

inline bool write_png(const std::string &path, int w, int h, const uint8_t *rgba) {
    std::string raw;
    raw.reserve(size_t(h) * (w * 4 + 1));
    for (int y = 0; y < h; ++y) raw += '\0', raw.append(reinterpret_cast<const char *>(rgba) + size_t(y) * w * 4, size_t(w) * 4);
    std::string z = "\x78\x01";
    uint32_t a = 1, b = 0;
    for (const unsigned char c : raw) a = (a + c) % 65521, b = (b + a) % 65521;
    for (size_t at = 0; at < raw.size(); at += 65535) {
        const size_t n = std::min<size_t>(65535, raw.size() - at);
        z += char(at + n == raw.size());
        z += char(n & 255), z += char(n >> 8), z += char(~n & 255), z += char(~n >> 8 & 255);
        z.append(raw, at, n);
    }
    const uint32_t adler = b << 16 | a;
    for (int i = 3; i >= 0; --i) z += char(adler >> 8 * i);

    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const auto be = [](uint32_t v) { return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; };
    const auto chunk = [&](const char *type, const std::string &data) {
        const std::string body = type + data;
        const std::string out = be(uint32_t(data.size())) + body + be(crc32(reinterpret_cast<const uint8_t *>(body.data()), body.size()));
        std::fwrite(out.data(), 1, out.size(), f);
    };
    std::fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    chunk("IHDR", be(uint32_t(w)) + be(uint32_t(h)) + std::string("\x08\x06\x00\x00\x00", 5));
    chunk("IDAT", z);
    chunk("IEND", "");
    return std::fclose(f) == 0;
}

