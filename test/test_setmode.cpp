// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <string>

#include "rescue/setmode.hpp"

using namespace rescue;

namespace {

std::string hex(const uint8_t* p, size_t n) {
  std::string s;
  char b[3];
  for (size_t i = 0; i < n; ++i) {
    std::snprintf(b, sizeof b, "%02x", p[i]);
    s += b;
  }
  return s;
}

std::string enc(const SetModeFields& f, uint8_t ign) {
  uint8_t out[kPayloadLen] = {};
  REQUIRE(encodeSetMode(f, ign, out));
  return hex(out, kPayloadLen);
}

}  // namespace

// Vecteurs produits par « ebusctl encode -m » (ebusd 26.1 de la box, octets
// ignores a 00), 2026-12-09.
TEST_CASE("encodeur : vecteurs ebusd", "[setmode]") {
  SetModeFields a;  // auto;50.0;60.0;-;0;0;0;0;0;0
  a.flow_half = 100;
  a.dhw_half = 120;
  CHECK(enc(a, 0x00) == "006478ff00000000");

  SetModeFields b;  // auto;0.0;60.0;-;1;0;0;0;0;0
  b.flow_half = 0;
  b.dhw_half = 120;
  b.disablehc = true;
  CHECK(enc(b, 0x00) == "000078ff00010000");

  SetModeFields c;  // auto;61.5;55.0;-;0;1;1;0;0;0
  c.flow_half = 123;
  c.dhw_half = 110;
  c.disablehwctapping = true;
  c.escboostoff = true;
  CHECK(enc(c, 0x00) == "007b6eff00060000");

  SetModeFields d;  // auto;45;-;-;0;0;0;1;1;1
  d.flow_half = 90;
  d.remote_control_hc_pump = true;
  d.release_backup = true;
  d.release_cooling = true;
  CHECK(enc(d, 0x00) == "005affff00000007");
}

TEST_CASE("encodeur : ordre des bits de l'octet 8", "[setmode]") {
  SetModeFields f;
  f.flow_half = 90;
  f.remote_control_hc_pump = true;
  CHECK(enc(f, 0x00).substr(14) == "01");
  f.remote_control_hc_pump = false;
  f.release_backup = true;
  CHECK(enc(f, 0x00).substr(14) == "02");
  f.release_backup = false;
  f.release_cooling = true;
  CHECK(enc(f, 0x00).substr(14) == "04");
}

TEST_CASE("encodeur : trame reelle du MiGo (octets ignores a FF)", "[setmode]") {
  // 1008b5100900000074ffff01ff00 / 0101
  SetModeFields m;
  m.flow_half = 0;
  m.dhw_half = 116;  // 58 °C
  m.disablehc = true;
  CHECK(enc(m, 0xff) == "000074ffff01ff00");
}

TEST_CASE("encodeur : bornes des types", "[setmode]") {
  uint8_t out[kPayloadLen];
  SetModeFields f;
  f.flow_half = 200;  // 100 °C : limite D1C
  CHECK(encodeSetMode(f, 0, out));
  f.flow_half = 201;
  CHECK_FALSE(encodeSetMode(f, 0, out));
  f.flow_half = -2;
  CHECK_FALSE(encodeSetMode(f, 0, out));
  f.flow_half = kAbsent;
  f.hwcflow = 255;  // FF est reserve a « absent »
  CHECK_FALSE(encodeSetMode(f, 0, out));
}

TEST_CASE("requete pour enqueue()", "[setmode]") {
  SetModeFields f;
  f.flow_half = 90;
  uint8_t p[kPayloadLen], r[kRequestLen];
  REQUIRE(encodeSetMode(f, 0xff, p));
  buildRequest(p, r);
  CHECK(hex(r, kRequestLen) == "08b51009" "00" "005affffff00ff00");
}

TEST_CASE("politique de secours", "[setmode][policy]") {
  SetModeFields ok;
  ok.flow_half = 90;   // 45 °C
  ok.dhw_half = 116;   // 58 °C
  CHECK(validateRescueSetpoint(ok) == SetpointError::ok);

  // Le vecteur n° 2 est encodable mais refuse par la politique.
  SetModeFields v2;
  v2.flow_half = 0;
  v2.dhw_half = 120;
  v2.disablehc = true;
  uint8_t out[kPayloadLen];
  CHECK(encodeSetMode(v2, 0, out));
  CHECK(validateRescueSetpoint(v2) != SetpointError::ok);

  SetModeFields f = ok;
  f.disablehc = true;
  CHECK(validateRescueSetpoint(f) == SetpointError::disablehc_set);
  f = ok;
  f.hcmode = 1;
  CHECK(validateRescueSetpoint(f) == SetpointError::mode_not_auto);
  f.hcmode = 2;
  CHECK(validateRescueSetpoint(f) == SetpointError::mode_not_auto);
  f = ok;
  f.flow_half = kAbsent;
  CHECK(validateRescueSetpoint(f) == SetpointError::flow_missing);
  f.flow_half = 39;  // 19,5 °C
  CHECK(validateRescueSetpoint(f) == SetpointError::flow_out_of_range);
  f.flow_half = 40;
  CHECK(validateRescueSetpoint(f) == SetpointError::ok);
  f.flow_half = 160;
  CHECK(validateRescueSetpoint(f) == SetpointError::ok);
  f.flow_half = 161;
  CHECK(validateRescueSetpoint(f) == SetpointError::flow_out_of_range);
  f = ok;
  f.dhw_half = kAbsent;
  CHECK(validateRescueSetpoint(f) == SetpointError::ok);
  f.dhw_half = 140;
  CHECK(validateRescueSetpoint(f) == SetpointError::dhw_out_of_range);
  f = ok;
  f.hwcflow = 50;
  CHECK(validateRescueSetpoint(f) == SetpointError::hwcflow_set);
  f = ok;
  f.release_cooling = true;
  CHECK(validateRescueSetpoint(f) == SetpointError::reserved_bits_set);
}
