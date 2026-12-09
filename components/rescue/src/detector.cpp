// SPDX-License-Identifier: GPL-3.0-or-later
#include "rescue/detector.hpp"

#include "rescue/setmode.hpp"

namespace rescue {
namespace {

constexpr uint8_t kAck = 0x00;
constexpr uint8_t kNak = 0xff;

constexpr uint8_t tableEntry(uint8_t i) {
  uint8_t crc = i;
  for (int b = 0; b < 8; ++b)
    crc = static_cast<uint8_t>((crc & 0x80) ? (crc << 1) ^ 0x9b : crc << 1);
  return crc;
}

struct Table {
  uint8_t v[256];
  constexpr Table() : v() {
    for (int i = 0; i < 256; ++i) v[i] = tableEntry(static_cast<uint8_t>(i));
  }
};

constexpr Table kCrc{};

inline uint8_t step(uint8_t crc, uint8_t byte) {
  return static_cast<uint8_t>(kCrc.v[crc] ^ byte);
}

bool isMasterNibble(uint8_t n) {
  return n == 0x0 || n == 0x1 || n == 0x3 || n == 0x7 || n == 0xf;
}

}  // namespace

bool isMaster(uint8_t addr) {
  return isMasterNibble(addr >> 4) && isMasterNibble(addr & 0x0f);
}

uint8_t crc8(const uint8_t* data, size_t len, uint8_t init) {
  uint8_t crc = init;
  for (size_t i = 0; i < len; ++i) {
    const uint8_t b = data[i];
    if (b == 0xa9 || b == 0xaa) {
      crc = step(crc, 0xa9);
      crc = step(crc, b == 0xa9 ? 0x00 : 0x01);
    } else {
      crc = step(crc, b);
    }
  }
  return crc;
}

Detection detect(const Observation& obs, uint8_t own) {
  Detection d;
  const uint8_t* m = obs.master;
  if (m == nullptr || obs.len != 5 + kNn) return d;
  if (!isMaster(m[0]) || m[1] != kTargetZz || m[2] != kPb || m[3] != kSb ||
      m[4] != kNn || m[5] != kId)
    return d;
  d.source = m[0];
  const bool ok = obs.outcome == Outcome::ok;
  if (m[0] == own)
    d.seen = ok ? Seen::own_ok : Seen::own_failed;
  else
    d.seen = ok ? Seen::foreign_ok : Seen::foreign_failed;
  return d;
}

WireStatus parseWire(const uint8_t* wire, size_t n, Observation& out) {
  if (wire == nullptr || n < 6) return WireStatus::too_short;
  if (!isMaster(wire[0])) return WireStatus::bad_source;
  const size_t master_len = 5u + wire[4];
  if (n < master_len + 1) return WireStatus::too_short;  // + CRC
  if (n > master_len + 2) return WireStatus::bad_length;
  if (crc8(wire, master_len) != wire[master_len]) return WireStatus::bad_crc;
  out.master = wire;
  out.len = master_len;
  if (n == master_len + 1) {
    out.outcome = Outcome::failed;
    return WireStatus::ack_missing;
  }
  const uint8_t ack = wire[master_len + 1];
  if (ack == kAck) {
    out.outcome = Outcome::ok;
    return WireStatus::ok;
  }
  out.outcome = Outcome::failed;
  return ack == kNak ? WireStatus::nak : WireStatus::bad_ack;
}

}  // namespace rescue
