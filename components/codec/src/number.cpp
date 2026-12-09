// SPDX-License-Identifier: GPL-3.0-or-later
// Nombres et bits : NumberDataType d'ebusd (readRawValue, checkValueRange,
// readFromRawValue, parseInput, writeRawValue), calculs en float comme lui.
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "internal.hpp"

namespace codec {
namespace detail {

namespace {

float bits_to_float(uint32_t v) {
  float f;
  std::memcpy(&f, &v, sizeof f);
  return f;
}

uint32_t float_to_bits(float f) {
  uint32_t v;
  std::memcpy(&v, &f, sizeof v);
  return v;
}

void set_text(Value* out, const char* fmt, double d, int prec) {
  if (prec >= 0) {
    std::snprintf(out->text, sizeof out->text, fmt, prec, d);
  } else {
    std::snprintf(out->text, sizeof out->text, fmt, d);
  }
}

// strtod sur tout le texte (refus si reste, debordement ou vide).
bool parse_double(const char* text, double* d) {
  char* end = nullptr;
  errno = 0;
  *d = std::strtod(text, &end);
  return !(errno == ERANGE || end == nullptr || end == text || *end != 0);
}

}  // namespace

Result num_read_raw(const Spec& s, const uint8_t* data, size_t off,
                    uint32_t* v) {
  uint32_t r = 0;
  for (size_t i = 0; i < s.bytes; i++) {
    const size_t idx = (s.flags & kRev) ? s.bytes - 1 - i : i;
    r |= static_cast<uint32_t>(data[off + idx]) << (8 * i);
  }
  if (s.first_bit > 0) r >>= s.first_bit;
  if (s.bits < 8) r &= (1u << s.bits) - 1;
  *v = r;
  return Result::Ok;
}

Result num_check_range(const Spec& s, uint32_t v, bool* negative) {
  bool neg = false;
  if (s.flags & kSig) {
    const uint32_t negBit = 1u << (s.bits - 1);
    neg = (v & negBit) != 0;
    if (s.flags & kExp) {
      const float fval = bits_to_float(v);
      if (!std::isfinite(fval)) return Result::Empty;
      if (fval < bits_to_float(s.min)) return Result::OutOfRange;
      if (fval > bits_to_float(s.max)) return Result::OutOfRange;
    } else {
      if (s.min & negBit) {
        if (neg && v < s.min) return Result::OutOfRange;
      } else if (neg || v < s.min) {
        return Result::OutOfRange;
      }
      if (s.max & negBit) {
        if (!neg || v > s.max) return Result::OutOfRange;
      } else if (!neg && v > s.max) {
        return Result::OutOfRange;
      }
    }
  } else if (v < s.min || v > s.max) {
    return Result::OutOfRange;
  }
  *negative = neg;
  return Result::Ok;
}

Result num_format(const Spec& s, uint32_t v, Value* out) {
  out->raw = v;
  out->named = false;
  if (!(s.flags & kReq) && v == s.repl) {
    out->kind = Kind::Absent;
    std::snprintf(out->text, sizeof out->text, "-");
    return Result::Ok;
  }
  bool neg = false;
  Result r = num_check_range(s, v, &neg);
  if (r != Result::Ok) return r;
  out->kind = Kind::Number;
  const int32_t div = s.divisor;
  int32_t sv;
  if (s.bits == 32) {
    if (s.flags & kExp) {
      float val = bits_to_float(v);
      if (!std::isfinite(val)) {
        out->kind = Kind::Absent;
        std::snprintf(out->text, sizeof out->text, "-");
        return Result::Ok;
      }
      if (val != 0.0f) {
        if (div < 0) {
          val *= static_cast<float>(-div);
          if (!std::isfinite(val)) return Result::OutOfRange;
        } else if (div > 1) {
          val /= static_cast<float>(div);
        }
      }
      out->number = static_cast<double>(val);
      if (s.precision != 0) {
        set_text(out, "%.*f", out->number, s.precision + 6);
      } else if (val == 0.0f) {
        set_text(out, "%.1f", out->number, -1);
      } else {
        set_text(out, "%g", out->number, -1);
      }
      return Result::Ok;
    }
    if (!neg) {
      if (div < 0) {
        const float f = static_cast<float>(v) * static_cast<float>(-div);
        out->number = static_cast<double>(f);
        set_text(out, "%g", out->number, -1);
      } else if (div <= 1) {
        out->number = static_cast<double>(v);
        std::snprintf(out->text, sizeof out->text, "%u",
                      static_cast<unsigned>(v));
      } else {
        const float f = static_cast<float>(v) / static_cast<float>(div);
        out->number = static_cast<double>(f);
        set_text(out, "%.*f", out->number, s.precision);
      }
      return Result::Ok;
    }
    sv = static_cast<int32_t>(v);
  } else if (neg) {
    sv = static_cast<int32_t>(v) - (static_cast<int32_t>(1) << s.bits);
  } else {
    sv = static_cast<int32_t>(v);
  }
  if (div < 0) {
    const float f = static_cast<float>(sv) * static_cast<float>(-div);
    out->number = static_cast<double>(f);
    set_text(out, "%.*f", out->number, 0);
  } else if (div <= 1) {
    out->number = static_cast<double>(sv);
    std::snprintf(out->text, sizeof out->text, "%d", static_cast<int>(sv));
  } else {
    const float f = static_cast<float>(sv) / static_cast<float>(div);
    out->number = static_cast<double>(f);
    set_text(out, "%.*f", out->number, s.precision);
  }
  return Result::Ok;
}

Result num_parse(const Spec& s, const char* text, uint32_t* out) {
  uint32_t v;
  const int32_t div = s.divisor;
  if (!(s.flags & kReq) && std::strcmp(text, "-") == 0) {
    *out = s.repl;  // remplacement, sans controle de plage
    return Result::Ok;
  }
  if (text[0] == 0) return Result::Eof;
  if (s.flags & kExp) {
    double d;
    if (!parse_double(text, &d)) return Result::InvalidNum;
    if (div < 0) {
      d /= -div;
    } else if (div > 1) {
      d *= div;
    }
    v = float_to_bits(static_cast<float>(d));
    if (v == 0xffffffffu) return Result::InvalidNum;
  } else if (div == 1) {
    const Parsed p = parse_ulong(text, 0);
    if (s.flags & kSig) {
      // strtol d'un long 64 bits
      const uint64_t lim = p.neg ? (UINT64_C(1) << 63) : (UINT64_C(1) << 63) - 1;
      if (p.overflow || p.mag > lim) return Result::OutOfRange;
      const int64_t sv = p.neg ? -static_cast<int64_t>(p.mag - 1) - 1
                               : static_cast<int64_t>(p.mag);
      if (s.bits != 32) {
        const int64_t half = INT64_C(1) << (s.bits - 1);
        if (sv < 0 ? sv < -half : sv >= half) return Result::OutOfRange;
        v = static_cast<uint32_t>(sv < 0 ? sv + (INT64_C(1) << s.bits) : sv);
      } else {
        v = static_cast<uint32_t>(sv);
      }
    } else {
      // strtoul d'un long 64 bits, tronque en unsigned int comme ebusd
      const uint64_t u = p.overflow ? UINT64_MAX : (p.neg ? 0 - p.mag : p.mag);
      v = static_cast<uint32_t>(u);
      if (p.overflow || (s.bits != 32 && v >= (1u << s.bits))) {
        return Result::OutOfRange;
      }
    }
    if (p.used == 0 || (text[p.used] != 0 && text[p.used] != '.')) {
      return Result::InvalidNum;
    }
  } else {
    double d;
    if (!parse_double(text, &d)) return Result::InvalidNum;
    if (std::isnan(d)) return Result::InvalidNum;  // non defini chez ebusd
    d = div < 0 ? std::round(d / -div) : std::round(d * div);
    if (s.flags & kSig) {
      const double max = std::exp2(s.bits - 1);
      if (d < 0.0 ? (d < -max) : (d >= max)) return Result::OutOfRange;
      if (d < 0.0 && s.bits != 32) {
        v = static_cast<uint32_t>(
            static_cast<int32_t>(d + static_cast<double>(1u << s.bits)));
      } else {
        v = static_cast<uint32_t>(static_cast<int32_t>(d));
      }
    } else {
      if (d < 0.0 || d >= std::exp2(s.bits)) return Result::OutOfRange;
      v = static_cast<uint32_t>(d);
    }
  }
  bool neg;
  Result r = num_check_range(s, v, &neg);
  if (r != Result::Ok) return r;
  *out = v;
  return Result::Ok;
}

Result num_write_raw(const Spec& s, uint32_t v, size_t off, Out* out) {
  if (s.bits < 8 && (v & ~((1u << s.bits) - 1)) != 0) {
    return Result::OutOfRange;
  }
  if (s.first_bit > 0) v <<= s.first_bit;
  const size_t start = (s.flags & kRev) ? s.bytes - 1u : 0u;
  for (size_t i = 0; i < s.bytes; i++) {
    const size_t idx = (s.flags & kRev) ? s.bytes - 1 - i : i;
    const uint8_t sym = static_cast<uint8_t>((v >> (8 * i)) & 0xff);
    const bool orBits =
        idx == start && (s.bits % 8) != 0 && off + idx < out->size;
    if (!out->put(off + idx, sym, orBits)) return Result::InvalidPos;
  }
  return Result::Ok;
}

}  // namespace detail
}  // namespace codec
