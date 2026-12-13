#pragma once

#include <cstddef>
#include <memory>
#include <string>

namespace MeCab {

// One Viterbi::open loads sys.dic first, then matrix.bin. Keep the second
// verified allocation only until it is transferred to the connector. Failure
// anywhere in between leaves cleanup to the scope, including nested opens.
struct MyASRLoadScope {
    MyASRLoadScope();
    ~MyASRLoadScope();
    MyASRLoadScope(const MyASRLoadScope&) = delete;
    MyASRLoadScope& operator=(const MyASRLoadScope&) = delete;

    MyASRLoadScope* previous;
    std::string pendingName;
    std::unique_ptr<unsigned char[]> pending;
    size_t pendingSize = 0;
};

// Returns 1 on success, 0 for a raw dictionary, -1 for invalid data.
// The caller owns *data on success.
int myasrLoadCompressed(const char* filename, unsigned char** data, size_t* length);

} // namespace MeCab
