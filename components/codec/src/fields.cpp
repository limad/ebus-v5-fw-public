// SPDX-License-Identifier: GPL-3.0-or-later
// Suites de champs : DataFieldSet::read/write d'ebusd (empaquetage des bits,
// parties maitre/esclave, IGN), ValueListDataField et chaines HEX/IGN.
#include <cstdio>
#include <cstring>

#include "internal.hpp"

namespace codec {

using namespace detail;

namespace {

constexpr size_t kTokMax = 96;  // jeton d'entree le plus long accepte

bool failed(Result r) { return static_cast<int8_t>(r) < 0; }

// SingleDataField::hasFullByteOffset.
bool has_full(const Spec& s, bool after, int16_t* prev) {
  if (s.bytes > 1) {
    if (after) *prev = -1;
    return true;
  }
  const int16_t first = s.family == Family::Number ? s.first_bit : 0;
  const bool ret = (s.bits % 8) == 0 || first == *prev ||
                   (after && first + (s.bits % 8) >= 8);
  if (after) *prev = ret ? -1 : first;
  return ret;
}

Result resolve_all(const Field* fields, size_t n) {
  for (size_t i = 0; i < n; i++) {
    Spec s;
    Result r = resolve(fields[i], &s);
    if (r != Result::Ok) return r;
  }
  return Result::Ok;
}

void copy_text(Value* out, const char* s) {
  std::snprintf(out->text, sizeof out->text, "%s", s);
}

// ValueListDataField::readSymbols.
void list_read(const Field& f, const Spec& s, uint32_t raw, Value* out) {
  const ValueName* hit = nullptr;
  for (uint8_t i = 0; i < f.value_count; i++) {
    if (f.values[i].value == raw) hit = &f.values[i];  // le dernier l'emporte
  }
  out->raw = raw;
  out->number = static_cast<double>(raw);
  out->named = hit != nullptr;
  if (hit) {
    out->kind = Kind::Text;
    copy_text(out, hit->name ? hit->name : "");
  } else if (raw != s.repl) {
    out->kind = Kind::Number;  // valeur inconnue : nombre brut
    std::snprintf(out->text, sizeof out->text, "%u", static_cast<unsigned>(raw));
  } else {
    out->kind = Kind::Absent;
    copy_text(out, "-");
  }
}

// ValueListDataField::writeSymbols.
Result list_write(const Field& f, const Spec& s, const char* tok, size_t off,
                  Out* out) {
  if (std::strcmp(tok, "-") == 0) return num_write_raw(s, s.repl, off, out);
  const ValueName* hit = nullptr;
  for (uint8_t i = 0; i < f.value_count; i++) {
    const ValueName& vn = f.values[i];
    if (vn.name && std::strcmp(vn.name, tok) == 0 &&
        (hit == nullptr || vn.value < hit->value)) {
      hit = &vn;  // ebusd parcourt une map triee : la plus petite valeur
    }
  }
  if (hit) return num_write_raw(s, hit->value, off, out);
  const Parsed p = parse_ulong(tok, 10);
  if (p.used == 0 || (tok[p.used] != 0 && tok[p.used] != '.')) {
    return Result::InvalidNum;
  }
  const uint64_t u = p.overflow ? UINT64_MAX : (p.neg ? 0 - p.mag : p.mag);
  const uint32_t v = static_cast<uint32_t>(u);
  for (uint8_t i = 0; i < f.value_count; i++) {
    if (f.values[i].value == v) return num_write_raw(s, v, off, out);
  }
  return Result::NotFound;
}

// SingleDataField::read pour un champ de la bonne partie.
Result read_field(const Field& f, const Spec& s, const uint8_t* data,
                  size_t len, size_t off, Value* out) {
  if (off + s.bytes > len) return Result::InvalidPos;
  switch (s.family) {
    case Family::Ign:
      out->kind = Kind::Skipped;
      return Result::Empty;
    case Family::Hex: {
      Text t{out->text, sizeof out->text, 0};
      out->text[0] = 0;
      char b[4];
      for (size_t i = 0; i < s.bytes; i++) {
        std::snprintf(b, sizeof b, i ? " %02x" : "%02x",
                      static_cast<unsigned>(data[off + i]));
        t.add(b);
      }
      out->kind = Kind::Text;
      return Result::Ok;
    }
    case Family::Date:
    case Family::Time:
      return dt_read(s, data, off, out);
    case Family::Number:
      break;
  }
  uint32_t raw;
  Result r = num_read_raw(s, data, off, &raw);
  if (r != Result::Ok) return r;
  if (f.value_count > 0) {
    list_read(f, s, raw, out);
    return Result::Ok;
  }
  r = num_format(s, raw, out);
  if (r == Result::Empty) {
    out->kind = Kind::Empty;  // EXP infini : rien d'affiche
    out->text[0] = 0;
  }
  return r;
}

// SingleDataField::write pour un champ de la bonne partie.
Result write_field(const Field& f, const Spec& s, const char* tok, size_t off,
                   Out* out) {
  switch (s.family) {
    case Family::Ign:
      for (size_t i = 0; i < s.bytes; i++) {
        if (!out->put(off + i, 0, false)) return Result::InvalidPos;
      }
      return Result::Ok;
    case Family::Hex: {
      Reader in{tok, tok + std::strlen(tok), false};
      for (size_t i = 0; i < s.bytes; i++) {
        while (!in.eof && in.peek() == ' ') in.get();
        uint32_t value = 0;  // plus de chiffres : remplacement 0x00
        if (!in.eof) {
          char t[3];
          t[0] = static_cast<char>(in.get());
          t[1] = static_cast<char>(in.get());
          t[2] = 0;
          if (in.eof) return Result::InvalidNum;  // hexa trop court
          Result r = parse_int(t, 16, 0, 0xff, &value);
          if (r != Result::Ok) return r;
        }
        if (!out->put(off + i, static_cast<uint8_t>(value), false)) {
          return Result::InvalidPos;
        }
      }
      return Result::Ok;
    }
    case Family::Date:
    case Family::Time:
      return dt_write(s, tok, off, out);
    case Family::Number:
      break;
  }
  if (f.value_count > 0) return list_write(f, s, tok, off, out);
  uint32_t v;
  Result r = num_parse(s, tok, &v);
  if (r != Result::Ok) return r;
  return num_write_raw(s, v, off, out);
}

template <class Sink>
Result walk_decode(const Field* fields, size_t n, bool master,
                   const uint8_t* data, size_t len, Sink&& sink) {
  Result r = resolve_all(fields, n);
  if (r != Result::Ok) return r;
  size_t off = 0;
  bool prevFull = true;
  int16_t prev = -1;
  bool found = false;
  for (size_t i = 0; i < n; i++) {
    Value v;
    if (fields[i].master != master) {
      sink(i, v);  // Kind::Skipped
      continue;
    }
    Spec s;
    resolve(fields[i], &s);
    if (!prevFull && !has_full(s, false, &prev)) off--;
    r = read_field(fields[i], s, data, len, off, &v);
    if (failed(r)) return r;
    if (r == Result::Ok) found = true;
    sink(i, v);
    off += s.bytes;
    prevFull = has_full(s, true, &prev);
  }
  return found ? Result::Ok : Result::Empty;
}

template <class Source>
Result walk_encode(const Field* fields, size_t n, bool master, Source&& src,
                   uint8_t* out, size_t cap, size_t* used) {
  if (used) *used = 0;
  Result r = resolve_all(fields, n);
  if (r != Result::Ok) return r;
  Out o{out, cap, 0};
  size_t off = 0;
  bool prevFull = true;
  int16_t prev = -1;
  for (size_t i = 0; i < n; i++) {
    if (fields[i].master != master) continue;
    Spec s;
    resolve(fields[i], &s);
    if (!prevFull && !has_full(s, false, &prev)) off--;
    const char* tok = s.family == Family::Ign ? "" : src(i);
    r = write_field(fields[i], s, tok ? tok : "", off, &o);
    if (r != Result::Ok) return r;
    off += s.bytes;
    prevFull = has_full(s, true, &prev);
  }
  if (used) *used = o.size;
  return Result::Ok;
}

}  // namespace

Result check(const Field& field) {
  Spec s;
  return resolve(field, &s);
}

Result decode(const Field* fields, size_t n, bool master, const uint8_t* data,
              size_t len, Value* out) {
  return walk_decode(fields, n, master, data, len,
                     [out](size_t i, const Value& v) { out[i] = v; });
}

Result decode_text(const Field* fields, size_t n, bool master,
                   const uint8_t* data, size_t len, bool numeric, char* text,
                   size_t cap) {
  if (cap == 0) return Result::InvalidPos;
  text[0] = 0;
  Text t{text, cap, 0};
  bool leading = false;
  Result r = walk_decode(
      fields, n, master, data, len, [&](size_t, const Value& v) {
        if (v.kind == Kind::Skipped) return;
        if (leading) t.addc(';');
        if (v.kind == Kind::Empty) return;  // separateur seul, comme ebusd
        if (numeric && v.named) {
          char b[12];
          std::snprintf(b, sizeof b, "%u", static_cast<unsigned>(v.raw));
          t.add(b);
        } else {
          t.add(v.text);
        }
        leading = true;
      });
  if (r != Result::Ok || t.len == 0) {
    // MainLoop : texte du resultat, suivi du contenu si « empty »
    char content[kTextMax * 2];
    std::snprintf(content, sizeof content, "%s", text);
    t.len = 0;
    text[0] = 0;
    t.add(result_text(r));
    if (r == Result::Empty && content[0]) {
      t.addc(' ');
      t.add(content);
    }
  }
  return r;
}

Result encode(const Field* fields, size_t n, bool master,
              const char* const* values, uint8_t* out, size_t cap,
              size_t* used) {
  return walk_encode(
      fields, n, master,
      [values](size_t i) -> const char* { return values ? values[i] : ""; },
      out, cap, used);
}

Result encode_text(const Field* fields, size_t n, bool master,
                   const char* input, uint8_t* out, size_t cap, size_t* used) {
  if (input == nullptr) input = "";
  if (n <= 1) {
    // un seul champ : le texte entier, « ; » compris
    return walk_encode(
        fields, n, master, [input](size_t) { return input; }, out, cap, used);
  }
  Reader in{input, input + std::strlen(input), false};
  char tok[kTokMax];
  return walk_encode(
      fields, n, master,
      [&](size_t) -> const char* {
        if (!in.getline(';', tok, sizeof tok)) tok[0] = 0;
        return tok;
      },
      out, cap, used);
}

}  // namespace codec
