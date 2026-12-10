// SPDX-License-Identifier: GPL-3.0-or-later
// Paquet de definitions « EBB1 » produit sur la box par tools/ebusd2bundle.py
// (format : docs/format_paquet.md). Lu EN PLACE (flash projetee en memoire) :
// aucune copie, aucune allocation. open() valide tout le paquet (taille,
// empreinte SHA-256, bornes de chaque decalage, types, definitions acceptees
// par le codec) ; ensuite les accesseurs ne peuvent plus sortir du tampon.
#pragma once

#include <cstddef>
#include <cstdint>

#include "codec/codec.hpp"

namespace defs {

enum class Error : uint8_t {
  ok,
  too_short,
  magic,
  version,
  length,
  digest,
  layout,   // sections, decalages ou compteurs incoherents
  type,     // code de type inconnu
  field,    // definition refusee par le codec
};
const char* toString(Error e);

inline constexpr uint8_t kMsgWrite = 1;
inline constexpr uint8_t kMsgPassive = 2;
inline constexpr size_t kMaxId = 10;     // PB SB + 8 octets
inline constexpr size_t kMaxValues = 255;
inline constexpr size_t kMaxFields = 32;  // champs par message (refuse au-dela)

struct MsgView {
  uint16_t index = 0;
  const char* name = "";
  const char* circuit = "";
  uint16_t circuit_index = 0;
  uint16_t index_in_circuit = 0;
  uint8_t flags = 0;  // kMsgWrite | kMsgPassive
  bool has_zz = false;
  uint8_t zz = 0;
  uint8_t id[kMaxId] = {};  // PB SB puis identifiant
  uint8_t id_len = 0;
  uint16_t first_field = 0;
  uint8_t field_count = 0;
};

struct FieldView {
  const char* name = "";
  const char* unit = "";
  codec::Field field;  // values pointe dans le tampon fourni a field()
  const char* type_name = "";
};

class Bundle {
 public:
  // Valide et adopte data (qui doit rester valide tant que le paquet sert).
  Error open(const uint8_t* data, size_t len, bool check_digest = true);
  void close() { ok_ = false; }
  bool valid() const { return ok_; }

  size_t size() const { return len_; }
  const uint8_t* digest() const { return data_ + 12; }  // SHA-256 (32 octets)
  uint32_t created() const { return created_; }
  const char* meta() const { return str(meta_off_); }  // JSON (src, sha256_json)

  uint16_t circuitCount() const { return nc_; }
  const char* circuitName(uint16_t c) const;
  uint16_t circuitFirst(uint16_t c) const;
  uint16_t circuitSize(uint16_t c) const;

  uint16_t messageCount() const { return nm_; }
  MsgView message(uint16_t i) const;
  // Champ k du message ; vbuf recoit la liste valeur=nom (vcap >= 255).
  bool field(const MsgView& m, uint8_t k, FieldView& out, codec::ValueName* vbuf,
             size_t vcap) const;

  // Index d'un message par circuit et nom (comparaison exacte, insensible a
  // la casse comme ebusd) ; write : version ecriture si les deux existent.
  // -1 si absent.
  int find(const char* circuit, const char* name, bool write) const;

  // Messages qui decrivent ce telegramme : master = QQ ZZ PB SB NN data.
  // Retourne leur nombre (au plus cap ranges dans out).
  size_t match(const uint8_t* master, size_t len, uint16_t* out, size_t cap) const;

 private:
  const char* str(uint32_t off) const;
  Error validate() const;
  const uint8_t* data_ = nullptr;
  size_t len_ = 0;
  bool ok_ = false;
  uint16_t nc_ = 0, nm_ = 0, nf_ = 0, nv_ = 0;
  uint32_t slen_ = 0, created_ = 0, meta_off_ = 0;
  size_t circ_off_ = 0, msg_off_ = 0, field_off_ = 0, value_off_ = 0, str_off_ = 0;
};

}  // namespace defs
