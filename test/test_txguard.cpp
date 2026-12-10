// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include <string_view>
#include <vector>

#include "observe/txguard.hpp"

using observe::TxCheck;

namespace {
TxCheck check(std::string_view hex) {
  uint8_t b[32];
  size_t n = 0;
  REQUIRE(observe::parseHexBytes(hex, b, sizeof b, n));
  return observe::checkReadRequest(b, n);
}
}  // namespace

TEST_CASE("hexadecimal : blancs et separateurs acceptes et reste refuse", "[txguard]") {
  uint8_t b[8];
  size_t n = 0;
  CHECK(observe::parseHexBytes("08 b5 09 03 0D 29 00", b, sizeof b, n));
  CHECK(n == 7);
  CHECK(b[1] == 0xb5);
  CHECK(b[4] == 0x0d);
  CHECK(observe::parseHexBytes("0704", b, sizeof b, n));
  CHECK(n == 2);
  for (std::string_view bad : {"", "0", "07 0", "0g", "0 7", "08b509030d2900ffee"})
    CHECK_FALSE(observe::parseHexBytes(bad, b, sizeof b, n));
}

TEST_CASE("lectures permises vers la chaudiere", "[txguard]") {
  CHECK(check("08 07 04 00") == TxCheck::ok);
  CHECK(check("08 b5 09 03 0d 29 00") == TxCheck::ok);     // registre
  CHECK(check("08 b5 11 01 01") == TxCheck::ok);           // Status01
  CHECK(check("08 b5 04 01 00") == TxCheck::ok);
  CHECK(check("08 b5 16 08 10 05 03 32 ff ff 03 00") == TxCheck::ok);
}

TEST_CASE("ecritures et commandes inconnues refusees", "[txguard]") {
  CHECK(check("08 b5 09 04 0e 29 00 01") == TxCheck::not_a_read);  // ecriture
  CHECK(check("08 b5 10 09 00 00 00 3c ff ff 00 00 00") == TxCheck::not_a_read);  // SetMode
  CHECK(check("08 b5 12 02 02 64") == TxCheck::not_a_read);
  CHECK(check("08 b5 16 01 11") == TxCheck::not_a_read);
  CHECK(check("08 07 04 01 00") == TxCheck::not_a_read);
  CHECK(check("08 b5 11 02 01 02") == TxCheck::not_a_read);
  CHECK(check("08 07 fe 00") == TxCheck::not_a_read);
}

TEST_CASE("destinataire et longueur", "[txguard]") {
  CHECK(check("15 b5 09 03 0d 29 00") == TxCheck::bad_target);  // MiGo
  CHECK(check("fe 07 04 00") == TxCheck::bad_target);           // diffusion
  CHECK(check("08 b5 09 03 0d 29") == TxCheck::bad_length);     // NN = 3, 2 octets
  CHECK(check("08 b5 09") == TxCheck::bad_length);
  CHECK(check("08 b5 09 11 0d 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00") ==
        TxCheck::bad_length);  // NN = 17 > 16
}

TEST_CASE("sonde : un octet 0x00 passe et une ligne tenue non", "[txguard]") {
  using observe::ProbeVerdict;
  constexpr uint32_t p = 50;  // us
  std::vector<char> s(120, 0);  // 6 ms
  auto verdict = [&] {
    std::vector<bool> b(s.begin(), s.end());
    bool arr[200];
    for (size_t i = 0; i < b.size(); ++i) arr[i] = b[i];
    return observe::probeVerdict(arr, b.size(), p);
  };
  CHECK(verdict() == ProbeVerdict::idle_ok);
  for (size_t i = 10; i < 10 + 75; ++i) s[i] = 1;  // 3,75 ms : octet 0x00
  CHECK(verdict() == ProbeVerdict::idle_ok);
  for (size_t i = 10; i < 10 + 95; ++i) s[i] = 1;  // 4,75 ms
  CHECK(verdict() == ProbeVerdict::held_low);
  CHECK(observe::probeVerdict(nullptr, 0, p) == ProbeVerdict::no_sample);
}

TEST_CASE("chien de garde : ligne dominante plus de 15 ms", "[txguard]") {
  observe::LowWatch w;
  CHECK_FALSE(w.feed(false, 0));
  CHECK_FALSE(w.feed(true, 1000));
  CHECK_FALSE(w.feed(true, 15000));
  CHECK_FALSE(w.feed(false, 15500));  // retour au repos : on repart de zero
  CHECK_FALSE(w.feed(true, 20000));
  CHECK_FALSE(w.feed(true, 35000));
  CHECK(w.feed(true, 35001));
}
