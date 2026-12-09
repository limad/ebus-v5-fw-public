// SPDX-License-Identifier: GPL-3.0-or-later
#include "observe/seen.hpp"

#include <cstring>

namespace observe {

size_t keyLength(const uint8_t* master, size_t len) {
  if (len < 5) return 0;  // QQ ZZ PB SB NN
  const size_t nn = master[4];
  const size_t data = len - 5 < nn ? len - 5 : nn;
  const size_t max_id = master[1] == 0xfe ? 1 : 4;
  return 4 + (data < max_id ? data : max_id);
}

bool SeenTable::record(const uint8_t* master, size_t mlen,
                       const uint8_t* slave, size_t slen, uint64_t now_ms) {
  const size_t klen = keyLength(master, mlen);
  if (klen == 0) return false;
  // QQ ZZ PB SB puis les octets de donnees (NN saute).
  uint8_t key[kKeyMax];
  std::memcpy(key, master, 4);
  std::memcpy(key + 4, master + 5, klen - 4);

  SeenEntry* e = nullptr;
  for (size_t i = 0; i < size_; ++i) {
    if (entries_[i].key_len == klen &&
        std::memcmp(entries_[i].key, key, klen) == 0) {
      e = &entries_[i];
      break;
    }
  }
  ++total_;
  if (e == nullptr) {
    if (size_ == kSeenCapacity) {
      ++overflow_;
      return false;
    }
    e = &entries_[size_++];
    std::memcpy(e->key, key, klen);
    e->key_len = static_cast<uint8_t>(klen);
    e->count = 0;
    e->first_ms = now_ms;
  }
  ++e->count;
  e->last_ms = now_ms;
  e->master_len = static_cast<uint8_t>(mlen < kMasterMax ? mlen : kMasterMax);
  std::memcpy(e->master, master, e->master_len);
  e->slave_len = static_cast<uint8_t>(slen < kSlaveMax ? slen : kSlaveMax);
  if (e->slave_len > 0) std::memcpy(e->slave, slave, e->slave_len);
  return true;
}

void SeenTable::clear() {
  size_ = 0;
  overflow_ = 0;
  total_ = 0;
}

}  // namespace observe
