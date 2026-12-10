// SPDX-License-Identifier: GPL-3.0-or-later
// Mesures M4/M5 (docs/secours_mode_autonome_risques.md, §6) : qui parle sur
// le bus, a quel rythme, avec quels trous. Une entree par QQ ZZ PB SB (plus
// le code d'operation pour B509/B524, qui distingue lecture et ecriture).
// Pour chaque entree : nombre de telegrammes complets et en erreur, premiere
// et derniere fois (heure reelle), intervalle min/moyen/max entre deux
// occurrences, histogramme des intervalles et les 3 plus grands trous.
//
// Un intervalle ne se mesure qu'a l'interieur d'un meme demarrage : un trou
// qui couvre un redemarrage du v5 n'est pas un silence du bus.
//
// Capacite fixe, aucune allocation, pas de verrou (l'appelant protege). Les
// donnees survivent aux redemarrages : serialize()/restore() (NVS).
#pragma once

#include <cstddef>
#include <cstdint>

namespace observe {

inline constexpr size_t kTrafficCap = 24;
inline constexpr size_t kTrafficBuckets = 8;
inline constexpr size_t kTrafficGaps = 3;
// Bornes hautes (s) des classes d'intervalles ; la derniere classe est > 900 s.
inline constexpr uint32_t kTrafficBucketS[kTrafficBuckets - 1] = {5,   15,  30, 60,
                                                                  120, 300, 900};
inline constexpr uint8_t kNoOp = 0xff;  // pas de code d'operation dans la cle

// Adresse de maitre eBUS : chaque quartet vaut 0, 1, 3, 7 ou F.
bool isMasterAddr(uint8_t a);

struct TrafficGap {
  uint32_t ms = 0;     // duree du trou
  uint32_t end_s = 0;  // heure reelle de la fin du trou (0 : inconnue)
};

struct TrafficEntry {
  uint8_t qq, zz, pb, sb;
  uint8_t op;      // premier octet de donnees pour B509/B524, sinon kNoOp
  uint8_t pad;
  uint16_t boot;   // demarrage ou last_ms a ete pris
  uint32_t count;  // telegrammes complets
  uint32_t errs;   // telegrammes en erreur (en-tete lisible)
  uint32_t first_s, last_s;  // heure reelle (0 : inconnue)
  uint32_t n_dt;             // nombre d'intervalles mesures
  uint32_t min_dt_ms, max_dt_ms;
  uint64_t sum_dt_ms;
  uint32_t hist[kTrafficBuckets];
  TrafficGap gaps[kTrafficGaps];  // les plus grands, du plus grand au plus petit
  uint64_t last_ms;               // horloge monotone du demarrage `boot`
};

struct TrafficHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t entry_size;
  uint32_t since_s;     // debut des mesures (heure reelle, 0 : inconnue)
  uint32_t observed_s;  // temps d'observation cumule (bus vivant)
  uint32_t boots;       // demarrages pendant les mesures
  uint32_t overflow;    // occurrences dont la cle n'a pas trouve de place
  uint8_t overflow_key[5];
  uint8_t count;        // entrees
  uint8_t pad[2];
};

class TrafficStats {
 public:
  static constexpr uint32_t kMagic = 0x54524631;  // "TRF1"
  static constexpr uint16_t kVersion = 1;
  static constexpr size_t kMaxBlob =
      sizeof(TrafficHeader) + kTrafficCap * sizeof(TrafficEntry);

  // A appeler une fois par demarrage, apres restore() : les intervalles ne
  // franchissent pas un redemarrage.
  void beginBoot();
  // Un telegramme (complet ou en erreur) dont master = QQ ZZ PB SB NN DB...
  // Faux s'il est ignore (trop court, QQ invalide, table pleine).
  bool record(const uint8_t* master, size_t len, bool error, uint64_t now_ms,
              uint32_t epoch_s);
  // Temps d'observation : appele chaque seconde ou le bus est vivant.
  void addObserved(uint32_t s, uint32_t epoch_s);
  void clear(uint32_t epoch_s);

  size_t serialize(uint8_t* buf, size_t cap) const;
  bool restore(const uint8_t* buf, size_t len);

  size_t size() const { return h_.count; }
  const TrafficEntry& at(size_t i) const { return e_[i]; }
  const TrafficHeader& header() const { return h_; }
  uint16_t boot() const { return boot_; }

 private:
  TrafficHeader h_ = {kMagic, kVersion, sizeof(TrafficEntry), 0, 0, 0, 0, {}, 0, {}};
  TrafficEntry e_[kTrafficCap] = {};
  uint16_t boot_ = 0;
};

// Classe d'intervalle (0..kTrafficBuckets-1) d'une duree en ms.
size_t trafficBucket(uint32_t ms);

}  // namespace observe
