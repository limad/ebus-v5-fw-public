// SPDX-License-Identifier: GPL-3.0-or-later
#include "observe/log_ring.hpp"

#include <cstring>

namespace observe {
namespace {

void copyText(char* dst, size_t cap, const char* src, size_t n) {
  if (n > cap - 1) n = cap - 1;
  size_t k = 0;
  for (size_t i = 0; i < n && src[i] != '\0'; ++i) {
    const char c = src[i];
    if (c == '\r' || c == '\n') continue;
    dst[k++] = (static_cast<unsigned char>(c) < 0x20) ? ' ' : c;
  }
  std::memset(dst + k, 0, cap - k);
}

bool levelOk(char c) {
  return c == 'E' || c == 'W' || c == 'I' || c == 'D' || c == 'V';
}

}  // namespace

uint32_t LogRing::push(uint64_t ms, char level, const char* tag, size_t tag_len,
                       const char* msg, size_t msg_len, uint8_t flags) {
  LogEntry& e = e_[next_ % kCap];
  e.ms = ms;
  e.index = next_;
  e.level = levelOk(level) ? level : 'I';
  e.flags = flags;
  copyText(e.tag, sizeof e.tag, tag ? tag : "", tag ? tag_len : 0);
  copyText(e.msg, sizeof e.msg, msg ? msg : "", msg ? msg_len : 0);
  e.check = logChecksum(e);
  return next_++;
}

uint32_t LogRing::push(const LogEntry& in) {
  return push(in.ms, in.level, in.tag, strnlen(in.tag, sizeof in.tag), in.msg,
              strnlen(in.msg, sizeof in.msg), in.flags);
}

bool LogRing::get(uint32_t i, LogEntry& out) const {
  if (i < first() || i >= next_) return false;
  out = e_[i % kCap];
  return true;
}

const LogEntry& LogRing::last() const {
  return e_[(next_ + kCap - 1) % kCap];
}

uint32_t logChecksum(const LogEntry& e) {
  // FNV-1a sur tous les champs sauf check.
  uint32_t h = 2166136261u;
  auto mix = [&h](const void* p, size_t n) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u;
  };
  mix(&e.ms, sizeof e.ms);
  mix(&e.index, sizeof e.index);
  mix(&e.level, 1);
  mix(&e.flags, 1);
  mix(e.tag, sizeof e.tag);
  mix(e.msg, sizeof e.msg);
  return h;
}

void LogPersist::reset() {
  std::memset(this, 0, sizeof *this);
  magic = kMagic;
}

void LogPersist::record(const LogEntry& in) {
  if (magic != kMagic) reset();
  e[next % kCap] = in;
  ++next;
}

size_t LogPersist::restoreInto(LogRing& ring) const {
  if (magic != kMagic) return 0;
  // Ordre d'ecriture : de next - kCap a next - 1 (next peut etre quelconque).
  size_t n = 0;
  const uint32_t start = next >= kCap ? next - static_cast<uint32_t>(kCap) : 0;
  for (uint32_t k = start; k != next && n < kCap; ++k) {
    const LogEntry& s = e[k % kCap];
    if (s.check != logChecksum(s) || !levelOk(s.level)) continue;
    if (memchr(s.tag, 0, sizeof s.tag) == nullptr) continue;
    if (memchr(s.msg, 0, sizeof s.msg) == nullptr) continue;
    LogEntry c = s;
    c.flags = static_cast<uint8_t>(c.flags | kPrevBoot);
    ring.push(c);
    ++n;
  }
  return n;
}

bool parseEspLine(const char* line, ParsedLine& out) {
  out = ParsedLine{};
  if (line == nullptr) return false;
  const size_t len = strlen(line);
  out.msg = line;
  out.msg_len = len;
  // « X (digits) tag: msg »
  if (len < 6 || !levelOk(line[0]) || line[1] != ' ' || line[2] != '(')
    return false;
  size_t i = 3;
  while (i < len && line[i] >= '0' && line[i] <= '9') ++i;
  if (i == 3 || i + 1 >= len || line[i] != ')' || line[i + 1] != ' ')
    return false;
  const size_t tag = i + 2;
  const char* colon = static_cast<const char*>(
      std::memchr(line + tag, ':', len - tag));
  if (colon == nullptr) return false;
  out.level = line[0];
  out.tag = line + tag;
  out.tag_len = static_cast<size_t>(colon - out.tag);
  size_t m = static_cast<size_t>(colon - line) + 1;
  if (m < len && line[m] == ' ') ++m;
  out.msg = line + m;
  out.msg_len = len - m;
  while (out.msg_len &&
         (out.msg[out.msg_len - 1] == '\n' || out.msg[out.msg_len - 1] == '\r'))
    --out.msg_len;
  return true;
}

}  // namespace observe
