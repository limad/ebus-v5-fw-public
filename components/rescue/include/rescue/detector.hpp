// SPDX-License-Identifier: GPL-3.0-or-later
// Reperage des B510 00 vers la chaudiere (08) dans les telegrammes observes.
// C++ pur, sans ESP-IDF ni allocation.
#pragma once

#include <cstddef>
#include <cstdint>

namespace rescue {

// Adresse maitre eBUS : chaque quartet dans {0, 1, 3, 7, F}.
bool isMaster(uint8_t addr);

// CRC-8 eBUS (polynome 0x9B), meme definition que ebus::calcCRC de
// yuhu-/ebus : crc' = table[crc] ^ octet. Calcule sur les octets tels qu'ils
// passent sur le fil : A9 -> A9 00 et AA -> A9 01.
uint8_t crc8(const uint8_t* data, size_t len, uint8_t init = 0);

enum class Outcome : uint8_t {
  ok,      // CRC maitre valide et acquitte positivement par 08
  failed,  // CRC maitre valide, acquittement negatif ou absent
};

// Telegramme deja valide par la couche bus : QQ ZZ PB SB NN DB.. (sans CRC).
struct Observation {
  const uint8_t* master = nullptr;
  size_t len = 0;
  Outcome outcome = Outcome::failed;
};

enum class Seen : uint8_t { none, own_ok, own_failed, foreign_ok, foreign_failed };

struct Detection {
  Seen seen = Seen::none;
  uint8_t source = 0;
};

// Seuls comptent les QQ 08 B5 10 09 00 + 8 octets complets d'un maitre.
Detection detect(const Observation& obs, uint8_t own);

// Lecture d'un telegramme brut, desechappe : QQ ZZ PB SB NN DB.. CRC [ACK].
// Sert aux tests et aux diagnostics ; sur la cible, la bibliotheque valide.
enum class WireStatus : uint8_t {
  ok,
  nak,          // ACK = FF
  ack_missing,  // telegramme complet sans octet d'acquittement
  too_short,
  bad_length,   // NN ne correspond pas a la longueur
  bad_crc,
  bad_source,   // QQ n'est pas une adresse maitre
  bad_ack,      // octet d'acquittement ni 00 ni FF
};

WireStatus parseWire(const uint8_t* wire, size_t n, Observation& out);

}  // namespace rescue
