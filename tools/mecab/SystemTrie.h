#pragma once

#include <cstdint>
#include <cstring>

namespace MeCab {
// Top bits 00 mark an empty slot, 01 carries a 22-bit base and the
// incoming byte, and 1x carries a terminal (first token << 8 | count).
class SystemTrie {
public:
    SystemTrie() : data_(0), count_(0) {}
    void reset(const void* data, size_t count) {
        data_ = static_cast<const unsigned char*>(data);
        count_ = count;
    }
    bool active() const { return data_ != 0; }
    template <typename Result>
    size_t prefix(const char* key, size_t len, Result* results, size_t capacity) const {
        if (!count_ || !key) return 0;
        uint32_t base = get(0) & 0x3fffffu;
        size_t found = 0;
        for (size_t i = 0; i <= len; ++i) {
            if (base >= count_) return found;
            const uint32_t terminal = get(base);
            if (terminal & 0x80000000u) {
                if (found < capacity) {
                    results[found].value = static_cast<int>(terminal & 0x7fffffffu);
                    results[found].length = i;
                }
                ++found;
            }
            if (i == len) break;
            const size_t position = static_cast<size_t>(base) + static_cast<unsigned char>(key[i]) + 1;
            if (position >= count_) break;
            const uint32_t node = get(position);
            const size_t delta = ((node >> 22) & 255u) + 1;
            if ((node & 0xc0000000u) != 0x40000000u || position < delta || position - delta != base) break;
            base = node & 0x3fffffu;
        }
        return found;
    }

private:
    uint32_t get(size_t index) const {
        uint32_t value;
        std::memcpy(&value, data_ + index * 4, 4);
        return value;
    }
    const unsigned char* data_;
    size_t count_;
};
} // namespace MeCab
