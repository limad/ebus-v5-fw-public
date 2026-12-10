// SPDX-License-Identifier: GPL-3.0-or-later
#include "observe/ipallow.hpp"

#include <cstdio>
#include <cstring>

namespace observe {

bool parseIpv4(const char* s, size_t len, uint32_t& out) {
  uint32_t v = 0;
  size_t i = 0;
  for (int part = 0; part < 4; ++part) {
    if (i >= len || s[i] < '0' || s[i] > '9') return false;
    const size_t start = i;
    uint32_t x = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
      x = x * 10 + static_cast<uint32_t>(s[i] - '0');
      if (x > 255 || i - start >= 3) return false;
      ++i;
    }
    if (i - start > 1 && s[start] == '0') return false;  // 010 : ambigu
    v = v << 8 | x;
    if (part < 3) {
      if (i >= len || s[i] != '.') return false;
      ++i;
    }
  }
  if (i != len) return false;
  out = v;
  return true;
}

static bool isBlank(char c) { return c == ' ' || c == '\t'; }

bool IpAllow::parse(const char* text) {
  if (text == nullptr) return false;
  IpNet tmp[kIpAllowMax];
  size_t n = 0;
  const char* p = text;
  while (*p) {
    while (isBlank(*p) || *p == ',' || *p == ';') ++p;
    if (!*p) break;
    const char* b = p;
    while (*p && !isBlank(*p) && *p != ',' && *p != ';') ++p;
    const char* e = p;
    const char* slash = static_cast<const char*>(std::memchr(b, '/', static_cast<size_t>(e - b)));
    uint32_t prefix = 32;
    const char* ip_end = e;
    if (slash != nullptr) {
      ip_end = slash;
      const char* q = slash + 1;
      if (q == e || e - q > 2) return false;
      prefix = 0;
      for (; q < e; ++q) {
        if (*q < '0' || *q > '9') return false;
        prefix = prefix * 10 + static_cast<uint32_t>(*q - '0');
      }
      if (prefix > 32) return false;
    }
    uint32_t ip;
    if (!parseIpv4(b, static_cast<size_t>(ip_end - b), ip)) return false;
    if (n == kIpAllowMax) return false;
    const uint32_t mask = prefix == 0 ? 0 : ~uint32_t{0} << (32 - prefix);
    tmp[n++] = {ip & mask, mask};
  }
  std::memcpy(net_, tmp, sizeof tmp);
  n_ = n;
  return true;
}

bool IpAllow::allows(uint32_t ip) const {
  if (n_ == 0) return true;
  for (size_t i = 0; i < n_; ++i)
    if ((ip & net_[i].mask) == net_[i].addr) return true;
  return false;
}

void IpAllow::format(char* out, size_t cap) const {
  if (out == nullptr || cap == 0) return;
  size_t len = 0;
  out[0] = '\0';
  for (size_t i = 0; i < n_; ++i) {
    int prefix = 0;
    for (uint32_t m = net_[i].mask; m & 0x80000000u; m <<= 1) ++prefix;
    const uint32_t a = net_[i].addr;
    const unsigned b0 = static_cast<unsigned>(a >> 24), b1 = static_cast<unsigned>(a >> 16 & 255),
                   b2 = static_cast<unsigned>(a >> 8 & 255), b3 = static_cast<unsigned>(a & 255);
    char one[24];
    int k = prefix == 32 ? std::snprintf(one, sizeof one, "%u.%u.%u.%u", b0, b1, b2, b3)
                         : std::snprintf(one, sizeof one, "%u.%u.%u.%u/%d", b0, b1, b2, b3, prefix);
    if (k < 0) return;
    const size_t need = static_cast<size_t>(k) + (i ? 1 : 0);
    if (len + need + 1 > cap) return;
    if (i) out[len++] = ',';
    std::memcpy(out + len, one, static_cast<size_t>(k));
    len += static_cast<size_t>(k);
    out[len] = '\0';
  }
}

}  // namespace observe
