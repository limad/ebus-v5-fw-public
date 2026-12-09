// SPDX-License-Identifier: GPL-3.0-or-later
// Table des telegrammes vus, a la maniere de `ebusctl grab result all` :
// cle = QQ ZZ PB SB + 4 octets de donnees au plus (1 pour une diffusion),
// comme Message::createKey() d'ebusd pour un message inconnu. Capacite fixe,
// aucune allocation ; au-dela, les nouvelles cles sont comptees, pas gardees.
// Pas de verrou ici : l'appelant protege la table (une tache ecrit, le
// serveur HTTP lit sous le meme verrou).
#pragma once

#include <cstddef>
#include <cstdint>

namespace observe {

inline constexpr uint8_t kKeyMax = 8;
inline constexpr uint8_t kMasterMax = 22;  // QQ ZZ PB SB NN + 16 + marge
inline constexpr uint8_t kSlaveMax = 18;   // NN + 16 + marge
inline constexpr size_t kSeenCapacity = 256;

struct SeenEntry {
  uint8_t key[kKeyMax];
  uint8_t key_len;
  uint8_t master_len;
  uint8_t slave_len;
  uint32_t count;
  uint64_t first_ms;
  uint64_t last_ms;
  uint8_t master[kMasterMax];  // dernier QQ ZZ PB SB NN DB.. (sans CRC)
  uint8_t slave[kSlaveMax];    // derniere reponse NN DB.. (sans CRC)
};

// Longueur de cle pour un telegramme QQ ZZ PB SB NN DB.. ; 0 si trop court.
size_t keyLength(const uint8_t* master, size_t len);

class SeenTable {
 public:
  // Enregistre un telegramme complet. Faux si la table est pleine (compte).
  bool record(const uint8_t* master, size_t mlen, const uint8_t* slave,
              size_t slen, uint64_t now_ms);

  size_t size() const { return size_; }
  uint32_t overflow() const { return overflow_; }
  uint64_t total() const { return total_; }
  const SeenEntry& at(size_t i) const { return entries_[i]; }
  void clear();

 private:
  SeenEntry entries_[kSeenCapacity] = {};
  size_t size_ = 0;
  uint32_t overflow_ = 0;
  uint64_t total_ = 0;
};

}  // namespace observe

namespace observe {

// Ligne RX inversee ? D'apres la part du temps (pour mille) ou la broche est
// basse, mesuree au repos du bus : une ligne eBUS est surtout au niveau haut
// (repos, bits a 1, bits de stop), meme chargee. Broche non branchee :
// tirage vers le haut, donc « normale ».
inline bool rxLooksInverted(uint32_t low_permille) { return low_permille > 500; }

}  // namespace observe
