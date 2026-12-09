// SPDX-License-Identifier: GPL-3.0-or-later
// Scenarios de la classe Automaton de docs/secours_pizero/test_ebus_rescue.py,
// transposes, plus les cas propres au firmware (conception §4).
#include <catch2/catch_test_macros.hpp>
#include <functional>
#include <vector>

#include "rescue/automaton.hpp"

using namespace rescue;

namespace {

constexpr uint64_t S = 1000;  // ms

struct FixedRng : Random {
  explicit FixedRng(uint32_t ms) : value(ms) {}
  uint32_t next() override { return value; }
  uint32_t value;
};

// Bus partage simule. Chaque seconde : SYN (sauf coupure), puis tick de
// chaque instance ; un envoi reussi est vu acquitte par les autres.
struct Net {
  struct Node {
    Rescue* r;
    uint8_t own;
    int sent = 0;       // trames reellement emises
    int would = 0;      // simulation
    bool send_ok = true;
    bool result = true;  // le resultat de l'envoi revient-il ?
  };
  std::vector<Node> nodes;
  uint64_t now = 1000 * S;
  bool syn = true;
  std::function<void(uint64_t)> each;

  Node& add(Rescue& r, uint8_t own) {
    nodes.push_back({&r, own});
    return nodes.back();
  }

  void emit(uint8_t src, bool acked = true) {
    for (auto& n : nodes) {
      Detection d;
      d.source = src;
      if (src == n.own)
        d.seen = acked ? Seen::own_ok : Seen::own_failed;
      else
        d.seen = acked ? Seen::foreign_ok : Seen::foreign_failed;
      n.r->onDetection(d, now);
    }
  }

  void run(uint64_t seconds) {
    for (uint64_t i = 0; i < seconds; ++i) {
      for (auto& n : nodes) {
        if (syn) n.r->onSyn(now);
        const Action a = n.r->tick(now);
        if (a == Action::would_send) ++n.would;
        if (a == Action::send) {
          ++n.sent;
          if (n.send_ok) emit(n.own);
          if (n.result) n.r->onSendResult(n.send_ok, now);
        }
      }
      if (each) each(now);
      now += S;
    }
  }
};

Params armed(bool simulation = false) {
  Params p;
  p.own = 0x37;
  p.armed = true;
  p.setpoint_valid = true;
  p.simulation = simulation;
  return p;
}

}  // namespace

// --- Scenarios du modele Python -------------------------------------------

TEST_CASE("attend la fenetre complete puis prend le relais", "[automaton]") {
  Net net;
  FixedRng rng(30 * S);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(300);
  CHECK(r.state() == State::listen);
  CHECK(n.sent == 0);
  net.run(40);
  CHECK(r.state() == State::active);
  CHECK(n.sent > 0);
}

TEST_CASE("MiGo present : jamais d'emission", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.each = [&](uint64_t t) {
    if ((t / S) % 10 == 0) net.emit(0x10);
  };
  net.run(3600);
  CHECK(n.sent == 0);
}

TEST_CASE("trame etrangere : arret immediat", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(320);
  REQUIRE(r.state() == State::active);
  net.emit(0x10);
  CHECK(r.state() == State::listen);
  CHECK(r.lastReason() == Reason::foreign_master);
  const int sent = n.sent;
  net.each = [&](uint64_t t) {
    if ((t / S) % 10 == 0) net.emit(0x10);
  };
  net.run(200);
  CHECK(n.sent == sent);
}

TEST_CASE("doute (plus de SYN) : silence et nouvelle fenetre", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(320);
  REQUIRE(r.state() == State::active);
  net.syn = false;
  net.run(6);
  CHECK(r.state() == State::listen);
  CHECK(r.lastReason() == Reason::no_syn);
  net.syn = true;
  const int sent = n.sent;
  net.run(290);
  CHECK(n.sent == sent);
  net.run(30);
  CHECK(n.sent > sent);
}

