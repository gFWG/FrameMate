#pragma once
#include <cstdint>
#include <cstring>
#include <cstddef>

// Little-endian Windows x64 format. Every block has fixed-size metadata and
// exception lookup touches at most one 64-bit bitmap.
namespace MyAsrMatrix {
constexpr size_t headerBytes = 32;
// Per block: two 16-element int16 baselines, 225 interior nibbles (113
// bytes), four 64-bit exception masks, four uint16 rank prefixes, padding.
// The offsets table points into the shared array of exact int16 exceptions.
constexpr size_t blockBytes = 220;
inline uint16_t u16(const unsigned char* p) {
    uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}
inline int16_t s16(const unsigned char* p) {
    int16_t v;
    std::memcpy(&v, p, 2);
    return v;
}
inline uint32_t u32(const unsigned char* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
inline uint64_t u64(const unsigned char* p) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    return v;
}
inline unsigned popcount(uint64_t n) {
    n -= (n >> 1) & UINT64_C(0x5555555555555555);
    n = (n & UINT64_C(0x3333333333333333)) + ((n >> 2) & UINT64_C(0x3333333333333333));
    n = (n + (n >> 4)) & UINT64_C(0x0f0f0f0f0f0f0f0f);
    return static_cast<unsigned>((n * UINT64_C(0x0101010101010101)) >> 56);
}
inline uint64_t spread16(uint64_t v) {
    v = (v | (v << 24)) & UINT64_C(0x000000ff000000ff);
    v = (v | (v << 12)) & UINT64_C(0x000f000f000f000f);
    v = (v | (v << 6)) & UINT64_C(0x0303030303030303);
    return (v | (v << 3)) & UINT64_C(0x1111111111111111);
}
struct View {
    const unsigned char *maps = nullptr, *offsets = nullptr, *blocks = nullptr, *exceptions = nullptr;
    uint16_t left = 0, right = 0, cols = 0, rows = 0;
    uint32_t blockCols = 0, blockCount = 0, exceptionCount = 0;
    bool open(const unsigned char* p, size_t bytes) {
        if (bytes < headerBytes || std::memcmp(p, "MAMAT002", 8)) return false;
        left = u16(p + 8);
        right = u16(p + 10);
        cols = u16(p + 12);
        rows = u16(p + 14);
        blockCols = u32(p + 16);
        blockCount = u32(p + 20);
        exceptionCount = u32(p + 24);
        if (!left || !right || !cols || !rows || blockCols != (cols + 15u) / 16 ||
            blockCount != blockCols * ((rows + 15u) / 16) || u32(p + 28) != 0)
            return false;
        const size_t mapBytes = 2u * (size_t(left) + right);
        const size_t offsetsBytes = 4u * (size_t(blockCount) + 1);
        const size_t expected = headerBytes + mapBytes + offsetsBytes + size_t(blockCount) * blockBytes +
                                size_t(exceptionCount) * 2;
        if (expected != bytes) return false;
        maps = p + headerBytes;
        offsets = maps + mapBytes;
        blocks = offsets + offsetsBytes;
        exceptions = blocks + size_t(blockCount) * blockBytes;
        if (u32(offsets) != 0 || u32(offsets + 4u * blockCount) != exceptionCount) return false;
        for (size_t i = 0; i < left; ++i)
            if (u16(maps + 2 * i) >= cols) return false;
        for (size_t i = 0; i < right; ++i)
            if (u16(maps + 2u * (left + i)) >= rows) return false;
        for (size_t b = 0; b < blockCount; ++b) {
            const auto* q = blocks + b * blockBytes;
            const auto first = u32(offsets + 4 * b), end = u32(offsets + 4 * (b + 1));
            if (first > end || end > exceptionCount) return false;
            unsigned total = 0;
            for (unsigned k = 0; k < 4; ++k) {
                if (u16(q + 209 + 2 * k) != total) return false;
                const auto bits = u64(q + 177 + 8 * k);
                for (unsigned j = 0; j < 4 && k * 64 + j * 16 < 225; ++j) {
                    const unsigned n = k * 64 + j * 16;
                    const uint64_t codes = u64(q + 64 + n / 2);
                    const uint64_t markers =
                        codes & (codes >> 1) & (codes >> 2) & (codes >> 3) & UINT64_C(0x1111111111111111);
                    const unsigned remaining = 225 - n;
                    const unsigned length = remaining < 16 ? remaining : 16;
                    const uint64_t valid = length == 16 ? UINT64_MAX : (UINT64_C(1) << (4 * length)) - 1;
                    if ((markers & valid) != spread16((bits >> (16 * j)) & 0xffffu)) return false;
                }
                if (k == 3 && (bits >> 33)) return false;
                total += popcount(bits);
            }
            if (end - first != total) return false;
        }
        return true;
    }
    int at(uint16_t rc, uint16_t lc) const {
        const unsigned x = u16(maps + 2u * rc), y = u16(maps + 2u * (left + lc));
        const unsigned bi = (y / 16) * blockCols + x / 16;
        const auto* q = blocks + size_t(bi) * blockBytes;
        const unsigned row = y % 16, col = x % 16;
        if (!col) return s16(q + 2 * row);
        if (!row) return s16(q + 32 + 2 * col);
        const unsigned i = (row - 1) * 15 + col - 1;
        const unsigned code = (q[64 + i / 2] >> (4 * (i % 2))) & 15;
        if (code != 15)
            return int(s16(q + 2 * (y % 16))) + int(s16(q + 32 + 2 * (x % 16))) - int(s16(q)) + int(code) -
                   7;
        const unsigned k = i / 64, bit = i % 64;
        const uint64_t mask = bit ? (UINT64_C(1) << bit) - 1 : 0;
        const size_t index =
            u32(offsets + 4u * bi) + u16(q + 209 + 2 * k) + popcount(u64(q + 177 + 8 * k) & mask);
        return s16(exceptions + 2 * index);
    }
};
} // namespace MyAsrMatrix
