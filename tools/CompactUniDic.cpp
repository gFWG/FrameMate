#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
// MeCab dictionary v102, little-endian Windows x64. Each 16-byte token
// contains a 32-bit byte offset into the NUL-terminated feature string pool.
constexpr size_t headerBytes = 72;
constexpr size_t tokenBytes = 16;
constexpr size_t featureOffsetInToken = 8;
constexpr uint32_t dictionaryMagic = 0xef718f77;

uint32_t readWord(const char* ptr) {
    uint32_t value;
    std::memcpy(&value, ptr, sizeof(value));
    return value;
}

void writeWord(char* ptr, uint32_t value) {
    std::memcpy(ptr, &value, sizeof(value));
}

std::string projectFeatures(std::string_view record) {
    std::string projected;
    size_t start = 0;
    bool quoted = false;
    size_t column = 0;
    // Preserve raw CSV quoting and the field positions that Tokenizer consumes.
    for (size_t i = 0; i <= record.size(); ++i) {
        if (i < record.size()) {
            if (record[i] == '"') quoted = !quoted;
            if (quoted || record[i] != ',') continue;
        }
        if (column) projected += ',';
        if (column == 0 || column == 1 || column == 7 || column == 11)
            projected += record.substr(start, i - start);
        else
            projected += '*';
        if (++column == 12) return projected;
        start = i + 1;
    }
    throw std::runtime_error("Incomplete UniDic feature record");
}

void compact(const std::filesystem::path& source, const std::filesystem::path& destination) {
    const auto size = std::filesystem::file_size(source);
    if (size < headerBytes || size > UINT32_MAX)
        throw std::runtime_error("Invalid UniDic dictionary size");
    std::vector<char> data(static_cast<size_t>(size));
    std::ifstream input(source, std::ios::binary);
    if (!input.read(data.data(), data.size()))
        throw std::runtime_error("Cannot read UniDic dictionary");

    const size_t count = readWord(data.data() + 12);
    const size_t tokenStart = headerBytes + readWord(data.data() + 24);
    const size_t tokenSection = readWord(data.data() + 28);
    const size_t poolSize = readWord(data.data() + 32);
    const size_t poolStart = tokenStart + tokenSection;
    if (readWord(data.data()) != (size ^ dictionaryMagic) ||
        readWord(data.data() + 4) != 102 || readWord(data.data() + 8) != 0 ||
        tokenSection != count * tokenBytes || poolStart + poolSize != size)
        throw std::runtime_error("Unsupported MeCab system dictionary");

    std::unordered_map<std::string, uint32_t> offsets;
    std::string pool;
    const std::string_view original(data.data() + poolStart, poolSize);
    for (size_t i = 0; i < count; ++i) {
        char* field = data.data() + tokenStart + i * tokenBytes + featureOffsetInToken;
        const size_t offset = readWord(field);
        const auto end = original.find('\0', offset);
        if (end == std::string_view::npos) throw std::runtime_error("Invalid feature offset");
        auto key = projectFeatures(original.substr(offset, end - offset));
        // Assign offsets on first occurrence in token order. The output does
        // not depend on hash table iteration order or build configuration.
        const auto [it, inserted] = offsets.try_emplace(std::move(key), static_cast<uint32_t>(pool.size()));
        if (inserted) {
            pool += it->first;
            pool += '\0';
        }
        writeWord(field, it->second);
    }

    writeWord(data.data(), static_cast<uint32_t>(poolStart + pool.size()) ^ dictionaryMagic);
    writeWord(data.data() + 32, static_cast<uint32_t>(pool.size()));
    std::ofstream output(destination, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output.write(data.data(), poolStart);
    output.write(pool.data(), pool.size());
    output.close();
    std::cout << count << " UniDic tokens, " << offsets.size() << " distinct feature records\n";
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    try {
        compact(argv[1], argv[2]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
