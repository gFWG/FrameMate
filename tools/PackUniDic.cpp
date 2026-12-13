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
#include <iomanip>
#include "mecab/PackSystem.h"
#include "mecab/PackMatrix.h"
#include "mecab/CompactFormat.h"
#include <vector>

namespace {
using Bytes = std::vector<unsigned char>;
using Digest = std::array<unsigned char, 32>;
constexpr DWORD blockSize = MyASRFormat::blockSize;

Digest sha256(unsigned char* data, size_t length) {
    Digest digest;
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data, static_cast<ULONG>(length), digest.data(),
                   static_cast<ULONG>(digest.size())) < 0)
        throw std::runtime_error("Cannot hash dictionary");
    return digest;
}

void pack(Bytes& data, const std::filesystem::path& output) {
    std::ofstream out(output, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    const uint64_t size = data.size();
    const auto digest = sha256(data.data(), data.size());
    std::cout << "Decoded bytes " << size << " SHA256 ";
    for (const auto b : digest)
        std::cout << std::hex << std::setfill('0') << std::setw(2) << unsigned(b);
    std::cout << std::dec << std::endl;
    out.write(MyASRFormat::magic, 8);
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
        const bool ok = SetCompressorInformation(encoder, COMPRESS_INFORMATION_CLASS_BLOCK_SIZE, &block,
                                                 sizeof(block)) &&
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
        const auto compressedHash = sha256(buffer.data(), written);
        out.write(reinterpret_cast<const char*>(compressedHash.data()), compressedHash.size());
        out.write(reinterpret_cast<const char*>(buffer.data()), written);
    }
    out.close();
}
} // namespace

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
        data = matrix ? compactMatrix(data) : compactSystem(data);
        pack(data, argv[2]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
