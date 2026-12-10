// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <memory>
#include <vector>

#include "observe/traffic.hpp"

using observe::TrafficStats;

namespace {
// MiGo (10) -> chaudiere (08) SetMode B510, 9 octets de donnees.
const uint8_t kSetMode[] = {0x10, 0x08, 0xb5, 0x10, 0x09, 0x00, 0x00, 0x00,
                            0x78, 0xff, 0xff, 0x01, 0xff, 0x00};
const uint8_t kRead0d[] = {0x31, 0x08, 0xb5, 0x09, 0x03, 0x0d, 0x1b, 0x00};
const uint8_t kWrite0e[] = {0x31, 0x08, 0xb5, 0x09, 0x04, 0x0e, 0x1b, 0x00, 0x01};
}  // namespace

TEST_CASE("adresses de maitre", "[traffic]") {
  CHECK(observe::isMasterAddr(0x10));
  CHECK(observe::isMasterAddr(0x31));
  CHECK(observe::isMasterAddr(0x03));
  CHECK(observe::isMasterAddr(0xff));
  CHECK_FALSE(observe::isMasterAddr(0x08));
  CHECK_FALSE(observe::isMasterAddr(0x15));
  CHECK_FALSE(observe::isMasterAddr(0x64));
}

TEST_CASE("classes d'intervalles", "[traffic]") {
  CHECK(observe::trafficBucket(0) == 0);
  CHECK(observe::trafficBucket(5000) == 0);
  CHECK(observe::trafficBucket(5001) == 1);
  CHECK(observe::trafficBucket(60000) == 3);
  CHECK(observe::trafficBucket(900000) == 6);
  CHECK(observe::trafficBucket(900001) == 7);
}

TEST_CASE("periode, trous et histogramme", "[traffic]") {
  auto t = std::make_unique<TrafficStats>();
  t->beginBoot();
  uint64_t ms = 1000;
  uint32_t ep = 1'800'000'000;
  REQUIRE(t->record(kSetMode, sizeof kSetMode, false, ms, ep));
  const uint32_t steps[] = {10'000, 10'000, 12'000, 300'000, 10'000, 3'600'000};
  for (uint32_t d : steps) {
    ms += d;
    ep += d / 1000;
    REQUIRE(t->record(kSetMode, sizeof kSetMode, false, ms, ep));
  }
  REQUIRE(t->size() == 1);
  const auto& e = t->at(0);
  CHECK(e.qq == 0x10);
  CHECK(e.op == observe::kNoOp);
  CHECK(e.count == 7);
  CHECK(e.n_dt == 6);
  CHECK(e.min_dt_ms == 10'000);
  CHECK(e.max_dt_ms == 3'600'000);
  CHECK(e.sum_dt_ms == 3'942'000);
  CHECK(e.hist[1] == 4);  // <= 15 s
  CHECK(e.hist[5] == 1);  // <= 300 s
  CHECK(e.hist[7] == 1);  // > 900 s
  CHECK(e.gaps[0].ms == 3'600'000);
  CHECK(e.gaps[0].end_s == ep);
  CHECK(e.gaps[1].ms == 300'000);
  CHECK(e.gaps[2].ms == 12'000);
  CHECK(e.first_s == 1'800'000'000);
  CHECK(e.last_s == ep);
}

TEST_CASE("lecture et ecriture B509 sont distinguees", "[traffic]") {
  auto t = std::make_unique<TrafficStats>();
  t->beginBoot();
  t->record(kRead0d, sizeof kRead0d, false, 1, 0);
  t->record(kWrite0e, sizeof kWrite0e, false, 2, 0);
  t->record(kRead0d, sizeof kRead0d, false, 3, 0);
  REQUIRE(t->size() == 2);
  CHECK(t->at(0).op == 0x0d);
  CHECK(t->at(0).count == 2);
  CHECK(t->at(1).op == 0x0e);
}

TEST_CASE("erreurs, adresses invalides, trop court", "[traffic]") {
  auto t = std::make_unique<TrafficStats>();
  t->beginBoot();
  const uint8_t absent[] = {0x03, 0x64, 0xb5, 0x12, 0x02, 0x02, 0x64};
  CHECK(t->record(absent, sizeof absent, true, 1, 0));
  const uint8_t bad[] = {0x08, 0x10, 0xb5, 0x10, 0x00};
  CHECK_FALSE(t->record(bad, sizeof bad, false, 2, 0));
  CHECK_FALSE(t->record(kSetMode, 3, false, 3, 0));
  REQUIRE(t->size() == 1);
  CHECK(t->at(0).errs == 1);
  CHECK(t->at(0).count == 0);
}

TEST_CASE("pas d'intervalle a travers un redemarrage", "[traffic]") {
  auto t = std::make_unique<TrafficStats>();
  t->beginBoot();
  t->record(kSetMode, sizeof kSetMode, false, 1000, 100);
  t->record(kSetMode, sizeof kSetMode, false, 11000, 110);
  t->addObserved(60, 110);
  std::vector<uint8_t> blob(TrafficStats::kMaxBlob);
  const size_t n = t->serialize(blob.data(), blob.size());
  REQUIRE(n > 0);

  auto u = std::make_unique<TrafficStats>();
  REQUIRE(u->restore(blob.data(), n));
  u->beginBoot();
  // Nouveau demarrage : horloge monotone repartie de zero.
  u->record(kSetMode, sizeof kSetMode, false, 500, 5000);
  u->record(kSetMode, sizeof kSetMode, false, 10500, 5010);
  REQUIRE(u->size() == 1);
  const auto& e = u->at(0);
  CHECK(e.count == 4);
  CHECK(e.n_dt == 2);  // 10 s avant, 10 s apres ; pas le trou du redemarrage
  CHECK(e.max_dt_ms == 10'000);
  CHECK(u->header().boots == 2);
  CHECK(u->header().observed_s == 60);
  CHECK(u->header().since_s == 110);
}

TEST_CASE("restauration refusee si le blob est incoherent", "[traffic]") {
  auto t = std::make_unique<TrafficStats>();
  t->beginBoot();
  t->record(kSetMode, sizeof kSetMode, false, 1, 0);
  std::vector<uint8_t> blob(TrafficStats::kMaxBlob);
  const size_t n = t->serialize(blob.data(), blob.size());
  auto u = std::make_unique<TrafficStats>();
  CHECK_FALSE(u->restore(blob.data(), n - 1));
  CHECK_FALSE(u->restore(blob.data(), 4));
  blob[0] ^= 1;
  CHECK_FALSE(u->restore(blob.data(), n));
  CHECK(u->size() == 0);
  CHECK(t->serialize(blob.data(), 10) == 0);
}

TEST_CASE("table pleine : debordement compte avec la derniere cle", "[traffic]") {
  auto t = std::make_unique<TrafficStats>();
  t->beginBoot();
  uint8_t m[] = {0x31, 0x00, 0xb5, 0x00, 0x00};
  for (size_t i = 0; i < observe::kTrafficCap; ++i) {
    m[3] = static_cast<uint8_t>(i);
    REQUIRE(t->record(m, sizeof m, false, i, 0));
  }
  m[1] = 0x15;
  CHECK_FALSE(t->record(m, sizeof m, false, 99, 0));
  CHECK(t->header().overflow == 1);
  CHECK(t->header().overflow_key[1] == 0x15);
  t->clear(42);
  CHECK(t->size() == 0);
  CHECK(t->header().since_s == 42);
}
