// SPDX-License-Identifier: GPL-3.0-or-later
// Etat partage entre la tache principale (ecrit) et le serveur HTTP /
// la console (lisent), sous un seul verrou. Les lecteurs ne gardent le
// verrou que le temps de copier une entree, jamais pendant un envoi reseau.
#pragma once

#include <cstddef>
#include <cstdint>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "observe/seen.hpp"
#include "observe/traffic.hpp"
#include "rescue/automaton.hpp"

namespace ebus {
class Controller;
struct ProtocolInfo;
}
struct httpd_req;
typedef struct httpd_req httpd_req_t;
namespace observe {
struct LogEntry;
class JsonOut;
}

namespace app {

inline constexpr uint8_t kPerrSlots = 32;

// Dernier telegramme en erreur (diagnostic, /api/v1/metrics).
struct ErrRec {
  uint64_t ms = 0;
  uint8_t perr = 0;
  uint8_t len = 0;
  uint8_t master[24] = {};
};
inline constexpr size_t kErrRecs = 8;

struct Shared {
  SemaphoreHandle_t mtx = nullptr;
  observe::SeenTable seen;
  observe::TrafficStats traffic;  // mesures M4/M5 (traffic.cpp)
  uint32_t telegrams = 0;  // telegrammes complets observes
  uint32_t errors = 0;     // erreurs de niveau error
  uint32_t perr[kPerrSlots] = {};  // par ebus::ProtocolError
  ErrRec last_errs[kErrRecs];      // anneau des derniers telegrammes en erreur
  uint32_t last_errs_next = 0;
  uint32_t lib_dropped = 0;  // evenements evinces des files de la bibliotheque
  uint64_t last_syn_ms = 0;
  rescue::State rescue_state = rescue::State::listen;
  rescue::Reason rescue_reason = rescue::Reason::boot;
  bool bus_started = false;
  bool lib_threads_ok = false;     // ebus_bus et ebus_reactor en marche
  int32_t bus_stack_free = -1;     // octets libres au plus bas (pile)
  int32_t reactor_stack_free = -1;
  // Diagnostic de la broche RX
  bool rx_inverted = false;
  uint32_t rx_boot_low_permille = 0;  // mesure avant le demarrage du bus
  uint8_t rx_low_pct = 0;             // fenetre glissante de 10 s
  uint8_t rx_level = 1;
};

Shared& shared();
uint32_t droppedEvents();
// Controleur du bus, ou nullptr s'il n'est pas demarre (variante normale).
const ebus::Controller* controller();

struct Lock {
  Lock() { xSemaphoreTake(shared().mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(shared().mtx); }
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
};

uint64_t nowMs();
bool synRecent(uint64_t now_ms);  // SYN vu depuis moins de 1 s
uint64_t lastSynMs();             // reception du dernier SYN (nowMs), 0 si aucun

// Reseau (net.cpp) et API (http_api.cpp).
void netStart();
void consoleStart();
void httpStart();
bool wifiConnected();
bool ntpSynced();  // heure obtenue par NTP depuis ce demarrage

// applog.cpp : journal interne (anneau RAM + copie RTC)
void logInit();                      // tout premier appel d'app_main
void logSkipTask(const char* name);  // tache dont la pile est trop juste
uint32_t logNext();
uint32_t logFirst();
bool logGet(uint32_t i, observe::LogEntry& out);
void logClear();
void logLoadLevel();                         // apres l'ouverture de la NVS
bool logSetLevel(const char* name, bool save);  // none|error|warning|info|debug
const char* logLevelName();
bool timeSynced();       // heure reelle obtenue (NTP)
uint64_t bootEpochMs();  // heure reelle du demarrage, 0 si inconnue

// defs_store.cpp : paquet de definitions, cache des messages, API eBUS
void defsInit();  // apres l'ouverture de la NVS
void defsObserve(const uint8_t* master, size_t mlen, const uint8_t* slave,
                 size_t slen, uint64_t now_ms);

// Envoi vers Jeedom (push.cpp) : messages du cache un par un, sous verrou.
uint32_t defsSeq();
bool defsPushNext(observe::JsonOut& j, size_t& cursor, uint32_t since, bool full,
                  bool (*accept)(const char* circuit, const char* name),
                  uint32_t& seq_max, uint64_t now_ms);

// push.cpp : envoi periodique et sur changement vers Jeedom (ou autre URL)
void pushStart();
void pushStatus(observe::JsonOut& j);

// traffic.cpp : mesures M4/M5 (maitres, periodes, trous), gardees en NVS
void trafficInit();                 // apres l'ouverture de la NVS
void trafficTick(uint64_t now_ms);  // a chaque tour de la boucle principale
uint32_t epochS(uint64_t now_ms);   // heure reelle (s), 0 si inconnue

// access.cpp : adresses autorisees, filtre de glitch RX
void accessInit();  // apres la NVS et le demarrage du bus
bool accessAllowed(httpd_req_t* req);
void accessClear();  // console : `access clear`
void accessStatus(observe::JsonOut& j);
// push.cpp : valeur d'une cle d'un objet JSON plat (chaine ou litteral)
bool jsonGetField(const char* body, const char* key, char* out, size_t cap, bool& is_str);

// tx.cpp (variante normale seulement) : emission sous garde, lectures
void txCapturePin();  // tout premier appel d'app_main
void txInit(ebus::Controller* ctl, bool rx_inverted);  // apres le bus et la NVS
void txOnProtocol(const ebus::ProtocolInfo& info);     // tache bus
void txStatus(observe::JsonOut& j);
void txOff(const char* why);
bool txClearFault();

// ota.cpp
void otaInit();
void otaBootTick(uint64_t now_ms, bool bus_ok);
bool otaPending();
int cmdOta(int argc, char** argv);

}  // namespace app
