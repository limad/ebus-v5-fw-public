// SPDX-License-Identifier: GPL-3.0-or-later
// Codec niveau 1 : decodage/encodage des champs eBUS avec la semantique
// d'ebusd 26.1 (src/lib/ebus/datatype.cpp et data.cpp). C++17 pur, sans
// exception ni RTTI, aucune allocation dynamique dans decode/encode.
//
// Un message est une suite de champs (Field). Comme dans ebusd, des champs
// bits consecutifs (BIx) partagent le meme octet tant que le premier bit du
// champ differe de celui du champ bits precedent et que celui-ci n'a pas
// atteint le bit 7 ; tout autre champ passe a l'octet suivant. Les champs
// de l'autre partie (maitre/esclave) sont sautes sans avancer la position.
#pragma once

#include <cstddef>
#include <cstdint>

namespace codec {

enum class Type : uint8_t {
  // nombres
  UCH,  // 0..254, remplacement 0xff
  D1C,  // 0..100 par pas de 0.5, remplacement 0xff
  D2B,  // signe /256, remplacement 0x8000
  D2C,  // signe /16, remplacement 0x8000
  FLT,  // signe /1000, remplacement 0x8000
  EXP,  // IEEE 754 binary32 petit-boutiste, remplacement NaN 0x7fc00000
  SIN,  // signe 16 bits, remplacement 0x8000
  UIN,  // 16 bits petit-boutiste, remplacement 0xffff
  UIR,  // 16 bits gros-boutiste, remplacement 0xffff
  ULG,  // 32 bits petit-boutiste, remplacement 0xffffffff
  // bits (pas de valeur de remplacement), longueur = nombre de bits
  BI0, BI1, BI2, BI3, BI4, BI5, BI6, BI7,
  // dates et heures
  BDA,   // jj mm js aa en BCD (4 octets)
  BDA3,  // jj mm aa en BCD (ebusd « BDA:3 »)
  HDA,   // jj mm js aa en binaire (4 octets)
  HDA3,  // jj mm aa en binaire (ebusd « HDA:3 »)
  BTI,   // ss mm hh en BCD
  VTI,   // ss mm hh en binaire, remplacement 0x63
  // chaines, longueur = nombre d'octets
  HEX,
  IGN,
};

// Memes valeurs que result_t d'ebusd (src/lib/ebus/result.h).
enum class Result : int8_t {
  Ok = 0,
  Empty = 2,          // aucun champ produit (ou EXP infini)
  NotFound = -6,      // type inconnu ou valeur absente de la liste
  Eof = -7,           // entree trop courte
  InvalidArg = -8,    // definition incoherente (diviseur/liste)
  InvalidNum = -9,    // texte non numerique
  InvalidPos = -11,   // donnees trop courtes ou tampon de sortie trop petit
  OutOfRange = -12,   // valeur hors plage
};

// Texte d'ebusctl pour un resultat : « done », « empty », « ERR: ... ».
const char* result_text(Result r);

struct ValueName {
  uint32_t value;
  const char* name;
};

struct Field {
  Type type = Type::UCH;
  // HEX/IGN : octets (0 = 1, max 24) ; BI0..BI6 : bits (0 = 1) ;
  // BDA/HDA/BDA3/HDA3 : 0 ou leur longueur ; autres : 0.
  uint8_t length = 0;
  // 0 ou 1 = aucun ; > 1 divise ; < 0 multiplie (combine avec celui du type).
  int32_t divisor = 0;
  // Liste valeur=nom (nombres et bits seulement), nullptr si aucune.
  const ValueName* values = nullptr;
  uint8_t value_count = 0;
  bool master = false;  // false : donnees de l'esclave
};

// Verifie une definition comme le fait ebusd au chargement.
Result check(const Field& field);

enum class Kind : uint8_t {
  Skipped,  // IGN ou champ de l'autre partie : rien a afficher
  Absent,   // valeur de remplacement : « - », « -.-.- », « -:-:- »
  Empty,    // EXP infini : ebusd n'affiche rien pour ce champ
  Number,   // nombre (number, text)
  Text,     // date, heure, hexa, ou nom d'une liste (named = true)
};

constexpr size_t kTextMax = 76;  // HEX:24 = 71 caracteres

struct Value {
  Kind kind = Kind::Skipped;
  bool named = false;  // nom trouve dans la liste ; raw = valeur numerique
  uint32_t raw = 0;    // valeur brute (nombres, bits, listes)
  double number = 0;   // valeur apres diviseur (Kind::Number)
  char text[kTextMax] = {};  // forme texte identique a ebusd
};

// Decode les champs de la partie « master » dans data. out : n valeurs.
// Retourne Ok si au moins un champ a produit une valeur, Empty sinon, ou
// l'erreur du premier champ en echec (out alors partiellement rempli).
Result decode(const Field* fields, size_t n, bool master, const uint8_t* data,
              size_t len, Value* out);

// Comme « ebusctl decode [-n] [-m] » : valeurs separees par « ; », ou le
// texte du resultat (« ERR: ... », « empty ») si ce n'est pas Ok.
// numeric : valeur numerique des listes au lieu du nom.
Result decode_text(const Field* fields, size_t n, bool master,
                   const uint8_t* data, size_t len, bool numeric, char* text,
                   size_t cap);

// Encode un texte par champ (values[i] pour fields[i] ; ignore pour IGN et
// les champs de l'autre partie, nullptr vaut ""). « - » = remplacement.
// *used : nombre d'octets produits.
Result encode(const Field* fields, size_t n, bool master,
              const char* const* values, uint8_t* out, size_t cap,
              size_t* used);

// Comme « ebusctl encode [-m] » : valeurs separees par « ; » (les IGN n'en
// consomment pas) ; avec un seul champ, le texte entier est la valeur.
Result encode_text(const Field* fields, size_t n, bool master,
                   const char* input, uint8_t* out, size_t cap, size_t* used);

}  // namespace codec
