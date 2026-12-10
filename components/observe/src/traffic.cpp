// SPDX-License-Identifier: GPL-3.0-or-later
#include "observe/traffic.hpp"

#include <cstring>

namespace observe {

static bool nibbleOk(uint8_t n) {
  return n == 0x0 || n == 0x1 || n == 0x3 || n == 0x7 || n == 0xf;
}

bool isMasterAddr(uint8_t a) {
  return nibbleOk(static_cast<uint8_t>(a >> 4)) && nibbleOk(a & 0x0f);
}

size_t trafficBucket(uint32_t ms) {
  for (size_t i = 0; i < kTrafficBuckets - 1; ++i)
    if (ms <= kTrafficBucketS[i] * 1000u) return i;
  return kTrafficBuckets - 1;
}

void TrafficStats::beginBoot() {
  ++boot_;
  if (boot_ == 0) boot_ = 1;  // 0 : jamais vu dans ce demarrage
  ++h_.boots;
}

static void keyOf(const uint8_t* m, size_t len, uint8_t key[5]) {
  std::memcpy(key, m, 4);
  key[4] = kNoOp;
  if (m[2] == 0xb5 && (m[3] == 0x09 || m[3] == 0x24) && len > 5 && m[4] > 0)
    key[4] = m[5];
}

static void insertGap(TrafficGap* g, uint32_t ms, uint32_t end_s) {
  size_t i = kTrafficGaps;
  while (i > 0 && g[i - 1].ms < ms) --i;
  if (i == kTrafficGaps) return;
  for (size_t j = kTrafficGaps - 1; j > i; --j) g[j] = g[j - 1];
  g[i] = {ms, end_s};
}

bool TrafficStats::record(const uint8_t* m, size_t len, bool error,
                          uint64_t now_ms, uint32_t epoch_s) {
  if (m == nullptr || len < 4 || !isMasterAddr(m[0])) return false;
  uint8_t key[5];
  keyOf(m, len, key);
  TrafficEntry* e = nullptr;
  for (size_t i = 0; i < h_.count; ++i) {
    TrafficEntry& x = e_[i];
    if (x.qq == key[0] && x.zz == key[1] && x.pb == key[2] && x.sb == key[3] &&
        x.op == key[4]) {
      e = &x;
      break;
    }
  }
  if (e == nullptr) {
    if (h_.count == kTrafficCap) {
      ++h_.overflow;
      std::memcpy(h_.overflow_key, key, 5);
      return false;
    }
    e = &e_[h_.count++];
    *e = {};
    e->qq = key[0];
    e->zz = key[1];
    e->pb = key[2];
    e->sb = key[3];
    e->op = key[4];
    e->first_s = epoch_s;
  }
  if (e->first_s == 0) e->first_s = epoch_s;
  if (e->boot == boot_ && boot_ != 0 && now_ms >= e->last_ms) {
    const uint64_t d = now_ms - e->last_ms;
    const uint32_t dt = d > 0xffffffffu ? 0xffffffffu : static_cast<uint32_t>(d);
    if (e->n_dt == 0 || dt < e->min_dt_ms) e->min_dt_ms = dt;
    if (dt > e->max_dt_ms) e->max_dt_ms = dt;
    e->sum_dt_ms += dt;
    ++e->n_dt;
    ++e->hist[trafficBucket(dt)];
    insertGap(e->gaps, dt, epoch_s);
  }
  e->boot = boot_;
  e->last_ms = now_ms;
  if (epoch_s != 0) e->last_s = epoch_s;
  if (error)
    ++e->errs;
  else
    ++e->count;
  return true;
}

void TrafficStats::addObserved(uint32_t s, uint32_t epoch_s) {
  h_.observed_s += s;
  if (h_.since_s == 0 && epoch_s != 0) h_.since_s = epoch_s;
}

void TrafficStats::clear(uint32_t epoch_s) {
  const TrafficHeader fresh = {kMagic, kVersion, sizeof(TrafficEntry), epoch_s, 0, 0, 0, {}, 0, {}};
  h_ = fresh;
  h_.boots = 1;  // le demarrage en cours
}

size_t TrafficStats::serialize(uint8_t* buf, size_t cap) const {
  const size_t n = sizeof h_ + h_.count * sizeof(TrafficEntry);
  if (buf == nullptr || cap < n) return 0;
  std::memcpy(buf, &h_, sizeof h_);
  std::memcpy(buf + sizeof h_, e_, h_.count * sizeof(TrafficEntry));
  return n;
}

bool TrafficStats::restore(const uint8_t* buf, size_t len) {
  TrafficHeader h;
  if (buf == nullptr || len < sizeof h) return false;
  std::memcpy(&h, buf, sizeof h);
  if (h.magic != kMagic || h.version != kVersion ||
      h.entry_size != sizeof(TrafficEntry) || h.count > kTrafficCap ||
      len != sizeof h + h.count * sizeof(TrafficEntry))
    return false;
  h_ = h;
  std::memcpy(e_, buf + sizeof h, h.count * sizeof(TrafficEntry));
  // Les horloges monotones du demarrage precedent ne valent plus rien.
  for (size_t i = 0; i < h_.count; ++i) e_[i].boot = 0;
  boot_ = 0;
  return true;
}

}  // namespace observe
