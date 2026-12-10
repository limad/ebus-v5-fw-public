// SPDX-License-Identifier: GPL-3.0-or-later
// Journal interne : chaque ligne d'ESP_LOG est aussi copiee dans un anneau en
// RAM (GET /api/v1/log) et ses 16 dernieres en memoire RTC non initialisee,
// relues apres un reset qui n'est pas une mise sous tension.
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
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

void store(uint64_t ms, const observe::ParsedLine& p, uint8_t flags) {
  portENTER_CRITICAL(&s_mux);
  s_ring.push(ms, p.level, p.tag, p.tag_len, p.msg, p.msg_len, flags);
  s_persist.record(s_ring.last());
  portEXIT_CRITICAL(&s_mux);
}

int hook(const char* fmt, va_list ap) {
  va_list cp;
  va_copy(cp, ap);
  const int r = s_prev ? s_prev(fmt, ap) : vprintf(fmt, ap);
  if (!xPortInIsrContext() &&
      (s_skip == nullptr || xTaskGetCurrentTaskHandle() != s_skip)) {
    char line[112];
    vsnprintf(line, sizeof line, fmt, cp);
    observe::ParsedLine p;
    observe::parseEspLine(line, p);
    store(static_cast<uint64_t>(esp_timer_get_time()) / 1000, p, 0);
  }
  va_end(cp);
  return r;
}

const char* resetName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_SW: return "logiciel";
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

}  // namespace

void logInit() {
  const esp_reset_reason_t why = esp_reset_reason();
  size_t restored = 0;
  if (why != ESP_RST_POWERON && why != ESP_RST_UNKNOWN)
    restored = s_persist.restoreInto(s_ring);
  s_persist.reset();
  char msg[80];
  const int n = snprintf(msg, sizeof msg,
                         "demarrage (reset %s), %u ligne(s) d'avant reprise(s)",
                         resetName(why), static_cast<unsigned>(restored));
  observe::ParsedLine p;
  p.level = 'I';
  p.tag = "journal";
  p.tag_len = 7;
  p.msg = msg;
  p.msg_len = n > 0 ? static_cast<size_t>(n) : 0;
  store(0, p, 0);
  s_prev = esp_log_set_vprintf(&hook);
}

void logSkipTask(const char* name) {
  s_skip = xTaskGetHandle(name);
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
