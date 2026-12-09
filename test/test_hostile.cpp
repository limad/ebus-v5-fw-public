// SPDX-License-Identifier: GPL-3.0-or-later
// Scenarios hostiles de bout en bout : bus virtuel de yuhu-/ebus (mode
// simulation) -> rappels de la bibliotheque -> glue -> detection et automate.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include <ebus/controller.hpp>
#include <ebus/utils.hpp>
#include <ebus/virtual_bus.hpp>

// En-tete interne du simulateur (injection d'octets bruts), comme les tests
// de yuhu-/ebus.
#include "platform/simulation/bus_simulator.hpp"

#include "bus_glue/observer.hpp"

using namespace std::chrono_literals;

namespace {

constexpr uint8_t kOwn = 0x37;
constexpr const char* kMigoMaster = "08b5100900000074ffff01ff00";

uint64_t nowMs() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

template <typename F>
bool waitFor(F pred, int ms) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    if (pred()) return true;
    std::this_thread::sleep_for(5ms);
  }
  return pred();
}

struct Zero : rescue::Random {
  uint32_t next() override { return 0; }
};

// Banc : un Controller en simulation qui ne fait qu'ecouter, comme la cible.
struct Bench {
  ebus::Controller controller;
  std::mutex mtx;
  std::vector<glue::Event> events;
  std::atomic<uint32_t> syns{0};
  std::atomic<uint64_t> last_syn{0};

  static ebus::EbusConfig config(bool syn_gen) {
    ebus::EbusConfig c;
    // Adresse 0x00 : en simulation le Controller joue aussi le generateur de
    // SYN (la chaudiere), periode 50 ms + 10 ms x adresse.
    c.runtime.address = 0x00;
    c.runtime.system_inquiry = false;
    c.runtime.system_response = false;
    c.runtime.device.scan_on_startup = false;
    c.runtime.bus.syn_gen = syn_gen;  // en simulation : quelqu'un doit
                                      // generer les SYN (la chaudiere)
    return c;
  }

  explicit Bench(bool syn_gen = true) : controller(config(syn_gen)) {
    controller.setProtocolCallback([this](const ebus::ProtocolInfo& info) {
      const glue::Event ev = glue::fromProtocolInfo(info);
      std::lock_guard<std::mutex> l(mtx);
      events.push_back(ev);
    });
    controller.setTraceCallback([this](const ebus::BusEventInfo& info) {
      if (glue::isSyn(info.byte)) {
        ++syns;
        last_syn = nowMs();
      }
    });
    REQUIRE(controller.start());
    REQUIRE(waitFor([&] { return controller.isRunning(); }, 1000));
  }
  ~Bench() { controller.stop(); }

  ebus::VirtualBus& vb() { return controller.getVirtualBus(); }

  std::vector<glue::Event> take() {
    std::lock_guard<std::mutex> l(mtx);
    std::vector<glue::Event> out;
    out.swap(events);
    return out;
  }

  // Attend le premier telegramme B510 vu par la detection (ou rien).
  rescue::Detection waitDetection(rescue::Rescue& r, int ms,
                                  int* errors = nullptr) {
    rescue::Detection found;
    waitFor(
        [&] {
          for (const auto& ev : take()) {
            if (getenv("HOSTILE_DEBUG"))
              fprintf(stderr, "ev kind=%d out=%d err=%d len=%d\n",
                      int(ev.kind), int(ev.outcome), int(ev.counts_as_error),
                      int(ev.len));
            if (errors && ev.counts_as_error) ++*errors;
            const auto d = glue::apply(ev, r, kOwn, nowMs());
            if (d.seen != rescue::Seen::none) found = d;
          }
          return found.seen != rescue::Seen::none;
        },
        ms);
    return found;
  }

  void injectRaw(const std::vector<uint8_t>& bytes) {
    auto& sim = vb();
    for (uint8_t b : bytes) sim.getSimulator().injectRawByte(b);
  }
};

std::vector<uint8_t> masterFrame(uint8_t qq, const char* payload_hex) {
  const auto seq = ebus::frameMaster(qq, ebus::toVector(payload_hex));
  return std::vector<uint8_t>(seq.data(), seq.data() + seq.size());
}

rescue::Params params() {
  rescue::Params p;
  p.own = kOwn;
  p.armed = true;
  p.setpoint_valid = true;
  p.simulation = true;
  return p;
}

}  // namespace