TEST_CASE("redemarrage : fenetre complete meme arme", "[automaton]") {
  // Equivalent firmware de « compteurs grab en baisse » : l'armement est
  // conserve (NVS), mais chaque demarrage repart en ecoute complete.
  Net net;
  FixedRng rng(0);
  Rescue before(armed(), rng, net.now);
  net.add(before, 0x37);
  net.run(320);
  REQUIRE(before.state() == State::active);

  Net net2;
  net2.now = net.now;
  Rescue after(armed(), rng, net2.now);
  auto& n = net2.add(after, 0x37);
  CHECK(after.state() == State::listen);
  CHECK(after.lastReason() == Reason::boot);
  net2.run(299);
  CHECK(n.sent == 0);
  net2.run(5);
  CHECK(n.sent > 0);
}

TEST_CASE("envoi en echec : silence", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  n.send_ok = false;
  net.run(320);
  CHECK(r.state() == State::listen);
  CHECK(r.lastReason() == Reason::send_failed);
  CHECK(n.sent == 1);
}

TEST_CASE("resultat d'envoi absent : silence", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  n.result = false;
  net.run(330);
  CHECK(r.state() == State::listen);
  CHECK(r.lastReason() == Reason::send_result_missing);
  CHECK(n.sent == 1);
}

TEST_CASE("la pause laisse le regulateur PHP reprendre", "[automaton]") {
  // PHP simule : emet (0x31) toutes les 9 s si aucune trame etrangere (pour
  // lui : les notres) depuis 165 s, pire cas calcule.
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  bool php_on = false;
  int php_sent = 0;
  int seen = -1;
  uint64_t php_last_foreign = net.now;
  net.each = [&](uint64_t t) {
    if (n.sent != seen) {
      seen = n.sent;
      php_last_foreign = t;
    }
    if (php_on && t - php_last_foreign >= 165 * S && (t / S) % 9 == 0) {
      net.emit(0x31);
      ++php_sent;
    }
  };
  net.run(700);  // PHP eteint : le secours a pris la main
  CHECK(r.state() == State::active);
  php_on = true;
  net.run(1200);  // la box revient : elle reprend pendant une pause
  CHECK(php_sent > 0);
  CHECK(r.state() == State::listen);
  const int sent = n.sent;
  net.run(1200);
  CHECK(n.sent == sent);
}

TEST_CASE("ecart maximal sans consigne sous 300 s", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(360);
  uint64_t last = net.now, gap = 0;
  int count = n.sent;
  net.each = [&](uint64_t t) {
    if (n.sent != count) {
      gap = std::max(gap, t - last);
      last = t;
      count = n.sent;
    }
  };
  net.run(4 * 3600);
  CHECK(gap < 300 * S);  // chaudiere : retour en autonome a ~840 s
}

TEST_CASE("deux instances convergent vers un seul emetteur", "[automaton]") {
  Net net;
  FixedRng rng_a(0), rng_b(0);
  Params pb = armed();
  pb.own = 0x77;
  Rescue a(armed(), rng_a, net.now);
  Rescue b(pb, rng_b, net.now);
  net.add(a, 0x37);
  net.add(b, 0x77);
  rng_b.value = 25 * S;  // tirage different au prochain retour en ecoute
  net.run(3 * 3600);
  const int la = net.nodes[0].sent, lb = net.nodes[1].sent;
  net.run(600);
  const bool a_sends = net.nodes[0].sent > la;
  const bool b_sends = net.nodes[1].sent > lb;
  CHECK(a_sends != b_sends);
}

TEST_CASE("simulation : l'etat suit, rien n'est emis", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(true), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(3600);
  CHECK(n.sent == 0);
  CHECK(n.would > 0);
  CHECK((r.state() == State::active || r.state() == State::pause));
}

