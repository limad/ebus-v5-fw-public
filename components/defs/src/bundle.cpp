// SPDX-License-Identifier: GPL-3.0-or-later
#include "defs/bundle.hpp"

#include <cstring>

#include "defs/sha256.hpp"

namespace defs {
namespace {

constexpr size_t kHeaderLen = 64;
constexpr size_t kCircRec = 8, kMsgRec = 24, kFieldRec = 20, kValueRec = 8;
constexpr uint8_t kMsgNoZz = 0x80, kMsgFlags = 0x07;

// Codes du format (tools/ebusd2bundle.py TYPE_CODES), dans l'ordre.
struct TypeCode {
  codec::Type type;
  const char* name;
};
constexpr TypeCode kTypes[] = {
    {codec::Type::UCH, "UCH"}, {codec::Type::D1C, "D1C"}, {codec::Type::D2B, "D2B"},
    {codec::Type::D2C, "D2C"}, {codec::Type::FLT, "FLT"}, {codec::Type::EXP, "EXP"},
    {codec::Type::SIN, "SIN"}, {codec::Type::UIN, "UIN"}, {codec::Type::UIR, "UIR"},
    {codec::Type::ULG, "ULG"}, {codec::Type::BI0, "BI0"}, {codec::Type::BI1, "BI1"},
    {codec::Type::BI2, "BI2"}, {codec::Type::BI3, "BI3"}, {codec::Type::BI4, "BI4"},
    {codec::Type::BI5, "BI5"}, {codec::Type::BI6, "BI6"}, {codec::Type::BI7, "BI7"},
    {codec::Type::BDA, "BDA"}, {codec::Type::BDA3, "BDA:3"}, {codec::Type::HDA, "HDA"},
    {codec::Type::HDA3, "HDA:3"}, {codec::Type::BTI, "BTI"}, {codec::Type::VTI, "VTI"},
    {codec::Type::HEX, "HEX"}, {codec::Type::IGN, "IGN"},
};
constexpr size_t kTypeCount = sizeof kTypes / sizeof kTypes[0];

uint16_t u16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t* p) {
  return uint32_t{p[0]} | (uint32_t{p[1]} << 8) | (uint32_t{p[2]} << 16) |
         (uint32_t{p[3]} << 24);
}

int lowerEq(const char* a, const char* b) {
  for (;; ++a, ++b) {
    char x = *a, y = *b;
    if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
    if (x != y) return 0;
    if (x == 0) return 1;
  }
}

}  // namespace

const char* toString(Error e) {
  switch (e) {
    case Error::ok: return "ok";
    case Error::too_short: return "too_short";
    case Error::magic: return "magic";
    case Error::version: return "version";
    case Error::length: return "length";
    case Error::digest: return "digest";
    case Error::layout: return "layout";
    case Error::type: return "type";
    case Error::field: return "field";
  }
  return "?";
}

Error Bundle::open(const uint8_t* data, size_t len, bool check_digest) {
  ok_ = false;
  if (data == nullptr || len < kHeaderLen) return Error::too_short;
  if (std::memcmp(data, "EBB1", 4) != 0) return Error::magic;
  if (u16(data + 4) != 1 || u16(data + 6) != kHeaderLen) return Error::version;
  if (u32(data + 8) != len) return Error::length;
  if (check_digest) {
    uint8_t d[32];
    sha256(data + kHeaderLen, len - kHeaderLen, d);
    if (std::memcmp(d, data + 12, 32) != 0) return Error::digest;
  }
  nc_ = u16(data + 44);
  nm_ = u16(data + 46);
  nf_ = u16(data + 48);
  nv_ = u16(data + 50);
  slen_ = u32(data + 52);
  created_ = u32(data + 56);
  meta_off_ = u32(data + 60);
  circ_off_ = kHeaderLen;
  msg_off_ = circ_off_ + size_t{nc_} * kCircRec;
  field_off_ = msg_off_ + size_t{nm_} * kMsgRec;
  value_off_ = field_off_ + size_t{nf_} * kFieldRec;
  str_off_ = value_off_ + size_t{nv_} * kValueRec;
  if (str_off_ + slen_ != len || slen_ == 0) return Error::layout;
  data_ = data;
  len_ = len;
  const Error e = validate();
  ok_ = e == Error::ok;
  return e;
}

