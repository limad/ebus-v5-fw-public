// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <memory>

#include "observe/log_ring.hpp"

using observe::LogEntry;
using observe::LogPersist;
using observe::LogRing;

namespace {
uint32_t pushStr(LogRing& r, uint64_t ms, char lvl, const char* tag,
                 const char* msg) {
  return r.push(ms, lvl, tag, strlen(tag), msg, strlen(msg));
}
}  // namespace

TEST_CASE("anneau : numerotation, ecrasement, lecture") {
  auto r = std::make_unique<LogRing>();
  REQUIRE(r->next() == 0);
  LogEntry e{};
  REQUIRE_FALSE(r->get(0, e));
  for (uint32_t i = 0; i < LogRing::kCap + 10; ++i)
    REQUIRE(pushStr(*r, i, 'I', "t", "m") == i);
  REQUIRE(r->next() == LogRing::kCap + 10);
  REQUIRE(r->first() == 10);
  REQUIRE_FALSE(r->get(9, e));
  REQUIRE(r->get(10, e));
  REQUIRE(e.index == 10);
  REQUIRE(e.ms == 10);
  REQUIRE_FALSE(r->get(r->next(), e));
}

TEST_CASE("anneau : texte tronque, retours a la ligne et controles retires") {
  auto r = std::make_unique<LogRing>();
  std::string longmsg(300, 'x');
  r->push(1, 'E', "un_tag_beaucoup_trop_long", 25, longmsg.c_str(),
          longmsg.size());
  LogEntry e{};
  REQUIRE(r->get(0, e));
  REQUIRE(strlen(e.tag) == sizeof e.tag - 1);
  REQUIRE(strlen(e.msg) == sizeof e.msg - 1);
  pushStr(*r, 2, 'Z', "t", "a\tb\r\n");
  REQUIRE(r->get(1, e));
  REQUIRE(e.level == 'I');  // niveau inconnu ramene a I
  REQUIRE(std::string(e.msg) == "a b");
}

TEST_CASE("persistance : relecture apres redemarrage, ordre et marque") {
  auto p = std::make_unique<LogPersist>();
  p->reset();
  auto before = std::make_unique<LogRing>();
  for (int i = 0; i < 20; ++i) {
    char m[8];
    snprintf(m, sizeof m, "m%d", i);
    pushStr(*before, static_cast<uint64_t>(i), 'W', "x", m);
    p->record(before->last());
  }
  auto after = std::make_unique<LogRing>();
  REQUIRE(p->restoreInto(*after) == LogPersist::kCap);
  LogEntry e{};
  REQUIRE(after->get(0, e));
  REQUIRE(std::string(e.msg) == "m4");  // les 16 dernieres : m4..m19
  REQUIRE((e.flags & observe::kPrevBoot) != 0);
  REQUIRE(after->get(15, e));
  REQUIRE(std::string(e.msg) == "m19");
  REQUIRE(e.index == 15);  // renumerotee dans le nouvel anneau
}

TEST_CASE("persistance : memoire quelconque ou ligne abimee rejetee") {
  auto p = std::make_unique<LogPersist>();
  std::memset(p.get(), 0xA5, sizeof *p);  // contenu apres mise sous tension
  auto r = std::make_unique<LogRing>();
  REQUIRE(p->restoreInto(*r) == 0);

  p->reset();
  auto src = std::make_unique<LogRing>();
  pushStr(*src, 1, 'E', "a", "bon");
  p->record(src->last());
  pushStr(*src, 2, 'E', "a", "abime");
  p->record(src->last());
  p->e[1].msg[0] = 'X';  // coupure pendant l'ecriture
  // magic valide mais next aberrant : borne a kCap lignes
  REQUIRE(p->restoreInto(*r) == 1);
  p->next = 0xFFFFFFF0u;
  auto r2 = std::make_unique<LogRing>();
  REQUIRE(p->restoreInto(*r2) <= LogPersist::kCap);
}

TEST_CASE("decoupage d'une ligne ESP-IDF") {
  observe::ParsedLine l;
  REQUIRE(observe::parseEspLine("W (12345) ebus-v5: B510 de 10 non acquitte\n", l));
  REQUIRE(l.level == 'W');
  REQUIRE(std::string(l.tag, l.tag_len) == "ebus-v5");
  REQUIRE(std::string(l.msg, l.msg_len) == "B510 de 10 non acquitte");
  REQUIRE(observe::parseEspLine("I (5) wifi:mode : sta\n", l));
  REQUIRE(std::string(l.tag, l.tag_len) == "wifi");
  REQUIRE(std::string(l.msg, l.msg_len) == "mode : sta");
  REQUIRE_FALSE(observe::parseEspLine("texte libre", l));
  REQUIRE(std::string(l.msg, l.msg_len) == "texte libre");
  REQUIRE_FALSE(observe::parseEspLine("I () x: y", l));
  REQUIRE_FALSE(observe::parseEspLine(nullptr, l));
}

TEST_CASE("anneau : effacement sans renumerotation") {
  auto r = std::make_unique<LogRing>();
  for (int i = 0; i < 5; ++i) pushStr(*r, 0, 'I', "t", "m");
  r->clear();
  LogEntry e{};
  REQUIRE(r->first() == 5);
  REQUIRE(r->next() == 5);
  REQUIRE_FALSE(r->get(4, e));
  REQUIRE(pushStr(*r, 0, 'I', "t", "apres") == 5);
  REQUIRE(r->get(5, e));
  for (uint32_t i = 0; i < LogRing::kCap * 2; ++i) pushStr(*r, 0, 'I', "t", "m");
  REQUIRE(r->first() == r->next() - LogRing::kCap);
}

TEST_CASE("anneau : coupure UTF-8 propre") {
  auto r = std::make_unique<LogRing>();
  const size_t n = sizeof(LogEntry::msg) - 1;
  std::string m(n - 1, 'a');
  m += "\xc3\xa9\xc3\xa9";  // « éé » : le premier tient en partie seulement
  r->push(0, 'I', "t", 1, m.c_str(), m.size());
  LogEntry e{};
  REQUIRE(r->get(0, e));
  REQUIRE(strlen(e.msg) == n - 1);  // le « é » entame est retire
  std::string m2(n - 2, 'a');
  m2 += "\xc3\xa9x";
  r->push(0, 'I', "t", 1, m2.c_str(), m2.size());
  REQUIRE(r->get(1, e));
  REQUIRE(std::string(e.msg) == std::string(n - 2, 'a') + "\xc3\xa9");
}
