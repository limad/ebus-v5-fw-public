// SPDX-License-Identifier: GPL-3.0-or-later
// Pont entre les rappels de yuhu-/ebus et le niveau 0.
//
// fromProtocolInfo() et isSyn() tournent dans la tache ebus_reactor de la
// bibliotheque (pile 4 Ko, priorite 5) : copie d'octets seulement, ni allocation,
// ni journal, ni printf. apply() tourne dans notre tache, qui vide la file.
#pragma once

#include <cstdint>

#include <ebus/callbacks.hpp>

#include "rescue/automaton.hpp"
#include "rescue/detector.hpp"

namespace glue {

// QQ ZZ PB SB NN + 16 octets de donnees + CRC, une fois desechappe.
inline constexpr uint8_t kMaxMaster = 22;
// NN + 16 octets de donnees + CRC.
inline constexpr uint8_t kMaxSlave = 18;

struct Event {
  enum class Kind : uint8_t {
    ignore,
    telegram,        // telegramme maitre etranger ou propre, master[] valide
    own_result,      // resultat d'un de nos envois (session_id)
    protocol_error,  // erreur de niveau error sans telegramme exploitable
  };
  Kind kind = Kind::ignore;
  rescue::Outcome outcome = rescue::Outcome::failed;
  bool counts_as_error = false;  // a aussi compter dans le taux d'erreurs
  uint8_t len = 0;
  uint8_t master[kMaxMaster] = {};  // QQ ZZ PB SB NN DB.. (sans CRC)
  uint32_t session_id = 0;
  // Observation (table /seen, compteurs) : independant de kind, qui ne sert
  // qu'au secours. Vrai pour tout telegramme complet vu sur le bus, diffusions
  // et maitre-maitre compris.
  bool observed = false;
  uint8_t slave_len = 0;
  uint8_t slave[kMaxSlave] = {};  // NN DB.. (sans CRC), vide sans esclave
  uint8_t perr = 0;               // ebus::ProtocolError si erreur, sinon 0
};

Event fromProtocolInfo(const ebus::ProtocolInfo& info);

inline bool isSyn(uint8_t byte) { return byte == 0xaa; }

// Applique l'evenement a l'automate ; retourne ce que la detection a vu.
rescue::Detection apply(const Event& ev, rescue::Rescue& r, uint8_t own,
                        uint64_t now_ms);

}  // namespace glue