TEST_CASE("bus virtuel : MiGo acquitte = maitre actif", "[hostile]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  bench.vb().injectMasterSlaveMessage(0x10, kMigoMaster, "0101");
  const auto d = bench.waitDetection(r, 2000);
  CHECK(d.seen == rescue::Seen::foreign_ok);
  CHECK(d.source == 0x10);
}

TEST_CASE("bus virtuel : acquittement absent = tentative en echec",
          "[hostile]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  bench.vb().injectMasterMessage(0x10, kMigoMaster);  // personne n'acquitte
  const auto d = bench.waitDetection(r, 2000);
  CHECK(d.seen == rescue::Seen::foreign_failed);
  CHECK(d.source == 0x10);
}

TEST_CASE("bus virtuel : NAK puis reprise puis NAK = tentative en echec",
          "[hostile]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  REQUIRE(waitFor([&] { return bench.syns.load() > 2; }, 1000));
  auto frame = masterFrame(0x10, kMigoMaster);
  std::vector<uint8_t> raw = frame;
  raw.push_back(0xff);
  raw.insert(raw.end(), frame.begin(), frame.end());
  raw.push_back(0xff);
  bench.injectRaw(raw);
  const auto d = bench.waitDetection(r, 2000);
  CHECK(d.seen == rescue::Seen::foreign_failed);
}

TEST_CASE("bus virtuel : CRC faux ignore et compte comme erreur", "[hostile]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  REQUIRE(waitFor([&] { return bench.syns.load() > 2; }, 1000));
  auto frame = masterFrame(0x10, kMigoMaster);
  frame.back() ^= 0x01;  // CRC faux : la chaudiere refuse (NAK), le maitre
  std::vector<uint8_t> raw = frame;  // repete une fois, nouveau NAK
  raw.push_back(0xff);
  raw.insert(raw.end(), frame.begin(), frame.end());
  raw.push_back(0xff);
  bench.injectRaw(raw);
  int errors = 0;
  const auto d = bench.waitDetection(r, 800, &errors);
  CHECK(d.seen == rescue::Seen::none);
  CHECK(errors > 0);
}

TEST_CASE("bus virtuel : trame tronquee ignoree", "[hostile]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  REQUIRE(waitFor([&] { return bench.syns.load() > 2; }, 1000));
  auto frame = masterFrame(0x10, kMigoMaster);
  frame.resize(8);
  bench.injectRaw(frame);  // le SYN suivant coupe la trame
  const auto d = bench.waitDetection(r, 800);
  CHECK(d.seen == rescue::Seen::none);
  // Le bus reste exploitable ensuite.
  bench.vb().injectMasterSlaveMessage(0x10, kMigoMaster, "0101");
  CHECK(bench.waitDetection(r, 2000).seen == rescue::Seen::foreign_ok);
}

TEST_CASE("bus virtuel : collision puis reprise", "[hostile]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  REQUIRE(waitFor([&] { return bench.syns.load() > 2; }, 1000));
  bench.vb().getSimulator().injectCollision(0x10, 0x03);  // arbitrage simultane
  const auto d = bench.waitDetection(r, 500);
  CHECK(d.seen == rescue::Seen::none);
  bench.vb().injectMasterSlaveMessage(0x10, kMigoMaster, "0101");
  CHECK(bench.waitDetection(r, 2000).seen == rescue::Seen::foreign_ok);
}

TEST_CASE("bus virtuel : autres messages sans effet", "[hostile]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  bench.vb().injectMasterSlaveMessage(0x10, "08b5110101", "09010203040506070809");
  bench.vb().injectMasterSlaveMessage(0x31, "08b509030d0500", "0101");
  const auto d = bench.waitDetection(r, 800);
  CHECK(d.seen == rescue::Seen::none);
}

TEST_CASE("bus virtuel : sans SYN l'automate doute", "[hostile]") {
  Bench bench(false);  // aucun generateur de SYN
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  std::this_thread::sleep_for(1200ms);
  CHECK(bench.syns.load() == 0);
  if (bench.last_syn.load() != 0) r.onSyn(bench.last_syn.load());
  r.tick(nowMs());
  CHECK(r.state() == rescue::State::listen);
  CHECK(r.lastReason() == rescue::Reason::no_syn);
}