TEST_CASE("sans consigne valide : jamais en emission", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Params p = armed();
  p.setpoint_valid = false;
  Rescue r(p, rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(3600);
  CHECK(r.state() == State::listen);
  CHECK(n.sent == 0);
}

// --- Cas propres au firmware ------------------------------------------------

TEST_CASE("non arme : jamais d'emission", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Params p = armed();
  p.armed = false;
  Rescue r(p, rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(3600);
  CHECK(n.sent == 0);
  CHECK(r.state() == State::listen);
}

TEST_CASE("armement : nouvelle fenetre complete", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Params p = armed();
  p.armed = false;
  Rescue r(p, rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(1000);
  r.setArmed(true, net.now);
  net.run(299);
  CHECK(n.sent == 0);
  net.run(5);
  CHECK(n.sent > 0);
}

TEST_CASE("desarmement immediat", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(320);
  REQUIRE(r.state() == State::active);
  r.setArmed(false, net.now);
  CHECK(r.state() == State::listen);
  const int sent = n.sent;
  net.run(3600);
  CHECK(n.sent == sent);
}

TEST_CASE("consigne invalidee en emission : retour a l'ecoute", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  net.add(r, 0x37);
  net.run(320);
  REQUIRE(r.state() == State::active);
  r.setSetpointValid(false, net.now);
  CHECK(r.state() == State::listen);
  CHECK(r.lastReason() == Reason::setpoint_invalid);
}

TEST_CASE("maitre etranger qui echoue : borne a 600 s puis alerte",
          "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  // Un MiGo en panne tente toutes les 10 s sans jamais etre acquitte.
  net.each = [&](uint64_t t) {
    if ((t / S) % 10 == 0) net.emit(0x10, false);
  };
  net.run(590);
  CHECK(n.sent == 0);  // ses tentatives nous font taire
  CHECK_FALSE(r.foreignFailing());
  net.run(20);
  CHECK(r.foreignFailing());  // au-dela de 600 s : ignore, alerte
  net.run(310);
  CHECK(n.sent > 0);  // la fenetre normale a repris
  // Il se retablit : maitre actif, on se tait, l'alerte tombe.
  net.each = nullptr;
  net.emit(0x10, true);
  CHECK(r.state() == State::listen);
  CHECK_FALSE(r.foreignFailing());
}

TEST_CASE("taux d'erreurs de protocole : doute", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  net.add(r, 0x37);
  net.run(320);
  REQUIRE(r.state() == State::active);
  for (int i = 0; i < 30; ++i) r.onProtocolError(net.now);
  CHECK(r.state() == State::active);  // seuil non depasse
  r.onProtocolError(net.now);
  CHECK(r.state() == State::listen);
  CHECK(r.lastReason() == Reason::error_rate);
}

TEST_CASE("DEFAUT verrouille jusqu'a intervention", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(320);
  r.enterFault(net.now);
  CHECK(r.state() == State::fault);
  const int sent = n.sent;
  r.onProtocolError(net.now);
  r.setArmed(false, net.now);
  r.setArmed(true, net.now);
  net.run(3600);
  CHECK(r.state() == State::fault);
  CHECK(n.sent == sent);
  r.clearFault(net.now);
  CHECK(r.state() == State::listen);
  net.run(299);
  CHECK(n.sent == sent);  // fenetre complete apres l'intervention
}

TEST_CASE("aucune trame tant qu'un envoi attend son resultat", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  net.run(0);
  for (uint64_t t = 0; t < 301; ++t) {
    r.onSyn(net.now);
    r.tick(net.now);
    net.now += S;
  }
  REQUIRE(r.state() == State::active);
  // Le dernier tick a demande un envoi ; sans resultat, pas de second envoi.
  net.now += 1;
  r.onSyn(net.now);
  CHECK(r.tick(net.now) == Action::none);
}


TEST_CASE("evenements perdus : silence complet", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(320);
  REQUIRE(r.state() == State::active);
  r.onEventsLost(net.now);
  CHECK(r.state() == State::listen);
  CHECK(r.lastReason() == Reason::events_lost);
  const int sent = n.sent;
  net.run(299);
  CHECK(n.sent == sent);  // fenetre complete avant de reprendre
  net.run(2);
  CHECK(r.state() == State::active);
}

TEST_CASE("horloge qui recule : silence et fenetre complete", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  auto& n = net.add(r, 0x37);
  net.run(320);
  REQUIRE(r.state() == State::active);
  const int sent = n.sent;
  net.now -= 100 * S;  // recul de 100 s
  r.onSyn(net.now);
  CHECK(r.tick(net.now) == Action::none);
  CHECK(r.state() == State::listen);
  CHECK(r.lastReason() == Reason::clock_backwards);
  net.run(299);
  CHECK(n.sent == sent);
  net.run(2);
  CHECK(r.state() == State::active);
}

TEST_CASE("horloge qui recule en DEFAUT : reste en DEFAUT", "[automaton]") {
  Net net;
  FixedRng rng(0);
  Rescue r(armed(), rng, net.now);
  net.run(10);
  r.enterFault(net.now);
  net.now -= 5 * S;
  r.tick(net.now);
  CHECK(r.state() == State::fault);
}
