// SPDX-License-Identifier: GPL-3.0-or-later
// Resolution des definitions (DataTypeList, SingleDataField::create et
// NumberDataType::derive d'ebusd) et utilitaires communs.
#include <cstring>

#include "internal.hpp"

namespace codec {

const char* result_text(Result r) {
  switch (r) {
    case Result::Ok: return "done";
    case Result::Empty: return "empty";
    case Result::NotFound: return "ERR: element not found";
    case Result::Eof: return "ERR: end of input reached";
    case Result::InvalidArg: return "ERR: invalid argument";
    case Result::InvalidNum: return "ERR: invalid numeric argument";
    case Result::InvalidPos: return "ERR: invalid position";
    case Result::OutOfRange: return "ERR: argument value out of valid range";
  }
  return "ERR: invalid argument";
}

namespace detail {

namespace {

constexpr int32_t kMaxDivisor = 1000000000;  // MAX_DIVISOR
constexpr uint8_t kMaxFieldLen = 24;          // MAX_POS des definitions

struct NumBase {
  uint8_t bits;
  uint16_t flags;
  uint32_t repl, min, max;
  int32_t divisor;
};

// Table de DataTypeList::DataTypeList(), dans l'ordre de l'enum Type.
constexpr NumBase kNum[] = {
    {8, 0, 0xff, 0, 0xfe, 1},                                // UCH
    {8, 0, 0xff, 0x00, 0xc8, 2},                             // D1C
    {16, kSig, 0x8000, 0x8001, 0x7fff, 256},                 // D2B
    {16, kSig, 0x8000, 0x8001, 0x7fff, 16},                  // D2C
    {16, kSig, 0x8000, 0x8001, 0x7fff, 1000},                // FLT
    {32, kSig | kExp, 0x7fc00000, 0xfeffffff, 0x7effffff, 1},  // EXP
    {16, kSig, 0x8000, 0x8001, 0x7fff, 1},                   // SIN
    {16, 0, 0xffff, 0, 0xfffe, 1},                           // UIN
    {16, kRev, 0xffff, 0, 0xfffe, 1},                        // UIR
    {32, 0, 0xffffffff, 0, 0xfffffffe, 1},                   // ULG
};

uint8_t calc_precision(int32_t divisor) {
  uint8_t p = 0;
  if (divisor > 1) {
    for (uint32_t e = 1; e < static_cast<uint32_t>(kMaxDivisor); e *= 10, p++) {
      if (e >= static_cast<uint32_t>(divisor)) break;
    }
  }
  return p;
}

// NumberDataType::derive(divisor, ...) : combine le diviseur du champ avec
// celui du type de base.
Result derive_divisor(int32_t base, int32_t field, int32_t* out) {
  int64_t d = field == 0 ? 1 : field;
  if (base != 1) {
    if (d == 1) {
      d = base;
    } else if (d < 0) {
      if (base > 1) return Result::InvalidArg;
      d *= -base;
    } else if (base < 0) {
      if (d > 1) return Result::InvalidArg;
      d *= -base;
    } else {
      d *= base;
    }
  }
  if (d < -kMaxDivisor || d > kMaxDivisor) return Result::OutOfRange;
  *out = static_cast<int32_t>(d);
  return Result::Ok;
}

bool is_bits(Type t) { return t >= Type::BI0 && t <= Type::BI7; }
bool is_number(Type t) { return t <= Type::ULG; }

}  // namespace

Result resolve(const Field& f, Spec* s) {
  *s = Spec{};
  if (f.divisor < -kMaxDivisor || f.divisor > kMaxDivisor) {
    return Result::OutOfRange;
  }
  if (f.value_count > 0 && f.values == nullptr) return Result::InvalidArg;
  if (is_number(f.type)) {
    const NumBase& b = kNum[static_cast<uint8_t>(f.type)];
    if (f.length != 0) return Result::NotFound;  // ex. « UCH:1 »
    s->family = Family::Number;
    s->flags = b.flags;
    s->bits = b.bits;
    s->bytes = static_cast<uint8_t>(b.bits / 8);
    s->repl = b.repl;
    s->min = b.min;
    s->max = b.max;
    Result r = derive_divisor(b.divisor, f.divisor, &s->divisor);
    if (r != Result::Ok) return r;
    s->precision = calc_precision(s->divisor);
  } else if (is_bits(f.type)) {
    const uint8_t first =
        static_cast<uint8_t>(static_cast<uint8_t>(f.type) -
                             static_cast<uint8_t>(Type::BI0));
    // BI0 et BI1 : 7 bits au plus ; BIx : 8 - x ; BI7 n'est pas ajustable.
    const uint8_t base_bits =
        first == 0 ? 7 : static_cast<uint8_t>(8 - first);
    uint8_t bits = 1;
    if (first == 7) {
      if (f.length != 0) return Result::NotFound;  // « BI7:1 » inconnu
    } else if (f.length != 0) {
      if (f.length > base_bits) return Result::OutOfRange;
      bits = f.length;
    }
    if (bits != base_bits && bits + first > 8) return Result::OutOfRange;
    s->family = Family::Number;
    s->flags = kReq;
    s->bits = bits;
    s->bytes = 1;
    s->first_bit = first;
    s->repl = 0;
    s->min = 0;
    s->max = (1u << bits) - 1;
    Result r = derive_divisor(1, f.divisor, &s->divisor);
    if (r != Result::Ok) return r;
    s->precision = 0;  // constructeur « bits » d'ebusd : m_precision(0)
  } else {
    switch (f.type) {
      case Type::BDA:
      case Type::BDA3:
      case Type::HDA:
      case Type::HDA3: {
        const bool four = f.type == Type::BDA || f.type == Type::HDA;
        s->family = Family::Date;
        s->bytes = four ? 4 : 3;
        s->bits = static_cast<uint8_t>(s->bytes * 8);
        s->flags = (f.type == Type::BDA || f.type == Type::BDA3) ? kBcd : 0;
        s->repl = 0xff;
        if (f.length != 0 && f.length != s->bytes) return Result::NotFound;
        break;
      }
      case Type::BTI:
      case Type::VTI:
        s->family = Family::Time;
        s->bytes = 3;
        s->bits = 24;
        s->flags = f.type == Type::BTI ? (kBcd | kRev) : kRev;
        s->repl = f.type == Type::BTI ? 0xff : 0x63;
        if (f.length != 0) return Result::NotFound;
        break;
      case Type::HEX:
      case Type::IGN:
        s->family = f.type == Type::HEX ? Family::Hex : Family::Ign;
        s->flags = f.type == Type::IGN ? kIgn : 0;
        if (f.length > kMaxFieldLen) return Result::OutOfRange;
        s->bytes = f.length == 0 ? 1 : f.length;
        s->bits = 248;  // MAX_LEN*8
        s->repl = 0;
        break;
      default:
        return Result::NotFound;
    }
    if (f.divisor != 0 || f.value_count != 0) return Result::InvalidArg;
    return Result::Ok;
  }
  for (uint8_t i = 0; i < f.value_count; i++) {
    bool neg;
    Result r = num_check_range(*s, f.values[i].value, &neg);
    if (r != Result::Ok) return r;
  }
  return Result::Ok;
}

bool Out::put(size_t pos, uint8_t v, bool orBits) {
  if (pos >= cap) return false;
  while (size <= pos) buf[size++] = 0;
  if (orBits) {
    buf[pos] = static_cast<uint8_t>(buf[pos] | v);
  } else {
    buf[pos] = v;
  }
  return true;
}

int Reader::peek() {
  if (p >= end) {
    eof = true;
    return -1;
  }
  return static_cast<unsigned char>(*p);
}

int Reader::get() {
  if (p >= end) {
    eof = true;
    return -1;
  }
  return static_cast<unsigned char>(*p++);
}

bool Reader::getline(char delim, char* tok, size_t cap) {
  size_t n = 0;
  if (eof || p >= end) {
    eof = true;
    if (cap) tok[0] = 0;
    return false;
  }
  bool cut = false;
  while (p < end && *p != delim) {
    if (n + 1 < cap) {
      tok[n++] = *p;
    } else {
      cut = true;
    }
    p++;
  }
  if (p < end) {
    p++;  // separateur consomme
  } else {
    eof = true;
  }
  if (cap) tok[n] = 0;
  if (cut && cap >= 2) {
    tok[0] = '?';  // jeton trop long : rendu invalide plutot que tronque
    tok[1] = 0;
  }
  return true;
}

namespace {

int digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'z') return c - 'a' + 10;
  if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
  return 99;
}

bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' ||
         c == '\r';
}

}  // namespace

