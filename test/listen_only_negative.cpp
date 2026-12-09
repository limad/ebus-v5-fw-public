// SPDX-License-Identifier: GPL-3.0-or-later
// Ne doit PAS compiler avec le verrou LISTEN_ONLY (appel a enqueue()).
// Compile avec -DNO_GUARD (cible temoin), ce qui prouve que l'echec vient du
// verrou et non d'une autre erreur.
#include <ebus/controller.hpp>

#ifndef NO_GUARD
#include "bus_glue/listen_only_guard.hpp"
#endif

int main() {
  ebus::Controller c;
  const unsigned char msg[] = {0x08, 0xb5, 0x10, 0x09};
  return static_cast<int>(c.enqueue(1, ebus::ByteView(msg, sizeof msg)));
}
