// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "observe/ipallow.hpp"

using observe::IpAllow;

namespace {
uint32_t ip(const char* s) {
  uint32_t v = 0;
  REQUIRE(observe::parseIpv4(s, std::strlen(s), v));
  return v;
}
}  // namespace

TEST_CASE("analyse IPv4 stricte", "[ipallow]") {
  uint32_t v;
  CHECK(observe::parseIpv4("192.168.1.89", 12, v));
  CHECK(v == 0xc0a80159u);
  CHECK(observe::parseIpv4("0.0.0.0", 7, v));
  CHECK(observe::parseIpv4("255.255.255.255", 15, v));
  for (const char* bad : {"256.1.1.1", "1.2.3", "1.2.3.4.5", "01.2.3.4", "1..2.3", "a.b.c.d",
                          "1.2.3.4 ", "", "1.2.3.1000"})
    CHECK_FALSE(observe::parseIpv4(bad, std::strlen(bad), v));
}

TEST_CASE("liste vide : tout passe", "[ipallow]") {
  IpAllow a;
  CHECK(a.parse(""));
  CHECK(a.parse("  , ;"));
  CHECK(a.empty());
  CHECK(a.allows(ip("8.8.8.8")));
}

TEST_CASE("reseaux et adresses", "[ipallow]") {
  IpAllow a;
  REQUIRE(a.parse(" 192.168.1.0/24 ; 10.0.0.5,"));
  CHECK(a.size() == 2);
  CHECK(a.allows(ip("192.168.1.89")));
  CHECK(a.allows(ip("192.168.1.255")));
  CHECK_FALSE(a.allows(ip("192.168.2.1")));
  CHECK(a.allows(ip("10.0.0.5")));
  CHECK_FALSE(a.allows(ip("10.0.0.6")));
  char out[80];
  a.format(out, sizeof out);
  CHECK(std::strcmp(out, "192.168.1.0/24,10.0.0.5") == 0);
}

TEST_CASE("bits d'hote ignores, /0 et /32", "[ipallow]") {
  IpAllow a;
  REQUIRE(a.parse("192.168.1.77/24"));
  char out[40];
  a.format(out, sizeof out);
  CHECK(std::strcmp(out, "192.168.1.0/24") == 0);
  REQUIRE(a.parse("0.0.0.0/0"));
  CHECK(a.allows(ip("1.2.3.4")));
  REQUIRE(a.parse("1.2.3.4/32"));
  CHECK(a.allows(ip("1.2.3.4")));
  CHECK_FALSE(a.allows(ip("1.2.3.5")));
}

TEST_CASE("entree invalide : liste inchangee", "[ipallow]") {
  IpAllow a;
  REQUIRE(a.parse("192.168.1.0/24"));
  CHECK_FALSE(a.parse("192.168.1.0/33"));
  CHECK_FALSE(a.parse("192.168.1.0/"));
  CHECK_FALSE(a.parse("192.168.1.0/2x"));
  CHECK_FALSE(a.parse("1.1.1.1,2.2.2.2,3.3.3.3,4.4.4.4,5.5.5.5"));
  CHECK_FALSE(a.parse("example.org"));
  CHECK(a.size() == 1);
  CHECK(a.allows(ip("192.168.1.1")));
}

TEST_CASE("format tronque proprement", "[ipallow]") {
  IpAllow a;
  REQUIRE(a.parse("192.168.1.0/24,10.0.0.5"));
  char out[20];
  a.format(out, sizeof out);
  CHECK(std::strcmp(out, "192.168.1.0/24") == 0);
}
