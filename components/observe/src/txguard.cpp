// SPDX-License-Identifier: GPL-3.0-or-later
#include "observe/txguard.hpp"

namespace observe {

const char* txCheckText(TxCheck c) {
  switch (c) {
    case TxCheck::ok: return "ok";
    case TxCheck::bad_hex: return "hex";
    case TxCheck::bad_length: return "length";
    case TxCheck::bad_target: return "target";
    case TxCheck::not_a_read: return "not_a_read";
  }
  return "?";
}

namespace {
int nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
}  // namespace

bool parseHexBytes(std::string_view text, uint8_t* out, size_t cap, size_t& n) {
  n = 0;
  int hi = -1;
  for (char c : text) {
    if (c == ' ' || c == '\t' || c == ':' || c == '-') {
      if (hi >= 0) return false;  // octet coupe par un separateur
      continue;
    }
    const int v = nibble(c);
    if (v < 0) return false;
    if (hi < 0) {
      hi = v;
    } else {
      if (n >= cap) return false;
      out[n++] = static_cast<uint8_t>(hi << 4 | v);
      hi = -1;
    }
  }
  return hi < 0 && n > 0;
}

TxCheck checkReadRequest(const uint8_t* m, size_t n) {
  if (n < 4) return TxCheck::bad_length;
  const size_t nn = m[3];
  if (nn > kTxMaxData || n != 4 + nn) return TxCheck::bad_length;
  if (m[0] != kTxAllowedTarget) return TxCheck::bad_target;
  const uint8_t pb = m[1], sb = m[2];
  const uint8_t* d = m + 4;
  if (pb == 0x07 && sb == 0x04) return nn == 0 ? TxCheck::ok : TxCheck::not_a_read;
  if (pb != 0xb5) return TxCheck::not_a_read;
  switch (sb) {
    case 0x09: return nn >= 1 && d[0] == 0x0d ? TxCheck::ok : TxCheck::not_a_read;
    case 0x11:
    case 0x04: return nn == 1 ? TxCheck::ok : TxCheck::not_a_read;
    case 0x16: return nn >= 1 && d[0] == 0x10 ? TxCheck::ok : TxCheck::not_a_read;
    default: return TxCheck::not_a_read;
  }
}

ProbeVerdict probeVerdict(const bool* samples, size_t n, uint32_t period_us) {
  if (n == 0 || period_us == 0) return ProbeVerdict::no_sample;
  uint64_t run = 0;
  for (size_t i = 0; i < n; ++i) {
    run = samples[i] ? run + period_us : 0;
    if (run > kProbeHeldLowUs) return ProbeVerdict::held_low;
  }
  return ProbeVerdict::idle_ok;
}

bool LowWatch::feed(bool dominant, uint64_t now_us) {
  if (!dominant) {
    low_ = false;
    return false;
  }
  if (!low_) {
    low_ = true;
    since_us_ = now_us;
    return false;
  }
  return now_us - since_us_ > limit_us_;
}

}  // namespace observe
