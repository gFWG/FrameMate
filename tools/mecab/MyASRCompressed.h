#pragma once

#include <cstddef>

namespace MeCab {

// Returns 1 for a verified compressed resource, 0 if no compressed resource
// exists, and -1 for malformed or unreadable data. The caller owns *data.
int myasrLoadCompressed(const char *filename, unsigned char **data,
                        size_t *length);

}  // namespace MeCab
