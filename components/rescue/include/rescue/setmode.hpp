// SPDX-License-Identifier: GPL-3.0-or-later
// Trame B510 00 « SetModeOverride » (Ordres.SetMode sur la box) : encodeur brut
// et politique de la consigne de secours. C++ pur, sans ESP-IDF.
#pragma once

#include <cstddef>
#include <cstdint>

namespace rescue {

inline constexpr uint8_t kTargetZz = 0x08;
inline constexpr uint8_t kPb = 0xb5;
inline constexpr uint8_t kSb = 0x10;
inline constexpr uint8_t kNn = 0x09;  // ID 00 + 8 octets
inline constexpr uint8_t kId = 0x00;
inline constexpr size_t kPayloadLen = 8;
// ZZ PB SB NN ID DB*8 : ce qu'on donne a Controller::enqueue() (QQ et CRC
// sont ajoutes par la bibliotheque).
inline constexpr size_t kRequestLen = 5 + kPayloadLen;

inline constexpr int16_t kAbsent = -1;  // champ absent : octet FF

// Valeurs brutes des champs. Les temperatures D1C sont en demi-degres
// (61,5 °C = 123), ce qui evite tout flottant.
struct SetModeFields {
  uint8_t hcmode = 0;           // UCH : 0=auto 1=off 2=water
  int16_t flow_half = kAbsent;  // flowtempdesired, D1C
  int16_t dhw_half = kAbsent;   // hwctempdesired, D1C
  int16_t hwcflow = kAbsent;    // hwcflowtempdesired, UCH (°C)
  bool disablehc = false;       // octet 6 bit 0
  bool disablehwctapping = false;  // octet 6 bit 1
  bool escboostoff = false;        // octet 6 bit 2
  bool remote_control_hc_pump = false;  // octet 8 bit 0
  bool release_backup = false;          // octet 8 bit 1
  bool release_cooling = false;         // octet 8 bit 2
};

// Encodeur brut : accepte toute valeur representable par les types
// (D1C 0..100 °C par 0,5 ; UCH 0..254). ign_fill remplit les deux octets
// ignores : 0x00 comme ebusd, 0xFF comme le MiGo. Faux si hors plage.
bool encodeSetMode(const SetModeFields& f, uint8_t ign_fill,
                   uint8_t out[kPayloadLen]);

// Requete complete pour enqueue() : 08 B5 10 09 00 + charge utile.
void buildRequest(const uint8_t payload[kPayloadLen],
                  uint8_t out[kRequestLen]);

enum class SetpointError : uint8_t {
  ok,
  mode_not_auto,      // off et water refuses
  disablehc_set,      // couperait le chauffage
  flow_missing,
  flow_out_of_range,  // 20..80 °C
  dhw_out_of_range,   // absent ou 35..65 °C
  hwcflow_set,        // doit rester absent (FF), comme le MiGo
  reserved_bits_set,  // octet 8 : tout a 0
};

// Politique de secours, au-dessus de l'encodeur (conception §4).
SetpointError validateRescueSetpoint(const SetModeFields& f);

const char* toString(SetpointError e);

}  // namespace rescue
