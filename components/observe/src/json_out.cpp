// SPDX-License-Identifier: GPL-3.0-or-later
#include "observe/json_out.hpp"

namespace observe {

void JsonOut::put(char c) {
  if (!ok_) return;
  if (len_ == cap_ && !flush()) return;
  buf_[len_++] = c;
}

bool JsonOut::flush() {
  if (ok_ && len_ > 0) {
    ok_ = sink_(ctx_, buf_, len_);
    len_ = 0;
  }
  return ok_;
}

JsonOut& JsonOut::raw(const char* s) {
  while (*s) put(*s++);
  return *this;
}

JsonOut& JsonOut::raw(const char* s, size_t n) {
  for (size_t i = 0; i < n; ++i) put(s[i]);
  return *this;
}

JsonOut& JsonOut::boolean(bool v) {
  raw(v ? "true" : "false");
  need_comma_ = true;
  return *this;
}

JsonOut& JsonOut::null() {
  raw("null");
  need_comma_ = true;
  return *this;
}

JsonOut& JsonOut::value(const char* s, size_t n) {
  raw(s, n);
  need_comma_ = true;
  return *this;
}

JsonOut& JsonOut::str(const char* s) {
  static const char kHex[] = "0123456789abcdef";
  put('"');
  for (; *s; ++s) {
    const auto c = static_cast<unsigned char>(*s);
    if (c == '"' || c == '\\') {
      put('\\');
      put(static_cast<char>(c));
    } else if (c < 0x20) {
      raw("\\u00");
      put(kHex[c >> 4]);
      put(kHex[c & 0xf]);
    } else {
      put(static_cast<char>(c));
    }
  }
  put('"');
  need_comma_ = true;
  return *this;
}

JsonOut& JsonOut::key(const char* k) {
  if (need_comma_) put(',');
  need_comma_ = false;
  str(k);
  put(':');
  need_comma_ = false;
  return *this;
}

JsonOut& JsonOut::num(uint64_t v) {
  char tmp[20];
  size_t n = 0;
  do {
    tmp[n++] = static_cast<char>('0' + v % 10);
    v /= 10;
  } while (v != 0);
  while (n > 0) put(tmp[--n]);
  need_comma_ = true;
  return *this;
}

JsonOut& JsonOut::num(int64_t v) {
  if (v < 0) {
    put('-');
    return num(static_cast<uint64_t>(-(v + 1)) + 1);
  }
  return num(static_cast<uint64_t>(v));
}

JsonOut& JsonOut::hex(const uint8_t* data, size_t n) {
  static const char kHex[] = "0123456789abcdef";
  put('"');
  for (size_t i = 0; i < n; ++i) {
    put(kHex[data[i] >> 4]);
    put(kHex[data[i] & 0xf]);
  }
  put('"');
  need_comma_ = true;
  return *this;
}

JsonOut& JsonOut::open(char c) {
  if (need_comma_) put(',');
  put(c);
  need_comma_ = false;
  return *this;
}

JsonOut& JsonOut::close(char c) {
  put(c);
  need_comma_ = true;
  return *this;
}

JsonOut& JsonOut::item() {
  if (need_comma_) put(',');
  need_comma_ = false;
  return *this;
}

}  // namespace observe
