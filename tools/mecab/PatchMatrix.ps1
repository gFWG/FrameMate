# Apply to the pristine upstream connector with the same helper as other patches.
Replace-Once 'connector.h' '#include "scoped_ptr.h"' @'
#include "scoped_ptr.h"
#include "MatrixCodec.h"
#include <atomic>
#include <memory>
'@
Replace-Once 'connector.h' '  size_t  rsize_;' @'
  size_t  rsize_;
  MyAsrMatrix::View compact_;
  // Direct-mapped 1 MiB cache. Key and signed cost are one atomic value:
  // collisions and concurrent queries can only evict a previous result.
  static const unsigned kCacheBits = 17;
  typedef std::atomic<uint64_t> CachedCost;
  std::unique_ptr<CachedCost[]> costs_;
  int lookup(unsigned short rc, unsigned short lc) const {
    const uint32_t pair = ((uint32_t(rc) << 16) | lc);
    CachedCost& slot = costs_[(pair * 2654435761u) >> (32 - kCacheBits)];
    const uint64_t cached = slot.load(std::memory_order_relaxed);
    if (static_cast<uint32_t>(cached >> 32) == pair + 1u)
      return static_cast<int16_t>(cached);
    const int value = compact_.at(rc, lc);
    slot.store((uint64_t(pair + 1u) << 32) | uint16_t(value), std::memory_order_relaxed);
    return value;
  }
'@
Replace-Once 'connector.h' @'
    size_t index = static_cast<size_t>(rcAttr) + lsize_ * static_cast<size_t>(lcAttr);
    return matrix_[index];
'@ @'
    return compact_.maps ? lookup(rcAttr, lcAttr)
                         : matrix_[static_cast<size_t>(rcAttr) + lsize_ * static_cast<size_t>(lcAttr)];
'@
Replace-Once 'connector.h' @'
    size_t index = static_cast<size_t>(lNode->rcAttr) + lsize_ * static_cast<size_t>(rNode->lcAttr);
    return matrix_[index] + rNode->wcost;
'@ @'
    return (compact_.maps ? lookup(lNode->rcAttr, rNode->lcAttr)
                          : matrix_[static_cast<size_t>(lNode->rcAttr) + lsize_ * static_cast<size_t>(rNode->lcAttr)]) + rNode->wcost;
'@
Replace-Once 'connector.cpp' '  matrix_ = cmmap_->begin();' @'
  matrix_ = cmmap_->begin();
  compact_ = MyAsrMatrix::View();
  if (cmmap_->verified_compact()) {
    CHECK_FALSE(compact_.open(reinterpret_cast<const unsigned char *>(matrix_),
                              cmmap_->file_size())) << "invalid compact matrix: " << filename;
    costs_.reset(new CachedCost[1u << kCacheBits]);
    for (size_t i = 0; i < (1u << kCacheBits); ++i)
      std::atomic_init(&costs_[i], uint64_t(0));
    lsize_ = compact_.left;
    rsize_ = compact_.right;
    return true;
  }
'@
