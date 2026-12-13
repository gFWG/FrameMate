#pragma once
#include "MatrixCodec.h"
#include <vector>
#include <string>
#include <unordered_map>
#include <stdexcept>
#include <cstring>
#include <iostream>

inline std::vector<unsigned char> compactMatrix(const std::vector<unsigned char>& input) {
    using Bytes = std::vector<unsigned char>;
    constexpr uint16_t n = 5981;
    if (input.size() != 4 + size_t(n) * n * 2 || MyAsrMatrix::u16(input.data()) != n ||
        MyAsrMatrix::u16(input.data() + 2) != n)
        throw std::runtime_error("Unexpected matrix dimensions");
    const auto cell = [&](size_t y, size_t x) {
        return MyAsrMatrix::s16(input.data() + 4 + 2 * (y * n + x));
    };
    std::vector<uint16_t> rowIds(n), colIds(n), rows, cols;
    const auto dedup = [&](bool transpose, std::vector<uint16_t>& ids, std::vector<uint16_t>& unique) {
        std::unordered_map<std::string, uint16_t> index;
        std::string key(n * 2, '\0');
        for (uint16_t i = 0; i < n; ++i) {
            if (transpose) {
                for (size_t j = 0; j < n; ++j)
                    std::memcpy(&key[2 * j], input.data() + 4 + 2 * (j * n + i), 2);
            } else
                std::memcpy(&key[0], input.data() + 4 + 2 * size_t(i) * n, key.size());
            const auto r = index.emplace(key, static_cast<uint16_t>(unique.size()));
            if (r.second) unique.push_back(i);
            ids[i] = r.first->second;
        }
    };
    dedup(false, rowIds, rows);
    dedup(true, colIds, cols);
    const uint32_t blockCols = static_cast<uint32_t>((cols.size() + 15) / 16);
    const uint32_t blockRows = static_cast<uint32_t>((rows.size() + 15) / 16);
    const uint32_t count = blockCols * blockRows;
    const size_t prefix = MyAsrMatrix::headerBytes + 4u * n + 4u * (count + 1);
    Bytes output(prefix + size_t(count) * MyAsrMatrix::blockBytes, 0);
    const auto put16 = [&](size_t i, uint16_t v) { std::memcpy(output.data() + i, &v, 2); };
    const auto put32 = [&](size_t i, uint32_t v) { std::memcpy(output.data() + i, &v, 4); };
    std::memcpy(output.data(), "MAMAT002", 8);
    put16(8, n);
    put16(10, n);
    put16(12, static_cast<uint16_t>(cols.size()));
    put16(14, static_cast<uint16_t>(rows.size()));
    put32(16, blockCols);
    put32(20, count);
    size_t maps = MyAsrMatrix::headerBytes;
    for (size_t i = 0; i < n; ++i) {
        put16(maps + 2 * i, colIds[i]);
        put16(maps + 2u * (n + i), rowIds[i]);
    }
    const size_t offsets = maps + 4u * n;
    Bytes exceptions;
    for (uint32_t bi = 0; bi < count; ++bi) {
        const size_t q = prefix + size_t(bi) * MyAsrMatrix::blockBytes;
        const size_t baseY = size_t(bi / blockCols) * 16, baseX = size_t(bi % blockCols) * 16;
        int16_t rowBase[16]{}, colBase[16]{};
        for (unsigned j = 0; j < 16; ++j) {
            if (baseY + j < rows.size()) rowBase[j] = cell(rows[baseY + j], cols[baseX]);
            if (baseX + j < cols.size()) colBase[j] = cell(rows[baseY], cols[baseX + j]);
            put16(q + 2 * j, static_cast<uint16_t>(rowBase[j]));
            put16(q + 32 + 2 * j, static_cast<uint16_t>(colBase[j]));
        }
        put32(offsets + 4u * bi, static_cast<uint32_t>(exceptions.size() / 2));
        unsigned local = 0;
        for (unsigned i = 0; i < 225; ++i) {
            if (i % 64 == 0) put16(q + 209 + 2 * (i / 64), static_cast<uint16_t>(local));
            const unsigned y = i / 15 + 1, x = i % 15 + 1;
            int residual = 0;
            int16_t actual = 0;
            if (baseY + y < rows.size() && baseX + x < cols.size()) {
                actual = cell(rows[baseY + y], cols[baseX + x]);
                residual = int(actual) - int(rowBase[y]) - int(colBase[x]) + int(rowBase[0]);
            }
            const bool exception = residual < -7 || residual > 7;
            const unsigned code = exception ? 15 : unsigned(residual + 7);
            output[q + 64 + i / 2] |= static_cast<unsigned char>(code << (4 * (i % 2)));
            if (exception) {
                output[q + 177 + i / 8] |= static_cast<unsigned char>(1u << (i % 8));
                const auto* bytes = reinterpret_cast<const unsigned char*>(&actual);
                exceptions.insert(exceptions.end(), bytes, bytes + 2);
                ++local;
            }
        }
    }
    put32(offsets + 4u * count, static_cast<uint32_t>(exceptions.size() / 2));
    put32(24, static_cast<uint32_t>(exceptions.size() / 2));
    output.insert(output.end(), exceptions.begin(), exceptions.end());
    MyAsrMatrix::View view;
    if (!view.open(output.data(), output.size()))
        throw std::runtime_error("Matrix codec validation failed");
    for (uint16_t y = 0; y < n; ++y)
        for (uint16_t x = 0; x < n; ++x)
            if (view.at(x, y) != cell(y, x)) throw std::runtime_error("Matrix round trip changed a cost");
    std::cout << "Matrix " << rows.size() << " rows " << cols.size() << " columns, " << output.size()
              << " bytes, " << exceptions.size() / 2 << " exceptions; every original cost verified.\n";
    return output;
}
