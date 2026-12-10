// SPDX-License-Identifier: GPL-3.0-or-later
// Paquet EBB1 (paquet reel de la box : test/data/defs_box.bin) et cache.
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "defs/bundle.hpp"
#include "defs/cache.hpp"
#include "defs/sha256.hpp"

namespace {

std::vector<uint8_t> loadFile(const char* path) {
  std::ifstream f(path, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

std::vector<uint8_t> hex(const char* s) {
  std::vector<uint8_t> v;
  for (size_t i = 0; s[i] && s[i + 1]; i += 2)
    v.push_back(static_cast<uint8_t>(std::stoi(std::string(s + i, 2), nullptr, 16)));
  return v;
}

std::string toHex(const uint8_t* d, size_t n) {
  static const char* k = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    s += k[d[i] >> 4];
    s += k[d[i] & 15];
  }
  return s;
}

const std::vector<uint8_t>& box() {
  static const std::vector<uint8_t> b = loadFile(DATA_DIR "/defs_box.bin");
  return b;
}

}  // namespace

TEST_CASE("sha256 : vecteurs FIPS") {
  uint8_t d[32];
  defs::sha256(reinterpret_cast<const uint8_t*>("abc"), 3, d);
  REQUIRE(toHex(d, 32) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  defs::sha256(nullptr, 0, d);
  REQUIRE(toHex(d, 32) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  std::string m(1000, 'a');
  defs::Sha256 s;
  for (int i = 0; i < 1000; ++i) s.update(reinterpret_cast<const uint8_t*>(m.data()), m.size());
  s.finish(d);  // 10^6 « a »
  REQUIRE(toHex(d, 32) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("paquet reel : ouverture et contenu") {
  REQUIRE(box().size() > 1000);
  defs::Bundle b;
  REQUIRE(b.open(box().data(), box().size()) == defs::Error::ok);
  REQUIRE(b.messageCount() >= 400);
  REQUIRE(b.circuitCount() >= 10);
  REQUIRE(std::string(b.meta()).find("sha256_json") != std::string::npos);
  const int sm = b.find("ordres", "SETMODE", true);
  REQUIRE(sm >= 0);
  const defs::MsgView m = b.message(static_cast<uint16_t>(sm));
  REQUIRE(std::string(m.circuit) == "Ordres");
  REQUIRE((m.flags & defs::kMsgWrite) != 0);
  REQUIRE(m.has_zz);
  REQUIRE(m.zz == 0x08);
  REQUIRE(toHex(m.id, m.id_len) == "b51000");
  REQUIRE(b.find("bai", "absent", false) == -1);
  // tous les circuits couvrent tous les messages, dans l'ordre
  uint32_t total = 0;
  for (uint16_t c = 0; c < b.circuitCount(); ++c) {
    REQUIRE(b.circuitFirst(c) == total);
    total += b.circuitSize(c);
  }
  REQUIRE(total == b.messageCount());
}

TEST_CASE("paquet reel : SetMode du MiGo reconnu et decode") {
  defs::Bundle b;
  REQUIRE(b.open(box().data(), box().size()) == defs::Error::ok);
  const auto master = hex("1008b5100900000078ffff05ff00");
  uint16_t found[8];
  const size_t n = b.match(master.data(), master.size(), found, 8);
  REQUIRE(n >= 1);
  bool setmode = false;
  for (size_t i = 0; i < n && i < 8; ++i) {
    const defs::MsgView m = b.message(found[i]);
    if (std::string(m.name) != "SetMode") continue;
    setmode = true;
    codec::Field fields[32];
    static codec::ValueName vals[32][defs::kMaxValues];
    std::vector<std::string> names;
    for (uint8_t k = 0; k < m.field_count; ++k) {
      defs::FieldView fv;
      REQUIRE(b.field(m, k, fv, vals[k], defs::kMaxValues));
      fields[k] = fv.field;
      names.push_back(fv.name);
    }
    defs::Cache cache;
    cache.update(m.index, m.id_len - 2u, master.data(), master.size(), nullptr, 0, 1000);
    defs::CacheEntry e;
    REQUIRE(cache.get(m.index, e));
    REQUIRE(e.qq == 0x10);
    REQUIRE(toHex(e.m, e.mlen) == "000078ffff05ff00");
    codec::Value out[32];
    REQUIRE(codec::decode(fields, m.field_count, true, e.m, e.mlen, out) == codec::Result::Ok);
    REQUIRE(names[1] == "flowtempdesired");
    REQUIRE(out[1].kind == codec::Kind::Number);
    REQUIRE(out[1].number == 0.0);
    REQUIRE(names[2] == "hwctempdesired");
    REQUIRE(out[2].number == 60.0);
    REQUIRE(out[3].kind == codec::Kind::Absent);  // hwcflowtempdesired = ff
    REQUIRE(names[5] == "disablehc");
    REQUIRE(out[5].raw == 1);
    REQUIRE(names[7] == "escboostoff");
    REQUIRE(out[7].raw == 1);
  }
  REQUIRE(setmode);
  // mauvaise cible : rien
  auto other = master;
  other[1] = 0x15;
  for (size_t i = 0; i < b.match(other.data(), other.size(), found, 8) && i < 8; ++i)
    REQUIRE(std::string(b.message(found[i]).name) != "SetMode");
}

TEST_CASE("paquet : corruption refusee, sans jamais sortir du tampon") {
  defs::Bundle b;
  auto data = box();
  data[data.size() - 3] ^= 0x40;
  REQUIRE(b.open(data.data(), data.size()) == defs::Error::digest);
  REQUIRE_FALSE(b.valid());
  REQUIRE(b.open(data.data(), 10) == defs::Error::too_short);
  auto bad = box();
  bad[0] = 'X';
  REQUIRE(b.open(bad.data(), bad.size()) == defs::Error::magic);
  REQUIRE(b.open(box().data(), box().size() - 1) == defs::Error::length);
  // Mutations aleatoires sans controle d'empreinte : la validation doit
  // refuser ou accepter, jamais lire hors du tampon (lance sous ASan en CI).
  std::mt19937 rng(42);
  int accepted = 0;
  for (int t = 0; t < 3000; ++t) {
    auto m = box();
    for (int k = 0; k < 3; ++k) {
      std::uniform_int_distribution<size_t> pos(8, m.size() - 1);
      m[pos(rng)] = static_cast<uint8_t>(rng());
    }
    // la taille annoncee doit rester juste pour aller plus loin
    if (b.open(m.data(), m.size(), false) == defs::Error::ok) {
      ++accepted;
      for (uint16_t i = 0; i < b.messageCount(); ++i) {
        const defs::MsgView mv = b.message(i);
        codec::ValueName vals[defs::kMaxValues];
        for (uint8_t k = 0; k < mv.field_count; ++k) {
          defs::FieldView fv;
          REQUIRE(b.field(mv, k, fv, vals, defs::kMaxValues));
          REQUIRE(std::strlen(fv.name) < 4096);
        }
      }
    }
  }
  REQUIRE(accepted >= 0);
}

TEST_CASE("cache : mise a jour, depassement, donnees esclave") {
  defs::Cache c;
  const auto mst = hex("3108b5090329cb01");
  const auto slv = hex("03aabbcc");
  c.update(7, 1, mst.data(), mst.size(), slv.data(), slv.size(), 5);
  defs::CacheEntry e;
  REQUIRE(c.get(7, e));
  REQUIRE(toHex(e.m, e.mlen) == "cb01");
  REQUIRE(toHex(e.s, e.slen) == "aabbcc");
  REQUIRE(e.count == 1);
  const uint32_t s1 = e.seq;
  REQUIRE(s1 == c.seq());
  c.update(7, 1, mst.data(), mst.size(), slv.data(), slv.size(), 7);  // identique
  REQUIRE(c.get(7, e));
  REQUIRE(e.seq == s1);
  REQUIRE(c.at(0).msg == 7);
  c.update(7, 1, mst.data(), mst.size(), nullptr, 0, 9);  // reponse disparue
  REQUIRE(c.get(7, e));
  REQUIRE(e.seq > s1);
  REQUIRE(e.count == 3);
  REQUIRE(e.slen == 0);
  REQUIRE(e.last_ms == 9);
  // NN plus long que la trame : ignore
  const auto bad = hex("3108b50909");
  c.update(8, 0, bad.data(), bad.size(), nullptr, 0, 1);
  REQUIRE_FALSE(c.get(8, e));
  for (uint16_t i = 100; i < 100 + defs::Cache::kSlots; ++i)
    c.update(i, 0, mst.data(), mst.size(), nullptr, 0, 1);
  REQUIRE(c.used() == defs::Cache::kSlots);
  REQUIRE(c.overflow() == 1);
  c.clear();
  REQUIRE_FALSE(c.get(7, e));
}

TEST_CASE("paquet : chaine sans fin et vue forgee refusees") {
  defs::Bundle b;
  auto data = box();
  // Reservoir : remplace le NUL final par un octet non nul -> refuse.
  data[data.size() - 1] = 'x';
  REQUIRE(b.open(data.data(), data.size(), false) == defs::Error::layout);
  REQUIRE(b.open(box().data(), box().size()) == defs::Error::ok);
  defs::MsgView forged = b.message(0);
  forged.first_field = 60000;  // forge : ignore, bornes relues dans le paquet
  forged.field_count = 200;
  codec::ValueName vals[defs::kMaxValues];
  defs::FieldView fv;
  const defs::MsgView real = b.message(0);
  REQUIRE(b.field(forged, 0, fv, vals, defs::kMaxValues));
  REQUIRE_FALSE(b.field(forged, real.field_count, fv, vals, defs::kMaxValues));
  forged.index = 65000;
  REQUIRE_FALSE(b.field(forged, 0, fv, vals, defs::kMaxValues));
}
