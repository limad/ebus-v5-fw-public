// SPDX-License-Identifier: GPL-3.0-or-later
// Journal interne : anneau de lignes de taille fixe (aucune allocation),
// numerotees de facon croissante, plus une petite copie des dernieres lignes
// destinee a une memoire non effacee au redemarrage (relue apres un reset
// logiciel, un chien de garde ou une panique). C++ pur, teste sur PC.
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace observe {

// Type trivial (sans initialiseurs) : il doit pouvoir vivre en memoire non
// initialisee au reset sans constructeur qui l'efface au demarrage.
struct LogEntry {
  uint64_t ms;        // depuis le demarrage, ou heure reelle si kEpoch
  uint32_t index;     // numero global dans l'anneau
  uint32_t check;     // somme de controle (copie persistante)
  char level;         // E, W, I, D, V
  uint8_t flags;      // kPrevBoot
  char tag[14];
  char msg[160];
};
static_assert(sizeof(LogEntry) == 192, "entree de 192 octets");
static_assert(std::is_trivially_default_constructible<LogEntry>::value &&
                  std::is_trivially_copyable<LogEntry>::value,
              "LogEntry trivial");

inline constexpr uint8_t kPrevBoot = 1;  // ligne d'avant le redemarrage
inline constexpr uint8_t kEpoch = 2;     // ms = heure reelle (ms depuis 1970)

class LogRing {
 public:
  static constexpr size_t kCap = 128;  // 24 Ko

  // Ajoute une ligne (tronquee si besoin) ; retourne son numero.
  uint32_t push(uint64_t ms, char level, const char* tag, size_t tag_len,
                const char* msg, size_t msg_len, uint8_t flags = 0);
  uint32_t push(const LogEntry& e);  // garde ms, niveau, texte et drapeaux
  uint32_t next() const { return next_; }  // numero de la prochaine ligne
  uint32_t first() const {
    const uint32_t f = next_ > kCap ? next_ - static_cast<uint32_t>(kCap) : 0;
    return f > base_ ? f : base_;
  }
  // Efface : les lignes presentes deviennent illisibles, la numerotation
  // continue (un client qui suit le journal ne la voit pas repartir de 0).
  void clear() { base_ = next_; }
  // Copie la ligne numero i ; faux si elle n'existe pas ou a ete ecrasee.
  bool get(uint32_t i, LogEntry& out) const;
  const LogEntry& last() const;  // valide si next() > 0

 private:
  LogEntry e_[kCap];
  uint32_t next_ = 0;
  uint32_t base_ = 0;
};

uint32_t logChecksum(const LogEntry& e);

// Copie des dernieres lignes, placee en memoire non initialisee au reset.
struct LogPersist {
  static constexpr size_t kCap = 16;
  static constexpr uint32_t kMagic = 0x4c4f4732;  // "LOG2"
  uint32_t magic;
  uint32_t next;
  LogEntry e[kCap];

  void reset();
  void record(const LogEntry& e);
  // Verse les lignes valides, de la plus ancienne a la plus recente, dans
  // l'anneau (marquees kPrevBoot). Contenu quelconque (memoire non
  // initialisee) : seules les lignes a somme de controle juste passent.
  size_t restoreInto(LogRing& ring) const;
};
static_assert(std::is_trivially_default_constructible<LogPersist>::value &&
                  std::is_trivially_copyable<LogPersist>::value,
              "LogPersist trivial");

// Decoupe une ligne au format ESP-IDF « X (12345) tag: message\n ».
// Faux si la ligne n'a pas ce format (le texte entier devient le message).
struct ParsedLine {
  char level = 'I';
  const char* tag = "";
  size_t tag_len = 0;
  const char* msg = "";
  size_t msg_len = 0;
};
bool parseEspLine(const char* line, ParsedLine& out);

}  // namespace observe
