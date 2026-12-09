// SPDX-License-Identifier: GPL-3.0-or-later
// Interne au codec : description resolue d'un champ et primitives par
// famille de types (nombres, dates/heures, chaines).
#pragma once

#include <cstddef>
#include <cstdint>

#include "codec/codec.hpp"

namespace codec {
namespace detail {

// Drapeaux repris d'ebusd (datatype.h).
constexpr uint16_t kRev = 0x04;  // octet de poids fort en premier
constexpr uint16_t kSig = 0x08;  // signe
constexpr uint16_t kBcd = 0x02;
constexpr uint16_t kReq = 0x40;  // pas de valeur de remplacement
constexpr uint16_t kExp = 0x100;
constexpr uint16_t kIgn = 0x10;

enum class Family : uint8_t { Number, Date, Time, Hex, Ign };

// Equivalent du DataType derive d'ebusd pour un champ.
struct Spec {
  Family family = Family::Number;
  uint16_t flags = 0;
  uint8_t bytes = 1;      // longueur du champ (m_length)
  uint8_t bits = 8;       // m_bitCount (248 pour les chaines)
  uint8_t first_bit = 0;  // BIx
  uint8_t precision = 0;  // decimales affichees (calcPrecision)
  int32_t divisor = 1;    // diviseur combine
  uint32_t repl = 0;
  uint32_t min = 0;
  uint32_t max = 0;
};

Result resolve(const Field& f, Spec* s);

// Tampon de sortie avec la semantique de SymbolString::dataAt() : ecrire
// au-dela de la taille courante complete par des zeros.
struct Out {
  uint8_t* buf;
  size_t cap;
  size_t size;
  bool put(size_t pos, uint8_t v, bool orBits);
};

// Lecteur de texte imitant std::istringstream (eof, peek, get, getline).
struct Reader {
  const char* p;
  const char* end;
  bool eof;
  int peek();
  int get();  // -1 et eof si fin
  // getline : false (et eof) si rien a lire ; copie dans tok (un jeton
  // trop long devient « ? », donc invalide, plutot que d'etre tronque).
  bool getline(char delim, char* tok, size_t cap);
};

// strtoul/strtol d'un long 64 bits (comme sur la box), sans errno ni locale.
struct Parsed {
  uint64_t mag;   // valeur absolue
  bool neg;
  bool overflow;  // depasse 64 bits non signes (strtoul) ou long (strtol)
  size_t used;    // 0 si aucun chiffre
};
Parsed parse_ulong(const char* s, int base);
// parseInt() d'ebusd : texte entier, bornes inclusives.
Result parse_int(const char* s, int base, uint32_t min, uint32_t max,
                 uint32_t* v);

// Nombres (NumberDataType).
Result num_read_raw(const Spec& s, const uint8_t* data, size_t off,
                    uint32_t* v);
Result num_check_range(const Spec& s, uint32_t v, bool* negative);
Result num_format(const Spec& s, uint32_t v, Value* out);
Result num_parse(const Spec& s, const char* text, uint32_t* v);
Result num_write_raw(const Spec& s, uint32_t v, size_t off, Out* out);

// Dates et heures (DateTimeDataType).
Result dt_read(const Spec& s, const uint8_t* data, size_t off, Value* out);
Result dt_write(const Spec& s, const char* text, size_t off, Out* out);

// Petit assembleur de texte borne.
struct Text {
  char* buf;
  size_t cap;
  size_t len;
  void add(const char* s);
  void addc(char c);
};

}  // namespace detail
}  // namespace codec
