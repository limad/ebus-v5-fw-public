// SPDX-License-Identifier: GPL-3.0-or-later
// E5 : regles de surete de l'emission, sans dependance materielle (testees
// sur PC).
//
// - checkReadRequest : seules des lectures connues partent sur le bus.
// - probeVerdict : apres l'activation de TX, la ligne ne doit jamais rester
//   dominante (niveau bas) plus longtemps qu'un octet entierement a zero
//   (bit de start + 8 bits = 3,75 ms a 2400 bauds).
// - LowWatch : TX active, une ligne dominante plus de 15 ms d'affilee veut
//   dire que nous la tenons (ou qu'elle est en court-circuit) : on relache.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace observe {

// Destinataire autorise pour l'instant : la chaudiere.
inline constexpr uint8_t kTxAllowedTarget = 0x08;
// Charge utile maximale d'une requete (NN), bien au-dela de nos lectures.
inline constexpr size_t kTxMaxData = 16;

enum class TxCheck : uint8_t {
  ok,
  bad_hex,       // texte non hexadecimal ou nombre impair de chiffres
  bad_length,    // trop court, ou NN different du nombre d'octets suivants
  bad_target,    // destinataire autre que la chaudiere
  not_a_read,    // commande hors de la liste des lectures permises
};

const char* txCheckText(TxCheck c);

// « 08 b5 09 03 0d 29 00 » ou « 08b509030d2900 » (blancs ignores) vers
// out[0..n) ; faux si le texte n'est pas de l'hexadecimal pair ou depasse cap.
bool parseHexBytes(std::string_view text, uint8_t* out, size_t cap, size_t& n);

// m = ZZ PB SB NN DD..., sans QQ ni CRC (ajoutes par la bibliotheque).
// Lectures permises (vers 08 seulement) :
//   07 04          identification (NN = 0)
//   B5 09 0D ...   lecture d'un registre (premier octet 0D ; 0E = ecriture)
//   B5 11 xx       etat (NN = 1)
//   B5 04 xx       donnees de fonctionnement (NN = 1)
//   B5 16 10 ...   statistiques d'energie (premier octet 10)
TxCheck checkReadRequest(const uint8_t* m, size_t n);

enum class ProbeVerdict : uint8_t {
  idle_ok,    // la ligne retombe toujours au repos : polarite plausible
  held_low,   // ligne dominante trop longtemps : polarite fausse, relacher
  no_sample,  // aucune mesure
};

inline constexpr uint32_t kProbeHeldLowUs = 4500;  // > 3,75 ms (un 0x00)

// samples[i] = ligne dominante (niveau bas du bus) au i-eme echantillon,
// pris toutes les period_us.
ProbeVerdict probeVerdict(const bool* samples, size_t n, uint32_t period_us);

// Surveillance continue pendant que TX est route.
class LowWatch {
 public:
  explicit LowWatch(uint32_t limit_us = 15000) : limit_us_(limit_us) {}
  // Vrai des que la ligne est dominante depuis plus de limit_us.
  bool feed(bool dominant, uint64_t now_us);
  void reset() { since_us_ = 0; low_ = false; }

 private:
  uint32_t limit_us_;
  uint64_t since_us_ = 0;
  bool low_ = false;
};

}  // namespace observe
