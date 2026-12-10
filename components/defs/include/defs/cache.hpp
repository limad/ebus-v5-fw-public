// SPDX-License-Identifier: GPL-3.0-or-later
// Cache des messages connus : derniers octets observes sur le bus (donnees
// maitre apres l'identifiant, donnees esclave apres NN), avec l'heure et la
// source. Le decodage en valeurs se fait a la demande (API), ce qui garde
// le cache petit. Taille fixe, aucune allocation.
#pragma once

#include <cstddef>
#include <cstdint>

namespace defs {

struct CacheEntry {
  uint16_t msg = 0;
  uint8_t qq = 0;
  uint8_t mlen = 0, slen = 0;
  uint8_t m[16] = {};
  uint8_t s[16] = {};
  uint64_t last_ms = 0;
  uint32_t count = 0;
  uint32_t seq = 0;  // numero de la derniere modification des octets
  bool used = false;
};

class Cache {
 public:
  static constexpr size_t kSlots = 192;
  // id_extra : octets d'identifiant apres PB SB, a retirer des donnees maitre.
  // master = QQ ZZ PB SB NN data ; slave = NN data (vide si diffusion).
  void update(uint16_t msg, size_t id_extra, const uint8_t* master, size_t mlen,
              const uint8_t* slave, size_t slen, uint64_t now_ms);
  bool get(uint16_t msg, CacheEntry& out) const;
  // Entree de rang i (0 <= i < used()), pour parcourir le cache.
  const CacheEntry& at(size_t i) const { return e_[i]; }
  // Numero de la derniere modification, toutes entrees confondues : une
  // entree a change depuis s si son seq est > s (envoi des seuls changements).
  uint32_t seq() const { return seq_; }
  void clear();
  size_t used() const { return used_; }
  uint32_t overflow() const { return overflow_; }

 private:
  CacheEntry e_[kSlots];
  size_t used_ = 0;
  uint32_t overflow_ = 0;
  uint32_t seq_ = 0;
};

}  // namespace defs
