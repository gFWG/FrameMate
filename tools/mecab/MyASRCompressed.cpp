#include "MyASRCompressed.h"
#include "common.h"
#include "utils.h"

#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <thread>
#include <vector>

namespace MeCab {
namespace {
constexpr size_t blockSize = 8 * 1024 * 1024;
constexpr size_t headerSize = 8 + 8 + 32;
constexpr unsigned char magic[] = {'M', 'A', 'L', 'Z', 'M', 'S', '0', '2'};

// The original projected UniDic sys.dic and the deduplicated transition
// matrix are fixed build inputs. A digest stored only in the archive would
// detect accidental corruption, but would not establish which data was loaded.
constexpr unsigned char sysDigest[] = {
  0xc6,0x4b,0x05,0x52,0xa5,0x87,0x47,0x74,0x97,0x3a,0x22,0xb8,0x3a,0x61,0x8d,0xc0,
  0x82,0x04,0x41,0x41,0x7b,0x34,0x99,0x34,0x65,0xb1,0xc5,0x76,0xb0,0x0f,0xee,0x0e};
constexpr unsigned char matrixDigest[] = {
  0xd7,0x35,0x74,0xfb,0x90,0xbe,0x1c,0xe9,0xf1,0xbf,0x52,0x8c,0x77,0xe4,0xef,0xbd,
  0xca,0x8e,0xed,0x53,0xfa,0x52,0xc0,0xbc,0x55,0xfd,0xe7,0xaf,0x87,0x4c,0x59,0x55};

struct Chunk { size_t offset, size, output, outputSize; };

uint32_t u32(const unsigned char *p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
         uint32_t(p[3]) << 24;
}

bool hashMatches(const unsigned char *data, size_t length,
                 const unsigned char *expected) {
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  unsigned char digest[32]{};
  bool ok = false;
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0) {
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0) {
      ok = length <= ULONG_MAX &&
          BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(length), 0) >= 0 &&
          BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0 &&
          std::memcmp(digest, expected, sizeof(digest)) == 0;
      BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
  }
  return ok;
}

bool endsWith(const std::string &value, const char *suffix) {
  const size_t n = std::strlen(suffix);
  return value.size() >= n && value.compare(value.size() - n, n, suffix) == 0;
}
}  // namespace

int myasrLoadCompressed(const char *filename, unsigned char **data, size_t *length) {
  *data = nullptr;
  *length = 0;
  const std::string name(filename);
  const bool isSys = endsWith(name, "sys.dic");
  const bool isMatrix = endsWith(name, "matrix.bin");
  if (!isSys && !isMatrix) return 0;
  const std::string compressedName = name + ".lzms";
  const auto wide = Utf8ToWide(compressedName.c_str());
  const DWORD attributes = GetFileAttributesW(wide.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) {
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 0 : -1;
  }
  try {
    std::ifstream file(wide.c_str(), std::ios::binary | std::ios::ate);
    if (!file) return -1;
    const auto end = file.tellg();
    if (end < static_cast<std::streamoff>(headerSize) ||
        end > static_cast<std::streamoff>(128 * 1024 * 1024)) return -1;
    std::vector<unsigned char> packed(static_cast<size_t>(end));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(packed.data()), end)) return -1;
    const auto expectedLength = isSys ? size_t(43296244) : size_t(42417410);
    const auto expectedDigest = isSys ? sysDigest : matrixDigest;
    if (std::memcmp(packed.data(), magic, sizeof(magic)) != 0 ||
        u32(packed.data() + 8) != expectedLength || u32(packed.data() + 12) != 0 ||
        std::memcmp(packed.data() + 16, expectedDigest, 32) != 0) return -1;
    std::vector<Chunk> chunks;
    size_t at = headerSize;
    size_t outputAt = 0;
    while (outputAt < expectedLength) {
      if (at > packed.size() || packed.size() - at < 4) return -1;
      const size_t compressed = u32(packed.data() + at);
      at += 4;
      if (!compressed || compressed > packed.size() - at) return -1;
      const size_t outputSize = std::min(blockSize, expectedLength - outputAt);
      chunks.push_back({at, compressed, outputAt, outputSize});
      at += compressed;
      outputAt += outputSize;
    }
    if (at != packed.size()) return -1;
    std::unique_ptr<unsigned char[]> output(new unsigned char[expectedLength]);
    std::atomic<size_t> next{0};
    std::atomic<bool> ok{true};
    auto worker = [&] {
      DECOMPRESSOR_HANDLE handle = nullptr;
      if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &handle)) {
        ok.store(false);
        return;
      }
      for (;;) {
        const size_t i = next.fetch_add(1);
        if (i >= chunks.size() || !ok.load()) break;
        const auto &chunk = chunks[i];
        SIZE_T actual = 0;
        if (!Decompress(handle, packed.data() + chunk.offset, chunk.size,
                        output.get() + chunk.output, chunk.outputSize, &actual) ||
            actual != chunk.outputSize) {
          ok.store(false);
          break;
        }
      }
      CloseDecompressor(handle);
    };
    const size_t available = std::max(1u, std::thread::hardware_concurrency());
    const size_t threadCount = std::min({size_t(4), chunks.size(), available});
    std::vector<std::thread> threads;
    try {
      for (size_t i = 1; i < threadCount; ++i) threads.emplace_back(worker);
      worker();
    } catch (...) {
      ok.store(false);
    }
    for (auto &thread : threads) thread.join();
    if (!ok.load() || !hashMatches(output.get(), expectedLength, expectedDigest)) return -1;
    *length = expectedLength;
    *data = output.release();
    return 1;
  } catch (...) {
    return -1;
  }
}
}  // namespace MeCab
