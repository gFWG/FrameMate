#pragma once

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

inline std::vector<unsigned char> compactSystem(const std::vector<unsigned char>& input) {
    auto word = [&](size_t at) {
        uint32_t value;
        std::memcpy(&value, input.data() + at, 4);
        return value;
    };
    if (input.size() < 72 || (word(0) ^ 0xef718f77u) != input.size() || word(4) != 102 || word(8) != 0 ||
        word(12) != 756264 || word(24) % 8 || size_t(72) + word(24) + word(28) + word(32) != input.size() ||
        word(36))
        throw std::runtime_error("Unexpected system dictionary header");
    const size_t count = word(24) / 8;
    const size_t tokens = word(28) / 16;
    if (word(28) % 16 || tokens != 756264) throw std::runtime_error("Invalid token count");
    const size_t sourceFeatures = 72 + count * 8 + tokens * 16;
    const size_t featureLength = word(32);
    std::unordered_map<std::string, unsigned> prefixIds;
    std::vector<std::string> prefixes;
    std::vector<uint32_t> offsets(featureLength, UINT32_MAX);
    struct Entry {
        size_t oldOffset;
        unsigned id;
        std::string lemma, reading;
    };
    std::vector<Entry> entries;
    for (size_t at = 0; at < featureLength;) {
        const char* first = reinterpret_cast<const char*>(input.data() + sourceFeatures + at);
        const void* terminator = std::memchr(first, 0, featureLength - at);
        if (!terminator) throw std::runtime_error("Unterminated dictionary feature");
        const std::string text(first, static_cast<const char*>(terminator));
        std::vector<std::string> fields;
        size_t start = 0;
        for (size_t j = 0; j <= text.size(); ++j) {
            if (j == text.size() || text[j] == ',') {
                fields.push_back(text.substr(start, j - start));
                start = j + 1;
            }
        }
        if (fields.size() != 12 || fields[2] != "*" || fields[3] != "*" || fields[4] != "*" ||
            fields[5] != "*" || fields[6] != "*" || fields[8] != "*" || fields[9] != "*" ||
            fields[10] != "*" || text.find('"') != std::string::npos)
            throw std::runtime_error("Unexpected system feature fields");
        const std::string prefix = fields[0] + ',' + fields[1];
        auto inserted = prefixIds.emplace(prefix, static_cast<unsigned>(prefixes.size()));
        if (inserted.second) prefixes.push_back(prefix);
        if (prefixes.size() > 255) throw std::runtime_error("Too many feature categories");
        entries.push_back({at, inserted.first->second, fields[7], fields[11]});
        at += text.size() + 1;
    }
    if (prefixes.size() != 38) throw std::runtime_error("Unexpected feature category count");
    std::vector<unsigned char> pool(256 * 4, 0);
    for (size_t i = 0; i < prefixes.size(); ++i) {
        uint32_t offset = static_cast<uint32_t>(pool.size());
        std::memcpy(pool.data() + i * 4, &offset, 4);
        pool.insert(pool.end(), prefixes[i].begin(), prefixes[i].end());
        pool.push_back(0);
    }
    for (const auto& entry : entries) {
        offsets[entry.oldOffset] = static_cast<uint32_t>(pool.size());
        pool.push_back(static_cast<unsigned char>(entry.id));
        pool.insert(pool.end(), entry.lemma.begin(), entry.lemma.end());
        pool.push_back(0);
        pool.insert(pool.end(), entry.reading.begin(), entry.reading.end());
        pool.push_back(0);
    }
    std::vector<unsigned char> output(72 + count * 4 + tokens * 8 + pool.size());
    std::memcpy(output.data(), input.data(), 72);
    const auto put = [&](size_t at, uint32_t value) { std::memcpy(output.data() + at, &value, 4); };
    put(0, static_cast<uint32_t>(output.size()) ^ 0xef718f77u);
    put(24, static_cast<uint32_t>(count * 4));
    put(28, static_cast<uint32_t>(tokens * 8));
    put(32, static_cast<uint32_t>(pool.size()));
    put(36, 0x3254414du);
    for (size_t i = 0; i < count; ++i) {
        const int32_t base = static_cast<int32_t>(word(72 + i * 8));
        const uint32_t check = word(76 + i * 8);
        uint32_t encoded = 0;
        if (base < 0) {
            if (check != i || base == INT32_MIN) throw std::runtime_error("Invalid terminal node");
            const uint32_t value = static_cast<uint32_t>(-base - 1);
            if (!(value & 255u) || (value >> 8) + (value & 255u) > tokens)
                throw std::runtime_error("Terminal references invalid tokens");
            encoded = 0x80000000u | value;
        } else if (i == 0 || check != 0) {
            if (base <= 0 || size_t(base) >= count || base >= (1 << 22) ||
                (i && (i <= check || i - check > 256)))
                throw std::runtime_error("Invalid trie node");
            encoded = 0x40000000u | static_cast<uint32_t>(base) |
                      (i ? static_cast<uint32_t>(i - check - 1) << 22 : 0);
        } else if (base) {
            throw std::runtime_error("Unexpected unused trie node");
        }
        put(72 + i * 4, encoded);
    }
    const size_t sourceTokens = 72 + count * 8;
    const size_t targetTokens = 72 + count * 4;
    for (size_t i = 0; i < tokens; ++i) {
        const size_t at = sourceTokens + i * 16;
        uint16_t lc, rc, pos;
        std::memcpy(&lc, input.data() + at, 2);
        std::memcpy(&rc, input.data() + at + 2, 2);
        std::memcpy(&pos, input.data() + at + 4, 2);
        const uint32_t feature = word(at + 8);
        if (lc != rc || lc >= word(16) || rc >= word(20) || pos != 1 || word(at + 12) ||
            feature >= word(32) || offsets[feature] == UINT32_MAX)
            throw std::runtime_error("Unexpected system token fields");
        std::memcpy(output.data() + targetTokens + i * 8, input.data() + at, 2);
        std::memcpy(output.data() + targetTokens + i * 8 + 2, input.data() + at + 6, 2);
        put(targetTokens + i * 8 + 4, offsets[feature]);
    }
    std::memcpy(output.data() + targetTokens + tokens * 8, pool.data(), pool.size());
    return output;
}
