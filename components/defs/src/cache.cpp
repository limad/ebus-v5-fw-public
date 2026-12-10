// SPDX-License-Identifier: GPL-3.0-or-later
#include "defs/cache.hpp"

#include <cstring>

namespace defs {

void Cache::update(uint16_t msg, size_t id_extra, const uint8_t* master,
                   size_t mlen, const uint8_t* slave, size_t slen,
                   uint64_t now_ms) {
  if (master == nullptr || mlen < 5) return;
  const size_t nn = master[4];
  if (5 + nn > mlen || id_extra > nn) return;
  CacheEntry* e = nullptr;
  for (size_t i = 0; i < used_; ++i)
    if (e_[i].msg == msg) {
      e = &e_[i];
      break;
    }
  if (e == nullptr) {
    if (used_ == kSlots) {
      ++overflow_;
      return;
    }
    e = &e_[used_++];
    *e = CacheEntry{};
    e->msg = msg;
    e->used = true;
  }
  const size_t md = nn - id_extra;
  const uint8_t mlen2 = static_cast<uint8_t>(md < sizeof e->m ? md : sizeof e->m);
  size_t sd = 0;
  if (slave != nullptr && slen >= 1) {
    sd = slave[0];
    if (1 + sd > slen) sd = slen - 1;
  }
  const uint8_t slen2 = static_cast<uint8_t>(sd < sizeof e->s ? sd : sizeof e->s);
  const bool changed = e->count == 0 || mlen2 != e->mlen || slen2 != e->slen ||
                       std::memcmp(e->m, master + 5 + id_extra, mlen2) != 0 ||
                       (slen2 && std::memcmp(e->s, slave + 1, slen2) != 0);
  e->mlen = mlen2;
  std::memcpy(e->m, master + 5 + id_extra, e->mlen);
  e->slen = slen2;
  if (e->slen) std::memcpy(e->s, slave + 1, e->slen);
  if (changed) e->seq = ++seq_;
  e->qq = master[0];
  e->last_ms = now_ms;
  ++e->count;
}

bool Cache::get(uint16_t msg, CacheEntry& out) const {
  for (size_t i = 0; i < used_; ++i)
    if (e_[i].msg == msg) {
      out = e_[i];
      return true;
    }
  return false;
}

void Cache::clear() {
  used_ = 0;
  overflow_ = 0;
  ++seq_;  // les envois en cours repartent de zero
}

}  // namespace defs
