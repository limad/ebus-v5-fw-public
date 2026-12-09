// SPDX-License-Identifier: GPL-3.0-or-later
// Dates (BDA, BDA:3, HDA, HDA:3) et heures (BTI, VTI) :
// DateTimeDataType::readSymbols/writeSymbols d'ebusd, cas date seule et
// heure seule sur 3 ou 4 octets.
#include <cstdio>
#include <cstring>

#include "internal.hpp"

namespace codec {
namespace detail {

namespace {

constexpr size_t kTok = 32;

bool bcd_valid(uint8_t b) { return (b & 0xf0) <= 0x90 && (b & 0x0f) <= 0x09; }

void finish(Value* out) {
  // entierement absente si seuls « - », « . » et « : » ont ete produits
  bool absent = true;
  for (const char* p = out->text; *p; p++) {
    if (*p != '-' && *p != '.' && *p != ':') absent = false;
  }
  out->kind = absent ? Kind::Absent : Kind::Text;
}

Result date_read(const Spec& s, const uint8_t* data, size_t off, Value* out) {
  Text t{out->text, sizeof out->text, 0};
  out->text[0] = 0;
  const size_t len = s.bytes;
  uint8_t last = 0;
  char buf[8];
  for (size_t i = 0; i < len; i++) {
    if (len == 4 && i == 2) continue;  // jour de semaine ignore
    uint8_t sym = data[off + i];
    if ((s.flags & kBcd) && sym != s.repl) {
      if (!bcd_valid(sym)) return Result::OutOfRange;
      sym = static_cast<uint8_t>((sym >> 4) * 10 + (sym & 0x0f));
    }
    if (sym == s.repl || sym == 0) {
      if (i + 1 != len) {
        t.add("-.");
        last = sym;
        continue;
      }
      if (last == s.repl || last == 0) {
        t.add("-");
        last = sym;
        continue;
      }
    }
    if (i + 1 == len) {
      std::snprintf(buf, sizeof buf, "%u", 2000u + sym);
      t.add(buf);
    } else if (sym < 1 || (i == 0 && sym > 31) || (i == 1 && sym > 12)) {
      return Result::OutOfRange;
    } else {
      std::snprintf(buf, sizeof buf, "%02u.", static_cast<unsigned>(sym));
      t.add(buf);
    }
    last = sym;
  }
  finish(out);
  return Result::Ok;
}

Result time_read(const Spec& s, const uint8_t* data, size_t off, Value* out) {
  Text t{out->text, sizeof out->text, 0};
  out->text[0] = 0;
  uint8_t hour = 0;
  char buf[8];
  for (size_t i = 0; i < s.bytes; i++) {
    const size_t idx = (s.flags & kRev) ? s.bytes - 1 - i : i;
    uint8_t sym = data[off + idx];
    if ((s.flags & kBcd) && sym != s.repl) {
      if (!bcd_valid(sym)) return Result::OutOfRange;
      sym = static_cast<uint8_t>((sym >> 4) * 10 + (sym & 0x0f));
    }
    if (sym == s.repl) {
      if (i > 0) t.addc(':');
      t.addc('-');
      continue;
    }
    if (i == 0) {
      if (sym > 24) return Result::OutOfRange;
      hour = sym;
    } else if (sym > 59 || (hour == 24 && sym > 0)) {
      return Result::OutOfRange;
    }
    if (i > 0) t.addc(':');
    std::snprintf(buf, sizeof buf, "%02u", static_cast<unsigned>(sym));
    t.add(buf);
  }
  finish(out);
  return Result::Ok;
}

// Ecrit un octet de date/heure (conversion BCD comme ebusd).
Result store(const Spec& s, uint32_t value, size_t pos, Out* out) {
  if ((s.flags & kBcd) && value != s.repl) {
    if (value > 99) return Result::OutOfRange;
    value = ((value / 10) << 4) | (value % 10);
  }
  if (value > 0xff) return Result::OutOfRange;
  if (!out->put(pos, static_cast<uint8_t>(value), false)) {
    return Result::InvalidPos;
  }
  return Result::Ok;
}

Result date_write(const Spec& s, const char* text, size_t off, Out* out) {
  Reader in{text, text + std::strlen(text), false};
  const size_t len = s.bytes;
  uint32_t last = 0, lastLast = 0, value = 0;
  char tok[kTok];
  for (size_t i = 0; i < len; i++) {
    if (len == 4 && i == 2) continue;  // jour de semaine calcule avec l'annee
    if (in.eof || !in.getline('.', tok, sizeof tok)) return Result::Eof;
    if (std::strcmp(tok, "-") == 0) {
      value = s.repl;
    } else {
      Result r = parse_int(tok, 10, 0, 2099, &value);
      if (r != Result::Ok) return r;
      if (i + 1 == len) {
        if (len == 4) {
          const int y =
              static_cast<int>(value < 100 ? value + 2000 : value) - 1900;
          const int l = last <= 2 ? 1 : 0;
          const int mjd =
              14956 + static_cast<int>(lastLast) +
              static_cast<int>((y - l) * 365.25) +
              static_cast<int>((static_cast<int>(last) + 1 + l * 12) * 30.6001);
          const int sinceSunday = (mjd + 3) % 7;  // dimanche = 0
          const uint8_t wd =
              static_cast<uint8_t>(sinceSunday == 0 ? 7 : sinceSunday);
          if (!out->put(off + i - 1, wd, false)) return Result::InvalidPos;
        }
        if (value >= 2000) value -= 2000;
        if (value > 99) return Result::OutOfRange;
      } else if (value < 1 || (i == 0 && value > 31) || (i == 1 && value > 12)) {
        return Result::OutOfRange;
      }
    }
    lastLast = last;
    last = value;
    Result r = store(s, value, off + i, out);
    if (r != Result::Ok) return r;
  }
  return Result::Ok;
}

Result time_write(const Spec& s, const char* text, size_t off, Out* out) {
  Reader in{text, text + std::strlen(text), false};
  uint32_t last = 0, value = 0;
  char tok[kTok];
  for (size_t i = 0; i < s.bytes; i++) {
    const size_t idx = (s.flags & kRev) ? s.bytes - 1 - i : i;
    if (in.eof || !in.getline(':', tok, sizeof tok)) return Result::Eof;
    if (std::strcmp(tok, "-") == 0) {
      value = s.repl;
    } else {
      Result r = parse_int(tok, 10, 0, 59, &value);
      if (r != Result::Ok) return r;
      if ((i == 0 && value > 24) || (i > 0 && last == 24 && value > 0)) {
        return Result::OutOfRange;
      }
    }
    last = value;
    Result r = store(s, value, off + idx, out);
    if (r != Result::Ok) return r;
  }
  return Result::Ok;
}

}  // namespace

Result dt_read(const Spec& s, const uint8_t* data, size_t off, Value* out) {
  out->named = false;
  out->raw = 0;
  out->number = 0;
  return s.family == Family::Date ? date_read(s, data, off, out)
                                  : time_read(s, data, off, out);
}

Result dt_write(const Spec& s, const char* text, size_t off, Out* out) {
  return s.family == Family::Date ? date_write(s, text, off, out)
                                  : time_write(s, text, off, out);
}

}  // namespace detail
}  // namespace codec
