// SPDX-License-Identifier: GPL-3.0-or-later
// Journal interne : chaque ligne d'ESP_LOG est aussi copiee dans un anneau en
// RAM de 24 Ko (GET /api/v1/log) et ses 16 dernieres en memoire RTC non initialisee,
// relues apres un reset qui n'est pas une mise sous tension.
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "observe/log_ring.hpp"
#include "shared.hpp"

namespace app {
namespace {

observe::LogRing s_ring;
// Type trivial : rien ne l'efface au demarrage.
RTC_NOINIT_ATTR observe::LogPersist s_persist;
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
vprintf_like_t s_prev = nullptr;
TaskHandle_t s_skip = nullptr;  // tache a pile trop juste (ebus_bus)

uint64_t epochMs() {
  timeval tv;
  gettimeofday(&tv, nullptr);
  if (tv.tv_sec < 1700000000) return 0;  // pas encore d'heure reelle
  return static_cast<uint64_t>(tv.tv_sec) * 1000 +
         static_cast<uint64_t>(tv.tv_usec) / 1000;
}

void store(uint64_t ms, const observe::ParsedLine& p, uint8_t flags) {
  const uint64_t wall = epochMs();
  if (wall) {
    ms = wall;
    flags = static_cast<uint8_t>(flags | observe::kEpoch);
  }
  portENTER_CRITICAL(&s_mux);
  s_ring.push(ms, p.level, p.tag, p.tag_len, p.msg, p.msg_len, flags);
  s_persist.record(s_ring.last());
  portEXIT_CRITICAL(&s_mux);
}

// Certaines bibliotheques (pilote Wi-Fi) ecrivent une ligne en plusieurs
// appels : « I (x) wifi:», puis le texte, puis « \n ». Les morceaux d'une
// meme tache sont recolles jusqu'au retour a la ligne.
char s_pend[200];
size_t s_pend_len = 0;
TaskHandle_t s_pend_task = nullptr;

void flushLine(const char* line) {
  bool blank = true;
  for (const char* c = line; *c && blank; ++c)
    blank = (*c == ' ' || *c == '\n' || *c == '\r' || *c == '\t');
  if (blank) return;
  observe::ParsedLine p;
  observe::parseEspLine(line, p);
  if (p.msg_len == 0 && p.tag_len == 0) return;  // ligne vide
  store(static_cast<uint64_t>(esp_timer_get_time()) / 1000, p, 0);
}

void collect(const char* part, size_t n) {
  const TaskHandle_t me = xTaskGetCurrentTaskHandle();
  const bool eol = n > 0 && part[n - 1] == '\n';
  char line[sizeof s_pend];
  bool have_prev = false, have_line = false;
  char prev[sizeof s_pend];
  portENTER_CRITICAL(&s_mux);
  if (s_pend_len && s_pend_task != me) {  // ligne d'une autre tache restee ouverte
    std::memcpy(prev, s_pend, s_pend_len + 1);
    have_prev = true;
    s_pend_len = 0;
  }
  const size_t room = sizeof s_pend - 1 - s_pend_len;
  const size_t k = n < room ? n : room;
  std::memcpy(s_pend + s_pend_len, part, k);
  s_pend_len += k;
  s_pend[s_pend_len] = 0;
  s_pend_task = me;
  if (eol || s_pend_len == sizeof s_pend - 1) {
    std::memcpy(line, s_pend, s_pend_len + 1);
    have_line = true;
    s_pend_len = 0;
  }
  portEXIT_CRITICAL(&s_mux);
  if (have_prev) flushLine(prev);
  if (have_line) flushLine(line);
}

int hook(const char* fmt, va_list ap) {
  va_list cp;
  va_copy(cp, ap);
  const int r = s_prev ? s_prev(fmt, ap) : vprintf(fmt, ap);
  if (!xPortInIsrContext() &&
      (s_skip == nullptr || xTaskGetCurrentTaskHandle() != s_skip)) {
    char part[sizeof s_pend];
    const int n = vsnprintf(part, sizeof part, fmt, cp);
    if (n > 0) {
      size_t len = static_cast<size_t>(n) < sizeof part - 1
                       ? static_cast<size_t>(n) : sizeof part - 1;
      if (static_cast<size_t>(n) >= sizeof part - 1) part[len - 1] = '\n';  // tronquee
      collect(part, len);
    }
  }
  va_end(cp);
  return r;
}

const char* resetName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "mise sous tension";
    case ESP_RST_SW: return "redémarrage logiciel";
    case ESP_RST_PANIC: return "panique";
    case ESP_RST_INT_WDT: return "chien de garde (interruptions)";
    case ESP_RST_TASK_WDT: return "chien de garde (taches)";
    case ESP_RST_WDT: return "chien de garde";
    case ESP_RST_BROWNOUT: return "baisse de tension";
    case ESP_RST_EXT: return "externe";
    case ESP_RST_USB: return "usb";
    default: return "autre";
  }
}

