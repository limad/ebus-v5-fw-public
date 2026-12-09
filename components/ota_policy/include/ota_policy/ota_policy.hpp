// SPDX-License-Identifier: GPL-3.0-or-later
// Regles d'acceptation d'une image recue par le reseau (OTA).
//
// La signature (verifiee par ESP-IDF a la fin du transfert) garantit que
// l'image vient de nous. Ces regles ajoutent :
//  - le bon projet ;
//  - une image LISTEN_ONLY n'accepte qu'une image LISTEN_ONLY (version
//    terminee par « -lo ») : passer a une variante qui emet demande l'USB,
//    donc un geste physique.
// Et le cycle de validation d'une nouvelle image (retour arriere sinon).
#pragma once

#include <cstddef>
#include <cstdint>

namespace ota {

inline constexpr const char* kProject = "ebus-v5-fw";
inline constexpr const char* kListenOnlySuffix = "-lo";

enum class Verdict : uint8_t { ok, wrong_project, listen_only_required };

const char* verdictName(Verdict v);

// project et version : champs de esp_app_desc_t (32 octets, terminateur
// non garanti : lus sur 32 octets au plus).
Verdict check(const char* project, const char* version, bool running_listen_only);

bool isListenOnlyVersion(const char* version);

// Comparaison en temps constant (longueurs comprises).
bool tokenEquals(const char* a, size_t alen, const char* b, size_t blen);

// Validation d'une image fraichement installee : valide quand le bus et le
// Wi-Fi tournent depuis kValidateAfterMs ; retour arriere si ce n'est
// toujours pas le cas a kRollbackAfterMs.
inline constexpr uint64_t kValidateAfterMs = 60'000;
inline constexpr uint64_t kRollbackAfterMs = 180'000;

enum class Boot : uint8_t { wait, validate, rollback };

Boot pendingImage(uint64_t uptime_ms, bool bus_ok, bool wifi_ok);

}  // namespace ota