// Une chaine referencee doit se terminer avant la fin du reservoir.
bool strOk(const uint8_t* pool, uint32_t slen, uint32_t off) {
  return off < slen && std::memchr(pool + off, 0, slen - off) != nullptr;
}

const char* Bundle::str(uint32_t off) const {
  // valide : off < slen_ et le reservoir finit par un NUL (validate)
  return reinterpret_cast<const char*>(data_ + str_off_ + (off < slen_ ? off : 0));
}

Error Bundle::validate() const {
  if (data_[str_off_] != 0 || data_[str_off_ + slen_ - 1] != 0) return Error::layout;
  const uint8_t* pool = data_ + str_off_;
  if (!strOk(pool, slen_, meta_off_)) return Error::layout;
  // Circuits : contigus, dans l'ordre, couvrant tous les messages.
  uint32_t expect = 0;
  for (uint16_t c = 0; c < nc_; ++c) {
    const uint8_t* r = data_ + circ_off_ + size_t{c} * kCircRec;
    if (!strOk(pool, slen_, u32(r)) || u16(r + 4) != expect || u16(r + 6) == 0)
      return Error::layout;
    expect += u16(r + 6);
  }
  if (expect != nm_) return Error::layout;
  uint32_t next_field = 0;
  for (uint16_t i = 0; i < nm_; ++i) {
    const uint8_t* r = data_ + msg_off_ + size_t{i} * kMsgRec;
    const uint8_t flags = r[4], idlen = r[6], fc = r[7];
    if (!strOk(pool, slen_, u32(r)) || (flags & ~(kMsgFlags | kMsgNoZz)) != 0)
      return Error::layout;
    if (fc > kMaxFields) return Error::layout;
    if (idlen < 2 || idlen > kMaxId) return Error::layout;
    const uint16_t ff = u16(r + 18), ci = u16(r + 20);
    if (ci >= nc_ || ff != next_field || uint32_t{ff} + fc > nf_) return Error::layout;
    const uint8_t* cr = data_ + circ_off_ + size_t{ci} * kCircRec;
    if (i < u16(cr + 4) || i >= u16(cr + 4) + u16(cr + 6)) return Error::layout;
    next_field = uint32_t{ff} + fc;
  }
  if (next_field != nf_) return Error::layout;
  uint32_t next_value = 0;
  codec::ValueName vbuf[kMaxValues];
  for (uint16_t k = 0; k < nf_; ++k) {
    const uint8_t* r = data_ + field_off_ + size_t{k} * kFieldRec;
    if (!strOk(pool, slen_, u32(r)) || !strOk(pool, slen_, u32(r + 4))) return Error::layout;
    const uint16_t fv = u16(r + 12);
    const uint8_t code = r[14], master = r[16], nvals = r[17];
    if (code >= kTypeCount) return Error::type;
    if (master > 1 || fv != next_value || uint32_t{fv} + nvals > nv_) return Error::layout;
    for (uint8_t j = 0; j < nvals; ++j) {
      const uint8_t* v = data_ + value_off_ + (size_t{fv} + j) * kValueRec;
      if (!strOk(pool, slen_, u32(v + 4))) return Error::layout;
      vbuf[j] = {u32(v), str(u32(v + 4))};
    }
    codec::Field f;
    f.type = kTypes[code].type;
    f.length = r[15];
    f.divisor = static_cast<int32_t>(u32(r + 8));
    f.values = nvals ? vbuf : nullptr;
    f.value_count = nvals;
    f.master = master != 0;
    if (codec::check(f) != codec::Result::Ok) return Error::field;
    next_value = uint32_t{fv} + nvals;
  }
  if (next_value != nv_) return Error::layout;
  return Error::ok;
}

