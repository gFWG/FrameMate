Replace-Once 'dictionary.h' '#include "darts.h"' @'
#include "darts.h"
#include "SystemTrie.h"
'@
Replace-Once 'dictionary.h' '    return da_.commonPrefixSearch(key, result, rlen, len);' @'
    if (compactTrie_.active()) return compactTrie_.prefix(key, len, result, rlen);
    return da_.commonPrefixSearch(key, result, rlen, len);
'@
Replace-Once 'dictionary.h' '    da_.exactMatchSearch(key, n);' @'
    if (compactTrie_.active()) {
      const size_t len = std::strlen(key);
      std::vector<result_type> matches(len + 1);
      const size_t count = compactTrie_.prefix(key, len, matches.data(), matches.size());
      n.value = -1;
      n.length = 0;
      if (count && matches[count - 1].length == len) n = matches[count - 1];
      return n;
    }
    da_.exactMatchSearch(key, n);
'@
Replace-Once 'dictionary.h' '  size_t token_size(const result_type &n) const { return 0xff & n.value; }' @'
  Token token_at(const result_type &n, size_t j) const {
    if (!compactTrie_.active()) return *(token(n) + j);
    const char *p = reinterpret_cast<const char *>(token_) + ((n.value >> 8) + j) * 8;
    Token t{};
    std::memcpy(&t.lcAttr, p, 2);
    t.rcAttr = t.lcAttr;
    t.posid = 1;
    std::memcpy(&t.wcost, p + 2, 2);
    std::memcpy(&t.feature, p + 4, 4);
    return t;
  }
  size_t token_size(const result_type &n) const { return 0xff & n.value; }
'@
Replace-Once 'dictionary.h' '  const char  *feature(const Token &t) const { return feature_ + t.feature; }' @'
  const char  *feature(const Token &t) const { return feature_ + t.feature; }
  bool packed_feature() const { return compactTrie_.active(); }
  // Allocate from the lattice. MeCab clients may keep node->feature until
  // the next parse, so a scratch string shared by nodes would be incorrect.
  template <class Arena>
  const char *expanded_feature(const Token &t, Arena *arena) const {
    const unsigned char *entry = reinterpret_cast<const unsigned char *>(feature_ + t.feature);
    uint32_t prefixOffset;
    std::memcpy(&prefixOffset, feature_ + static_cast<size_t>(*entry) * 4, 4);
    const char *prefix = feature_ + prefixOffset;
    const char *lemma = reinterpret_cast<const char *>(entry + 1);
    const size_t a = std::strlen(prefix), b = std::strlen(lemma);
    const char *reading = lemma + b + 1;
    const size_t c = std::strlen(reading);
    const char beforeLemma[] = ",*,*,*,*,*,";
    const char beforeReading[] = ",*,*,*,";
    // Allocator::alloc reserves an extra byte for the terminator.
    char *result = arena->alloc(a + b + c + sizeof(beforeLemma) + sizeof(beforeReading) - 2);
    char *out = result;
    std::memcpy(out, prefix, a);
    out += a;
    std::memcpy(out, beforeLemma, sizeof(beforeLemma) - 1);
    out += sizeof(beforeLemma) - 1;
    std::memcpy(out, lemma, b);
    out += b;
    std::memcpy(out, beforeReading, sizeof(beforeReading) - 1);
    std::memcpy(out + sizeof(beforeReading) - 1, reading, c + 1);
    return result;
  }
'@
Replace-Once 'dictionary.h' '  Darts::DoubleArray  da_;' @'
  Darts::DoubleArray  da_;
  SystemTrie compactTrie_;
'@
Replace-Once 'dictionary.cpp' '  da_.set_array(reinterpret_cast<void *>(const_cast<char*>(ptr)));' @'
  CHECK_FALSE(dummy == (dmmap_->verified_compact() ? 0x3254414du : 0u)) << "invalid dictionary encoding";
  compactTrie_.reset(0, 0);
  if (dummy) {
    CHECK_FALSE(type_ == 0 && dsize % 4 == 0 && tsize == lexsize_ * 8)
        << "invalid compact system dictionary";
    compactTrie_.reset(ptr, dsize / 4);
  } else {
    da_.set_array(reinterpret_cast<void *>(const_cast<char*>(ptr)));
  }
'@
Replace-Once 'dictionary.cpp' '  dmmap_->close();' @'
  compactTrie_.reset(0, 0);
  dmmap_->close();
'@
Replace-Once 'tokenizer.cpp' @'
      const Token *token = (*it)->token(daresults[i]);
      for (size_t j = 0; j < size; ++j) {
        N *new_node = allocator->newNode();
        read_node_info(**it, *(token + j), &new_node);
'@ @'
      for (size_t j = 0; j < size; ++j) {
        const Token token = (*it)->token_at(daresults[i], j);
        N *new_node = allocator->newNode();
        read_node_info(**it, token, &new_node);
        if ((*it)->packed_feature()) {
          new_node->feature = (*it)->expanded_feature(token, allocator);
        }
'@
