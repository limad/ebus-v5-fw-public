// SPDX-License-Identifier: GPL-3.0-or-later
// Doit compiler : l'ecoute (rappels, demarrage) reste permise sous le verrou.
#include <ebus/controller.hpp>

#include "bus_glue/listen_only_guard.hpp"

int main() {
  ebus::Controller c;
  c.setProtocolCallback([](const ebus::ProtocolInfo&) {});
  return c.isRunning() ? 1 : 0;
}