const char* Bundle::circuitName(uint16_t c) const {
  if (!ok_ || c >= nc_) return "";
  return str(u32(data_ + circ_off_ + size_t{c} * kCircRec));
}
uint16_t Bundle::circuitFirst(uint16_t c) const {
  return ok_ && c < nc_ ? u16(data_ + circ_off_ + size_t{c} * kCircRec + 4) : 0;
}
uint16_t Bundle::circuitSize(uint16_t c) const {
  return ok_ && c < nc_ ? u16(data_ + circ_off_ + size_t{c} * kCircRec + 6) : 0;
}

MsgView Bundle::message(uint16_t i) const {
  MsgView m;
  if (!ok_ || i >= nm_) return m;
  const uint8_t* r = data_ + msg_off_ + size_t{i} * kMsgRec;
  m.index = i;
  m.name = str(u32(r));
  m.flags = r[4] & kMsgFlags;
  m.has_zz = (r[4] & kMsgNoZz) == 0;
  m.zz = r[5];
  m.id_len = r[6];
  m.field_count = r[7];
  std::memcpy(m.id, r + 8, kMaxId);
  m.first_field = u16(r + 18);
  m.circuit_index = u16(r + 20);
  m.circuit = circuitName(m.circuit_index);
  m.index_in_circuit = static_cast<uint16_t>(i - circuitFirst(m.circuit_index));
  return m;
}

bool Bundle::field(const MsgView& m, uint8_t k, FieldView& out,
                   codec::ValueName* vbuf, size_t vcap) const {
  if (!ok_ || m.index >= nm_) return false;
  // Bornes relues dans le paquet (valide) : une vue forgee ne peut pas
  // faire sortir de la table des champs.
  const uint8_t* mr = data_ + msg_off_ + size_t{m.index} * kMsgRec;
  if (k >= mr[7]) return false;
  const uint8_t* r = data_ + field_off_ + (size_t{u16(mr + 18)} + k) * kFieldRec;
  const uint16_t fv = u16(r + 12);
  const uint8_t nvals = r[17];
  if (nvals > vcap) return false;
  for (uint8_t j = 0; j < nvals; ++j) {
    const uint8_t* v = data_ + value_off_ + (size_t{fv} + j) * kValueRec;
    vbuf[j] = {u32(v), str(u32(v + 4))};
  }
  out.name = str(u32(r));
  out.unit = str(u32(r + 4));
  out.field = codec::Field{};
  out.field.type = kTypes[r[14]].type;
  out.field.length = r[15];
  out.field.divisor = static_cast<int32_t>(u32(r + 8));
  out.field.values = nvals ? vbuf : nullptr;
  out.field.value_count = nvals;
  out.field.master = r[16] != 0;
  out.type_name = kTypes[r[14]].name;
  return true;
}

int Bundle::find(const char* circuit, const char* name, bool write) const {
  if (!ok_ || !circuit || !name) return -1;
  int fallback = -1;
  for (uint16_t c = 0; c < nc_; ++c) {
    if (!lowerEq(circuitName(c), circuit)) continue;
    const uint16_t first = circuitFirst(c), n = circuitSize(c);
    for (uint16_t i = first; i < first + n; ++i) {
      const uint8_t* r = data_ + msg_off_ + size_t{i} * kMsgRec;
      if (!lowerEq(str(u32(r)), name)) continue;
      if (((r[4] & kMsgWrite) != 0) == write) return i;
      if (fallback < 0) fallback = i;
    }
  }
  return fallback;
}

size_t Bundle::match(const uint8_t* master, size_t len, uint16_t* out,
                     size_t cap) const {
  if (!ok_ || master == nullptr || len < 5) return 0;
  const uint8_t zz = master[1];
  const size_t nn = master[4];
  if (5 + nn > len) return 0;
  size_t found = 0;
  for (uint16_t i = 0; i < nm_; ++i) {
    const uint8_t* r = data_ + msg_off_ + size_t{i} * kMsgRec;
    if ((r[4] & kMsgNoZz) == 0 && r[5] != zz) continue;
    const uint8_t idlen = r[6];
    if (r[8] != master[2] || r[9] != master[3]) continue;
    const size_t extra = idlen - 2u;
    if (extra > nn || std::memcmp(r + 10, master + 5, extra) != 0) continue;
    if (found < cap) out[found] = i;
    ++found;
  }
  return found;
}

}  // namespace defs
