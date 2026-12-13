// Build-only companion to the MeCab reader. All integers are little-endian.
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
using Bytes = std::vector<unsigned char>;
using Digest = std::array<unsigned char, 32>;
constexpr DWORD blockSize = 8 * 1024 * 1024;

Digest sha256(Bytes& data) {
    Digest digest;
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data.data(), static_cast<ULONG>(data.size()),
                   digest.data(), static_cast<ULONG>(digest.size())) < 0)
        throw std::runtime_error("Cannot hash dictionary");
    return digest;
}

// Merge only byte-identical rows/columns. IDs still used by system and unknown
// tokens (including BOS/EOS) keep their original 0..5980 numbering.
Bytes compactMatrix(const Bytes& input) {
    constexpr uint16_t n = 5981;
    constexpr uint16_t expectedDimensions[]{n, n};
    if (input.size() != 4 + size_t(n) * n * 2 || std::memcmp(input.data(), expectedDimensions, 4))
        throw std::runtime_error("Unexpected matrix dimensions");
    const auto cell = [&](size_t row, size_t column) {
        return reinterpret_cast<const char*>(input.data() + 4 + 2 * (row * n + column));
    };
    std::vector<uint16_t> rowIds(n), colIds(n), rows, cols;
    const auto dedup = [&](bool transpose, auto& ids, auto& unique) {
        std::unordered_map<std::string, uint16_t> index;
        std::string key(n * 2, '\0');
        for (uint16_t i = 0; i < n; ++i) {
            if (transpose) {
                for (size_t j = 0; j < n; ++j)
                    std::memcpy(key.data() + 2 * j, cell(j, i), 2);
            } else {
                std::memcpy(key.data(), cell(i, 0), key.size());
            }
            const auto [it, added] = index.try_emplace(key, static_cast<uint16_t>(unique.size()));
            if (added) unique.push_back(i);
            ids[i] = it->second;
        }
    };
    dedup(false, rowIds, rows);
    dedup(true, colIds, cols);
    const uint16_t dims[]{n, n, static_cast<uint16_t>(cols.size()), static_cast<uint16_t>(rows.size())};
    Bytes result(16 + 4 * n + 2 * rows.size() * cols.size());
    std::memcpy(result.data(), "MAMAT001", 8);
    std::memcpy(result.data() + 8, dims, 8);
    std::memcpy(result.data() + 16, colIds.data(), 2 * n);
    std::memcpy(result.data() + 16 + 2 * n, rowIds.data(), 2 * n);
    auto* costs = result.data() + 16 + 4 * n;
    for (size_t r = 0; r < rows.size(); ++r)
        for (size_t c = 0; c < cols.size(); ++c)
            std::memcpy(costs + 2 * (r * cols.size() + c), cell(rows[r], cols[c]), 2);
    for (size_t r = 0; r < n; ++r)
        for (size_t c = 0; c < n; ++c)
            if (std::memcmp(costs + 2 * (rowIds[r] * cols.size() + colIds[c]), cell(r, c), 2))
                throw std::runtime_error("A connection cost changed");
    return result;
}

void pack(Bytes& data, const std::filesystem::path& output) {
    std::ofstream out(output, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    const uint64_t size = data.size();
    const auto digest = sha256(data);
    out.write("MALZMS02", 8);
    out.write(reinterpret_cast<const char*>(&size), sizeof(size));
    out.write(reinterpret_cast<const char*>(digest.data()), digest.size());
    Bytes buffer(blockSize + 65536);
    Bytes check(blockSize);
    for (size_t i = 0; i < data.size(); i += blockSize) {
        const size_t n = std::min<size_t>(blockSize, data.size() - i);
        DWORD block = blockSize;
        COMPRESSOR_HANDLE encoder{};
        if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &encoder))
            throw std::runtime_error("Cannot create LZMS compressor");
        size_t written{};
        const bool ok = SetCompressorInformation(encoder, COMPRESS_INFORMATION_CLASS_BLOCK_SIZE,
                                                  &block, sizeof(block)) &&
                        Compress(encoder, data.data() + i, n, buffer.data(), buffer.size(), &written);
        CloseCompressor(encoder);
        if (!ok) throw std::runtime_error("LZMS compression failed");
        DECOMPRESSOR_HANDLE decoder{};
        if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &decoder))
            throw std::runtime_error("Cannot create LZMS decompressor");
        size_t decoded{};
        const bool verified = Decompress(decoder, buffer.data(), written, check.data(), n, &decoded);
        CloseDecompressor(decoder);
        if (!verified || decoded != n || std::memcmp(check.data(), data.data() + i, n))
            throw std::runtime_error("Compressed block did not round-trip");
        const auto length = static_cast<uint32_t>(written);
        out.write(reinterpret_cast<const char*>(&length), sizeof(length));
        out.write(reinterpret_cast<const char*>(buffer.data()), written);
    }
    out.close();
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    try {
        const std::filesystem::path source(argv[1]);
        const auto length = std::filesystem::file_size(source);
        const bool matrix = source.filename() == "matrix.bin";
        if (length != (matrix ? 71544726 : 43296244))
            throw std::runtime_error("Unexpected UniDic resource length");
        Bytes data(length);
        std::ifstream input(source, std::ios::binary);
        if (!input.read(reinterpret_cast<char*>(data.data()), data.size()))
            throw std::runtime_error("Cannot read UniDic resource");
        if (matrix) data = compactMatrix(data);
        pack(data, argv[2]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