void applyLevel(esp_log_level_t l);

}  // namespace

void logInit() {
  const esp_reset_reason_t why = esp_reset_reason();
  size_t restored = 0;
  if (why != ESP_RST_POWERON && why != ESP_RST_UNKNOWN)
    restored = s_persist.restoreInto(s_ring);
  s_persist.reset();
  char msg[96];
  const int n = snprintf(msg, sizeof msg,
                         "Démarrage (cause du reset : %s) ; %u ligne(s) d'avant le reset reprise(s)",
                         resetName(why), static_cast<unsigned>(restored));
  observe::ParsedLine p;
  p.level = 'I';
  p.tag = "journal";
  p.tag_len = 7;
  p.msg = msg;
  p.msg_len = n > 0 ? static_cast<size_t>(n) : 0;
  store(0, p, 0);
  applyLevel(ESP_LOG_INFO);  // niveau enregistre applique apres la NVS
  s_prev = esp_log_set_vprintf(&hook);
}

void logSkipTask(const char* name) {
  s_skip = xTaskGetHandle(name);
}

namespace {

// Niveaux comme Jeedom : aucun, error, warning, info, debug (memes valeurs
// que esp_log_level_t). Les composants systeme bavards (Wi-Fi, UART...) ne
// descendent sous « warning » qu'en debug.
constexpr const char* kLevels[] = {"none", "error", "warning", "info", "debug"};
constexpr const char* kSystemTags[] = {"wifi", "pp", "net80211", "phy_init",
                                       "wifi_init", "uart", "esp_netif_handlers",
                                       "esp_netif_lwip", "system_api"};
esp_log_level_t s_level = ESP_LOG_INFO;

void applyLevel(esp_log_level_t l) {
  s_level = l;
  esp_log_level_set("*", l);
  const esp_log_level_t sys = l >= ESP_LOG_DEBUG ? l : (l < ESP_LOG_WARN ? l : ESP_LOG_WARN);
  for (const char* t : kSystemTags) esp_log_level_set(t, sys);
}

}  // namespace

const char* logLevelName() { return kLevels[s_level <= ESP_LOG_DEBUG ? s_level : ESP_LOG_DEBUG]; }

bool logSetLevel(const char* name, bool save) {
  for (int i = 0; i < 5; ++i) {
    if (std::strcmp(name, kLevels[i]) != 0) continue;
    applyLevel(static_cast<esp_log_level_t>(i));
    if (save) {
      nvs_handle_t h;
      if (nvs_open("log", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "level", static_cast<uint8_t>(i));
        nvs_commit(h);
        nvs_close(h);
      }
    }
    return true;
  }
  return false;
}

void logLoadLevel() {
  nvs_handle_t h;
  uint8_t v = ESP_LOG_INFO;
  if (nvs_open("log", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_u8(h, "level", &v);
    nvs_close(h);
  }
  if (v > ESP_LOG_DEBUG) v = ESP_LOG_INFO;
  applyLevel(static_cast<esp_log_level_t>(v));
}

void logClear() {
  portENTER_CRITICAL(&s_mux);
  s_ring.clear();
  s_persist.reset();
  portEXIT_CRITICAL(&s_mux);
}

bool timeSynced() { return epochMs() != 0; }

// Heure reelle du demarrage (ms depuis 1970), 0 si inconnue.
uint64_t bootEpochMs() {
  const uint64_t wall = epochMs();
  const uint64_t up = static_cast<uint64_t>(esp_timer_get_time()) / 1000;
  return wall > up ? wall - up : 0;
}

uint32_t logNext() {
  portENTER_CRITICAL(&s_mux);
  const uint32_t n = s_ring.next();
  portEXIT_CRITICAL(&s_mux);
  return n;
}

uint32_t logFirst() {
  portENTER_CRITICAL(&s_mux);
  const uint32_t n = s_ring.first();
  portEXIT_CRITICAL(&s_mux);
  return n;
}

bool logGet(uint32_t i, observe::LogEntry& out) {
  portENTER_CRITICAL(&s_mux);
  const bool ok = s_ring.get(i, out);
  portEXIT_CRITICAL(&s_mux);
  return ok;
}

}  // namespace app
