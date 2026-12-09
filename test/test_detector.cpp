// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include <vector>

#include <ebus/sequence.hpp>

#include "rescue/detector.hpp"

using namespace rescue;

namespace {

std::vector<uint8_t> bytes(const char* hex) {
  std::vector<uint8_t> v;
  for (const char* p = hex; p[0] && p[1]; p += 2) {
    auto nib = [](char c) {
      return static_cast<uint8_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    };
    v.push_back(static_cast<uint8_t>(nib(p[0]) << 4 | nib(p[1])));
  }
  return v;
}

// Telegramme maitre complet sur le fil : QQ..DB + CRC (+ ACK si ack >= 0).
std::vector<uint8_t> wire(const char* master_hex, int ack) {
  auto v = bytes(master_hex);
  v.push_back(crc8(v.data(), v.size()));
  if (ack >= 0) v.push_back(static_cast<uint8_t>(ack));
  return v;
}

Detection detectWire(const std::vector<uint8_t>& w, uint8_t own,
                     WireStatus* st = nullptr) {
  Observation o;
  const WireStatus s = parseWire(w.data(), w.size(), o);
  if (st) *st = s;
  if (s != WireStatus::ok && s != WireStatus::nak &&
      s != WireStatus::ack_missing)
    return {};
  return detect(o, own);
}

constexpr const char* kMigo = "1008b5100900000074ffff01ff00";

}  // namespace

TEST_CASE("adresses maitre", "[detector]") {
  CHECK(isMaster(0x10));
  CHECK(isMaster(0x37));
  CHECK(isMaster(0x31));
  CHECK(isMaster(0x03));
  CHECK(isMaster(0xff));
  CHECK_FALSE(isMaster(0x08));
  CHECK_FALSE(isMaster(0x15));
  CHECK_FALSE(isMaster(0x3c));
}

TEST_CASE("CRC eBUS identique a yuhu-/ebus, echappement compris", "[detector]") {
  // Reference : ebus::Sequence::calculateCRC (octets A9/AA echappes).
  const char* frames[] = {kMigo, "3708b51009000064ffffff00ff00",
                          "10fe070009a9aa0001a9aaaa0000", "00", "a9", "aa"};
  for (const char* f : frames) {
    const auto v = bytes(f);
    CHECK(crc8(v.data(), v.size()) ==
          ebus::Sequence::calculateCRC(ebus::ByteView(v.data(), v.size())));
  }
  // Toutes les valeurs d'un octet, seules et apres un prefixe.
  for (int b = 0; b < 256; ++b) {
    const uint8_t v[2] = {0x10, static_cast<uint8_t>(b)};
    CHECK(crc8(v, 2) == ebus::Sequence::calculateCRC(ebus::ByteView(v, 2)));
  }
}

TEST_CASE("MiGo acquitte = maitre actif etranger", "[detector]") {
  const Detection d = detectWire(wire(kMigo, 0x00), 0x37);
  CHECK(d.seen == Seen::foreign_ok);
  CHECK(d.source == 0x10);
}

TEST_CASE("notre propre trame", "[detector]") {
  CHECK(detectWire(wire("3708b51009000064ffffff00ff00", 0x00), 0x37).seen ==
        Seen::own_ok);
  CHECK(detectWire(wire("3708b51009000064ffffff00ff00", 0xff), 0x37).seen ==
        Seen::own_failed);
}

TEST_CASE("tentatives non acquittees", "[detector]") {
  WireStatus st;
  CHECK(detectWire(wire(kMigo, 0xff), 0x37, &st).seen == Seen::foreign_failed);
  CHECK(st == WireStatus::nak);
  CHECK(detectWire(wire(kMigo, -1), 0x37, &st).seen == Seen::foreign_failed);
  CHECK(st == WireStatus::ack_missing);
}

TEST_CASE("trames rejetees", "[detector]") {
  WireStatus st;
  auto bad = wire(kMigo, 0x00);
  bad[bad.size() - 2] ^= 0x01;  // CRC faux
  CHECK(detectWire(bad, 0x37, &st).seen == Seen::none);
  CHECK(st == WireStatus::bad_crc);

  auto cut = wire(kMigo, 0x00);
  cut.resize(9);  // tronquee
  CHECK(detectWire(cut, 0x37, &st).seen == Seen::none);
  CHECK(st == WireStatus::too_short);

  // Source esclave
  CHECK(detectWire(wire("1508b5100900000074ffff01ff00", 0), 0x37, &st).seen ==
        Seen::none);
  CHECK(st == WireStatus::bad_source);

  auto odd = wire(kMigo, 0x5a);  // ACK ni 00 ni FF
  CHECK(detectWire(odd, 0x37, &st).seen == Seen::none);
  CHECK(st == WireStatus::bad_ack);
}

TEST_CASE("autres messages ignores", "[detector]") {
  // B510 vers un autre esclave, autre ID, autre longueur, autre service.
  CHECK(detectWire(wire("1015b5100900000074ffff01ff00", 0), 0x37).seen ==
        Seen::none);
  CHECK(detectWire(wire("1008b5100901000074ffff01ff00", 0), 0x37).seen ==
        Seen::none);
  CHECK(detectWire(wire("1008b510020000", 0), 0x37).seen == Seen::none);
  CHECK(detectWire(wire("1008b5110101", 0), 0x37).seen == Seen::none);
}
