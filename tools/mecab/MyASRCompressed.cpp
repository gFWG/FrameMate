#include "MyASRCompressed.h"
#include "CompactFormat.h"
#include "common.h"
#include "utils.h"

#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

namespace MeCab {
namespace {
using namespace MyASRFormat;
thread_local MyASRLoadScope* currentLoad = nullptr;

struct Resource {
    const char* name;
    size_t bytes;
    const char* sha256;
};

// Pin decoded contents independently of the Windows compressor version.
constexpr Resource systemFile{"sys.dic", 21032424,
                              "813beb00d9e2cb916f9d8de77575bb5cf8d507f17ce8b95fc079d6b86e00feea"};
constexpr Resource matrixFile{"matrix.bin", 27163612,
                              "3dc10429cf008b1716c6f36895aca46122fa82f91ab3dde8cc9f6ce399cc68dd"};

bool matches(const unsigned char* data, size_t size, const unsigned char* expected) {
    unsigned char hash[32];
    return BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(data),
                      static_cast<ULONG>(size), hash, sizeof(hash)) >= 0 &&
           std::memcmp(hash, expected, sizeof(hash)) == 0;
}

struct Stream {
    explicit Stream(const Resource& file) : spec(file) {}
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    const Resource& spec;
    HANDLE file = INVALID_HANDLE_VALUE, mapping = nullptr;
    const unsigned char* view = nullptr;
    size_t size = 0;
    std::unique_ptr<unsigned char[]> output;
    std::atomic<size_t> remaining{0};

    ~Stream() {
        if (view) UnmapViewOfFile(view);
        if (mapping) CloseHandle(mapping);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }

    int open(const std::string& directory) {
        const auto path = Utf8ToWide((directory + spec.name + ".lzms").c_str());
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 0 : -1;
        }
        LARGE_INTEGER bytes{};
        if (!GetFileSizeEx(file, &bytes) || bytes.QuadPart < LONGLONG(headerSize) ||
            bytes.QuadPart > 128 * 1024 * 1024)
            return -1;
        size = static_cast<size_t>(bytes.QuadPart);
        mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!mapping) return -1;
        view = static_cast<const unsigned char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
        return view ? 1 : -1;
    }
};

struct Block {
    Stream* stream;
    const unsigned char* packed;
    size_t size, offset, length;
};

// A mapped network or removable drive can become unavailable mid-read.
// Confine SEH to leaf routines, without swallowing unrelated faults.
int pageError(DWORD code) {
    return code == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

bool parse(Stream& s, Block* blocks, size_t count) {
    __try {
        uint64_t length;
        std::memcpy(&length, s.view + 8, 8);
        if (length != s.spec.bytes || std::memcmp(s.view, magic, 8)) return false;
        const char* hex = "0123456789abcdef";
        for (size_t i = 0; i < 32; ++i) {
            const unsigned char byte = s.view[16 + i];
            if (hex[byte >> 4] != s.spec.sha256[i * 2] || hex[byte & 15] != s.spec.sha256[i * 2 + 1])
                return false;
        }
        size_t cursor = headerSize;
        for (size_t i = 0; i < count; ++i) {
            if (s.size - cursor < blockHeader) return false;
            uint32_t packedSize;
            std::memcpy(&packedSize, s.view + cursor, 4);
            cursor += blockHeader;
            if (!packedSize || packedSize > s.size - cursor) return false;
            const size_t offset = i * blockSize;
            blocks[i] = {&s, s.view + cursor, packedSize, offset,
                         (std::min)(blockSize, s.spec.bytes - offset)};
            cursor += packedSize;
        }
        return cursor == s.size;
    } __except (pageError(GetExceptionCode())) {
        return false;
    }
}

bool decode(DECOMPRESSOR_HANDLE handle, const Block& b) {
    __try {
        Stream& s = *b.stream;
        SIZE_T actual = 0;
        if (!matches(b.packed, b.size, b.packed - 32) ||
            !Decompress(handle, const_cast<PUCHAR>(b.packed), b.size, s.output.get() + b.offset, b.length,
                        &actual) ||
            actual != b.length)
            return false;
        // The last block of each file sees all prior writes and verifies its
        // entire output while the other workers can continue on the other file.
        return s.remaining.fetch_sub(1) != 1 || matches(s.output.get(), s.spec.bytes, s.view + 16);
    } __except (pageError(GetExceptionCode())) {
        return false;
    }
}

bool loadPair(Stream& sys, Stream& matrix) {
    std::vector<Block> blocks;
    for (Stream* stream : {&sys, &matrix}) {
        const size_t count = (stream->spec.bytes + blockSize - 1) / blockSize;
        const size_t first = blocks.size();
        blocks.resize(first + count);
        if (!parse(*stream, blocks.data() + first, count)) return false;
        stream->output.reset(new unsigned char[stream->spec.bytes]);
        stream->remaining = count;
    }
    // With equal output sizes, compressed bytes approximate decoding work.
    std::sort(blocks.begin(), blocks.end(), [](const Block& a, const Block& b) { return a.size > b.size; });
    std::atomic<size_t> next{0};
    std::atomic<bool> ok{true};
    auto worker = [&] {
        DECOMPRESSOR_HANDLE handle = nullptr;
        if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &handle)) {
            ok = false;
            return;
        }
        while (ok.load()) {
            const size_t i = next.fetch_add(1);
            if (i >= blocks.size()) break;
            if (!decode(handle, blocks[i])) ok = false;
        }
        CloseDecompressor(handle);
    };
    std::thread extra[3];
    const unsigned concurrency = (std::min)(4u, std::thread::hardware_concurrency());
    for (unsigned i = 1; i < concurrency; ++i) {
        try {
            extra[i - 1] = std::thread(worker);
        } catch (...) {
            break;
        } // Fewer workers still consume the same queue.
    }
    worker();
    for (auto& t : extra)
        if (t.joinable()) t.join();
    return ok.load();
}
} // namespace

MyASRLoadScope::MyASRLoadScope() : previous(currentLoad) {
    currentLoad = this;
}
MyASRLoadScope::~MyASRLoadScope() {
    currentLoad = previous;
}

int myasrLoadCompressed(const char* filename, unsigned char** data, size_t* length) {
    *data = nullptr;
    *length = 0;
    try {
        const std::string path(filename);
        const size_t prefix = path.find_last_of("/\\") + 1;
        const std::string leaf = path.substr(prefix);
        const bool sysFirst = leaf == systemFile.name;
        if (!sysFirst && leaf != matrixFile.name) return 0;
        if (currentLoad && currentLoad->pending && currentLoad->pendingName == path) {
            *length = currentLoad->pendingSize;
            *data = currentLoad->pending.release();
            return 1;
        }
        const std::string dir = path.substr(0, prefix);
        Stream sys(systemFile), matrix(matrixFile);
        const int a = sys.open(dir), b = matrix.open(dir);
        if (a == 0 && b == 0) return 0;
        if (a != 1 || b != 1 || !loadPair(sys, matrix)) return -1;
        Stream& first = sysFirst ? sys : matrix;
        Stream& second = sysFirst ? matrix : sys;
        if (currentLoad) {
            currentLoad->pendingName = dir + second.spec.name;
            currentLoad->pendingSize = second.spec.bytes;
            currentLoad->pending = std::move(second.output);
        }
        *length = first.spec.bytes;
        *data = first.output.release();
        return 1;
    } catch (...) {
        return -1;
    }
}
} // namespace MeCab