TEST_CASE("bus virtuel : maitre qui echoue en boucle puis alerte et reprise",
          "[hostile]") {
  // Temps reels raccourcis : borne d'echecs 1,5 s, fenetre 1 s.
  Bench bench;
  Zero rng;
  rescue::Params p = params();
  p.timing.foreign_fail_limit_ms = 1500;
  p.timing.takeover_ms = 1000;
  p.timing.jitter_max_ms = 0;
  rescue::Rescue r(p, rng, nowMs());
  int would = 0;
  const uint64_t start = nowMs();
  while (nowMs() - start < 4000) {
    bench.vb().injectMasterMessage(0x10, kMigoMaster);  // jamais acquitte
    for (int i = 0; i < 10; ++i) {
      std::this_thread::sleep_for(20ms);
      const uint64_t now = nowMs();
      for (const auto& ev : bench.take()) glue::apply(ev, r, kOwn, now);
      if (bench.last_syn.load() != 0) r.onSyn(bench.last_syn.load());
      if (r.tick(now) == rescue::Action::would_send) ++would;
    }
  }
  CHECK(r.foreignFailing());
  CHECK(would > 0);  // la fenetre normale a repris malgre les tentatives
}

TEST_CASE("bus virtuel : observation des reponses esclaves et des diffusions",
          "[hostile][observe]") {
  Bench bench;
  bench.vb().injectMasterSlaveMessage(0x31, "08b509030d0500", "0201ff");
  bench.vb().injectMasterMessage(0x10, "feb5050327000b");  // diffusion
  std::vector<glue::Event> seen;
  waitFor(
      [&] {
        for (const auto& ev : bench.take())
          if (ev.observed) seen.push_back(ev);
        return seen.size() >= 2;
      },
      2000);
  REQUIRE(seen.size() == 2);
  const auto& ms = seen[0];
  CHECK(ms.kind == glue::Event::Kind::telegram);
  REQUIRE(ms.len == 8);
  CHECK(ms.master[0] == 0x31);
  CHECK(ms.master[1] == 0x08);
  CHECK(ms.master[7] == 0x00);
  REQUIRE(ms.slave_len == 3);  // NN DB DB, sans CRC
  CHECK(ms.slave[0] == 0x02);
  CHECK(ms.slave[2] == 0xff);
  const auto& bc = seen[1];
  CHECK(bc.kind == glue::Event::Kind::ignore);  // le secours n'en fait rien
  CHECK(bc.master[1] == 0xfe);
  CHECK(bc.slave_len == 0);
}

// Revue Gemini : esclave muet apres l'ACK de la partie maitre (SYN a la
// place de NN). La bibliotheque doit retrouver le debut du telegramme suivant.
TEST_CASE("bus virtuel : esclave muet puis B510 du MiGo", "[hostile][gemini]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  auto raw = masterFrame(0x31, "08b509030d0500");
  raw.push_back(0x00);  // ACK de la chaudiere, puis rien : SYN
  raw.push_back(0xaa);
  bench.injectRaw(raw);
  bench.vb().injectMasterSlaveMessage(0x10, kMigoMaster, "0101");
  const auto d = bench.waitDetection(r, 2000);
  CHECK(d.seen == rescue::Seen::foreign_ok);
  CHECK(d.source == 0x10);
}

// Revue Codex : la vue maitre des erreurs est logique (createMaster la
// desechappe sur place). Un 0xA9 ou 0xAA logique ne doit pas faire manquer
// la tentative en echec.
TEST_CASE("bus virtuel : B510 sans acquittement avec A9/AA dans les donnees",
          "[hostile][codex]") {
  for (const char* payload : {"08b51009000000a9ffff01ff00", "08b51009000000aaffff01ff00"}) {
    Bench bench;
    Zero rng;
    rescue::Rescue r(params(), rng, nowMs());
    bench.vb().injectMasterMessage(0x10, payload);
    const auto d = bench.waitDetection(r, 2000);
    CHECK(d.seen == rescue::Seen::foreign_failed);
    CHECK(d.source == 0x10);
  }
}

// Revue Codex : NAK au premier essai, puis le maitre abandonne (SYN sans
// reprise). La tentative doit etre signalee en echec.
TEST_CASE("bus virtuel : NAK puis abandon = tentative en echec", "[hostile][codex]") {
  Bench bench;
  Zero rng;
  rescue::Rescue r(params(), rng, nowMs());
  REQUIRE(waitFor([&] { return bench.syns.load() > 2; }, 1000));
  auto raw = masterFrame(0x10, kMigoMaster);
  raw.push_back(0xff);  // NAK de la chaudiere
  raw.push_back(0xaa);  // SYN : pas de reprise
  bench.injectRaw(raw);
  const auto d = bench.waitDetection(r, 2000);
  CHECK(d.seen == rescue::Seen::foreign_failed);
  CHECK(d.source == 0x10);
}
