#pragma once

#include <cstddef>

namespace MyASRFormat {
constexpr size_t blockSize = 4 * 1024 * 1024;
constexpr char magic[] = "MALZMS03";
// Header: magic, uint64 decoded length, SHA-256 of all decoded bytes.
// Each block: uint32 compressed length, SHA-256 of compressed bytes, LZMS.
constexpr size_t headerSize = 48;
constexpr size_t blockHeader = 36;
} // namespace MyASRFormat