Parsed parse_ulong(const char* s, int base) {
  Parsed r{0, false, false, 0};
  const char* p = s;
  while (is_space(*p)) p++;
  if (*p == '+' || *p == '-') {
    r.neg = *p == '-';
    p++;
  }
  if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') &&
      digit(p[2]) < 16) {
    p += 2;
    base = 16;
  } else if (base == 0) {
    base = p[0] == '0' ? 8 : 10;
  }
  const char* start = p;
  for (; digit(*p) < base; p++) {
    const uint64_t d = static_cast<uint64_t>(digit(*p));
    const uint64_t b = static_cast<uint64_t>(base);
    if (r.mag > (UINT64_MAX - d) / b) {
      r.overflow = true;
    } else {
      r.mag = r.mag * b + d;
    }
  }
  if (p == start) {
    // « 0x » sans chiffre hexa : strtoul lit le 0 seul
    r.used = 0;
    return r;
  }
  r.used = static_cast<size_t>(p - s);
  return r;
}

Result parse_int(const char* s, int base, uint32_t min, uint32_t max,
                 uint32_t* v) {
  Parsed p = parse_ulong(s, base);
  if (p.used == 0 || s[p.used] != 0) return Result::InvalidNum;
  // strtoul : depassement = ULONG_MAX, negatif = complement a 2^64
  uint64_t u = p.overflow ? UINT64_MAX : (p.neg ? (0 - p.mag) : p.mag);
  if (u < min || u > max) return Result::OutOfRange;
  *v = static_cast<uint32_t>(u);
  return Result::Ok;
}

void Text::add(const char* s) {
  while (*s) addc(*s++);
}

void Text::addc(char c) {
  if (len + 1 < cap) {
    buf[len++] = c;
    buf[len] = 0;
  }
}

}  // namespace detail
}  // namespace codec
