// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

#include "observe/json_out.hpp"
#include "observe/seen.hpp"

using observe::JsonOut;
using observe::SeenTable;

namespace {

std::vector<uint8_t> bytes(const char* hex) {
  std::vector<uint8_t> v;
  for (size_t i = 0; hex[i] && hex[i + 1]; i += 2)
    v.push_back(static_cast<uint8_t>(std::stoul(std::string(hex + i, 2), nullptr, 16)));
  return v;
}

struct Collect {
  std::string out;
  int chunks = 0;
  bool fail_after = false;
  static bool sink(void* ctx, const char* d, size_t n) {
    auto* c = static_cast<Collect*>(ctx);
    if (c->fail_after && c->chunks > 0) return false;
    c->out.append(d, n);
    ++c->chunks;
    return true;
  }
};

}  // namespace

TEST_CASE("seen : longueur de cle a la maniere d'ebusd", "[observe]") {
  auto m = bytes("3108b509030d0500");
  CHECK(observe::keyLength(m.data(), m.size()) == 7);  // QQZZPBSB + 3 DB
  m = bytes("1008b5100900007433ffff01ff00");
  CHECK(observe::keyLength(m.data(), m.size()) == 8);  // 4 DB au plus
  m = bytes("10feb5050327000b");
  CHECK(observe::keyLength(m.data(), m.size()) == 5);  // diffusion : 1 DB
  m = bytes("3108070400");
  CHECK(observe::keyLength(m.data(), m.size()) == 4);  // sans donnees
  m = bytes("3108b5");
  CHECK(observe::keyLength(m.data(), m.size()) == 0);
  m = bytes("3108b50905");  // NN = 5 mais aucune donnee recue
  CHECK(observe::keyLength(m.data(), m.size()) == 4);
}

TEST_CASE("seen : regroupe par cle et garde la derniere trame", "[observe]") {
  static SeenTable t;
  t.clear();
  const auto a1 = bytes("3108b509030d0500");
  const auto a2 = bytes("3108b509030d0501");  // meme cle ? non : 3 DB
  const auto s1 = bytes("0201ff");
  const auto s2 = bytes("020200");
  REQUIRE(t.record(a1.data(), a1.size(), s1.data(), s1.size(), 100));
  REQUIRE(t.record(a1.data(), a1.size(), s2.data(), s2.size(), 200));
  REQUIRE(t.record(a2.data(), a2.size(), nullptr, 0, 300));
  REQUIRE(t.size() == 2);
  CHECK(t.total() == 3);
  const auto& e = t.at(0);
  CHECK(e.count == 2);
  CHECK(e.first_ms == 100);
  CHECK(e.last_ms == 200);
  CHECK(e.slave_len == 3);
  CHECK(e.slave[1] == 0x02);
  CHECK(t.at(1).slave_len == 0);
  // 5 octets de donnees : seuls les 4 premiers font la cle.
  const auto l1 = bytes("1008b5100900007433ffff01ff00");
  const auto l2 = bytes("1008b5100900007433aaaa01ff00");
  t.record(l1.data(), l1.size(), nullptr, 0, 1);
  t.record(l2.data(), l2.size(), nullptr, 0, 2);
  CHECK(t.size() == 3);
  CHECK(t.at(2).count == 2);
  CHECK(t.at(2).master[9] == 0xaa);
}

TEST_CASE("seen : table pleine comptee, jamais ecrasee", "[observe]") {
  static SeenTable t;
  t.clear();
  for (size_t i = 0; i < observe::kSeenCapacity + 10; ++i) {
    uint8_t m[] = {0x31, 0x08, 0xb5, 0x09, 0x02, static_cast<uint8_t>(i),
                   static_cast<uint8_t>(i >> 8)};
    t.record(m, sizeof m, nullptr, 0, i);
  }
  CHECK(t.size() == observe::kSeenCapacity);
  CHECK(t.overflow() == 10);
  CHECK(t.at(0).key[4] == 0);
  // Une cle deja connue reste comptee meme table pleine.
  uint8_t m0[] = {0x31, 0x08, 0xb5, 0x09, 0x02, 0x00, 0x00};
  CHECK(t.record(m0, sizeof m0, nullptr, 0, 999));
  CHECK(t.at(0).count == 2);
}

TEST_CASE("json : objets, tableaux, echappement, nombres", "[observe]") {
  char buf[8];  // petit tampon : plusieurs morceaux
  Collect c;
  JsonOut j(buf, sizeof buf, &Collect::sink, &c);
  j.open('{').key("a").num(uint64_t{0}).key("b").str("x\"y\\z\n");
  j.key("n").num(int64_t{INT64_MIN}).key("m").num(UINT64_MAX);
  j.key("h").hex(bytes("00ff10").data(), 3);
  j.key("t").open('[').item().num(1).item().num(-2).open('{').key("k").boolean(true).close('}').close(']');
  j.key("e").open('[').close(']').close('}');
  REQUIRE(j.flush());
  CHECK(c.out ==
        "{\"a\":0,\"b\":\"x\\\"y\\\\z\\u000a\",\"n\":-9223372036854775808,"
        "\"m\":18446744073709551615,\"h\":\"00ff10\",\"t\":[1,-2,{\"k\":true}],"
        "\"e\":[]}");
  CHECK(c.chunks > 1);
}

TEST_CASE("json : booleens et null suivis d'une cle", "[observe]") {
  char buf[64];
  Collect c;
  JsonOut j(buf, sizeof buf, &Collect::sink, &c);
  j.open('{').key("a").boolean(true).key("b").boolean(false).key("c").null();
  j.key("d").value("{\"x\":1}", 7).key("e").open('[').item().boolean(true);
  j.item().null().close(']').close('}');
  REQUIRE(j.flush());
  CHECK(c.out ==
        "{\"a\":true,\"b\":false,\"c\":null,\"d\":{\"x\":1},\"e\":[true,null]}");
}

TEST_CASE("json : client parti, ecriture arretee", "[observe]") {
  char buf[4];
  Collect c;
  c.fail_after = true;
  JsonOut j(buf, sizeof buf, &Collect::sink, &c);
  for (int i = 0; i < 100; ++i) j.raw("abcdef");
  CHECK_FALSE(j.flush());
  CHECK_FALSE(j.ok());
  CHECK(c.out.size() == 4);
}

TEST_CASE("json : tampon de capacite nulle refuse", "[observe]") {
  char buf[1];
  Collect c;
  JsonOut j(buf, 0, &Collect::sink, &c);
  j.raw("abc");
  CHECK_FALSE(j.flush());
  CHECK(c.out.empty());
}

TEST_CASE("polarite de la ligne RX", "[observe][rx]") {
  CHECK_FALSE(observe::rxLooksInverted(0));    // non branche (tirage haut)
  CHECK_FALSE(observe::rxLooksInverted(120));  // bus charge, ligne normale
  CHECK(observe::rxLooksInverted(950));        // repos lu bas : inversee
  CHECK_FALSE(observe::rxLooksInverted(500));
}
