// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "ota_policy/ota_policy.hpp"

using ota::Verdict;

TEST_CASE("projet et variante de l'image recue", "[ota]") {
  CHECK(ota::check("ebus-v5-fw", "657a057-lo", true) == Verdict::ok);
  CHECK(ota::check("ebus-v5-fw", "657a057-dirty-lo", true) == Verdict::ok);
  // Une image qui emet ne s'installe pas par le reseau sur une LISTEN_ONLY.
  CHECK(ota::check("ebus-v5-fw", "657a057", true) == Verdict::listen_only_required);
  CHECK(ota::check("ebus-v5-fw", "657a057-lox", true) == Verdict::listen_only_required);
  CHECK(ota::check("ebus-v5-fw", "", true) == Verdict::listen_only_required);
  CHECK(ota::check("ebus-v5-fw", "657a057", false) == Verdict::ok);
  CHECK(ota::check("autre", "x-lo", true) == Verdict::wrong_project);
  CHECK(ota::check("ebus-v5-fw2", "x-lo", false) == Verdict::wrong_project);
  CHECK(ota::check("", "x-lo", false) == Verdict::wrong_project);
}

TEST_CASE("champs de 32 octets sans terminateur", "[ota]") {
  char version[32];
  for (char& c : version) c = 'a';
  version[29] = '-';
  version[30] = 'l';
  version[31] = 'o';
  CHECK(ota::isListenOnlyVersion(version));
  char project[33] = "ebus-v5-fw";
  CHECK(ota::check(project, version, true) == Verdict::ok);
}

TEST_CASE("jeton", "[ota]") {
  CHECK(ota::tokenEquals("abc", 3, "abc", 3));
  CHECK_FALSE(ota::tokenEquals("abc", 3, "abd", 3));
  CHECK_FALSE(ota::tokenEquals("abc", 3, "abcd", 4));
  CHECK_FALSE(ota::tokenEquals("", 0, "", 0));  // jeton vide : jamais
}

TEST_CASE("validation ou retour arriere d'une nouvelle image", "[ota]") {
  using ota::Boot;
  CHECK(ota::pendingImage(10'000, true, true) == Boot::wait);
  CHECK(ota::pendingImage(60'000, true, true) == Boot::validate);
  CHECK(ota::pendingImage(60'000, true, false) == Boot::wait);
  CHECK(ota::pendingImage(179'999, false, true) == Boot::wait);
  CHECK(ota::pendingImage(180'000, false, true) == Boot::rollback);
  CHECK(ota::pendingImage(180'000, true, true) == Boot::validate);
}
