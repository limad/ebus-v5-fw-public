// SPDX-License-Identifier: GPL-3.0-or-later
// Verrou de compilation LISTEN_ONLY.
//
// A inclure APRES <ebus/controller.hpp>. A partir de cet en-tete, tout appel
// (et meme toute mention) des fonctions qui font emettre la bibliotheque est
// une erreur de compilation : un simple `if` ne suffit pas a garantir
// l'ecoute seule. Le correctif patches/0001-esp-rx-only.patch garantit en
// plus, au niveau materiel, qu'aucun octet n'atteint la FIFO TX.
#pragma once

#ifndef EBUS_CONTROLLER_INCLUDED_BEFORE_GUARD
#include <ebus/controller.hpp>
#endif

#pragma GCC poison enqueue addPollItem setAddress setSystemResponse
#pragma GCC poison setSystemInquiry setScanOnStartup scanAddress scanAddresses
#pragma GCC poison scanObservedDevices initFullScan triggerInquiryOfExistence
#pragma GCC poison addClient syn_gen
