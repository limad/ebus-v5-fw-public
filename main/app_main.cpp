// SPDX-License-Identifier: GPL-3.0-or-later
// E1 : LISTEN_ONLY ecoute le bus, tient la table /seen et fait tourner
// l'automate de secours en simulation (journal seulement) ; Wi-Fi station,
// console USB et API HTTP en lecture seule. La variante normale compile le
// chemin d'emission mais ne demarre pas le bus : rien ne peut emettre.
#include <atomic>
#include <cinttypes>
#include <cstdint>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal/uart_types.h"
#include "sdkconfig.h"

#include "bus_glue/observer.hpp"
#include "rescue/automaton.hpp"
#include "shared.hpp"

#include <ebus/controller.hpp>
#if CONFIG_EBUS_V5_LISTEN_ONLY
// Dernier include : a partir d'ici, enqueue(), addPollItem()... ne
// compilent plus.
#include "bus_glue/listen_only_guard.hpp"
#endif

namespace {

constexpr const char* TAG = "ebus-v5";
constexpr uint8_t kOwn = 0x37;  // notre adresse maitre (03, 10, 31 prises)
constexpr UBaseType_t kQueueLen = 32;

StaticQueue_t s_queue_buf;
uint8_t s_queue_storage[kQueueLen * sizeof(glue::Event)];
QueueHandle_t s_events = nullptr;
std::atomic<uint64_t> s_last_syn_ms{0};
std::atomic<uint32_t> s_dropped{0};
std::atomic<bool> s_lost{false};  // evenement perdu depuis le dernier tour

app::Shared s_shared;
const ebus::Controller* s_controller = nullptr;

using app::nowMs;

struct EspRandom : rescue::Random {
  uint32_t next() override { return esp_random(); }
};

#if CONFIG_EBUS_V5_LISTEN_ONLY
// Tache bus de la bibliotheque, pile de 3 Ko : copie dans la file, rien
// d'autre (ni journal, ni allocation, ni attente).
void onProtocol(const ebus::ProtocolInfo& info) {
  const glue::Event ev = glue::fromProtocolInfo(info);
  if (ev.kind == glue::Event::Kind::ignore && !ev.observed &&
      !ev.counts_as_error)
    return;
  if (xQueueSend(s_events, &ev, 0) != pdTRUE) {
    s_dropped.fetch_add(1);
    s_lost.store(true);  // le secours doit le savoir : silence complet
  }
}

void onTrace(const ebus::BusEventInfo& info) {
  if (glue::isSyn(info.byte)) s_last_syn_ms.store(nowMs());
}

bool startListening(ebus::Controller& controller) {
  ebus::EbusConfig cfg;
  cfg.runtime.address = 0xff;  // aucune adresse utile : on n'emet pas
  // (esclave associe 0x04 : absent de ce bus, cf. ebusctl info)
  // Explicite : la bibliotheque filtre les rappels d'erreur sous ce niveau,
  // et les B510 en echec arrivent par des erreurs.
  cfg.runtime.log_level = ebus::LogLevel::error;
  cfg.runtime.system_inquiry = false;
  cfg.runtime.system_response = false;
  cfg.runtime.device.scan_on_startup = false;
  cfg.runtime.network.enable_server = false;
  cfg.bus.uart_port = UART_NUM_1;  // UART0 = IO20/21, les LED du v5
  cfg.bus.rx_pin = CONFIG_EBUS_V5_RX_GPIO;
  cfg.bus.tx_pin = CONFIG_EBUS_V5_TX_GPIO;  // jamais route (correctif RX seul)
  cfg.bus.timer_group = 1;
  cfg.bus.timer_idx = 0;
  if (!controller.configure(cfg)) return false;
  // Le Delegate de la bibliotheque prend un objet appelable, pas un
  // pointeur de fonction : lambdas sans capture.
  controller.setProtocolCallback(
      [](const ebus::ProtocolInfo& info) { onProtocol(info); });
  controller.setTraceCallback(
      [](const ebus::BusEventInfo& info) { onTrace(info); });
  return controller.start();
}
#endif

void logDetection(const rescue::Detection& d) {
  switch (d.seen) {
    case rescue::Seen::foreign_ok:
      ESP_LOGI(TAG, "B510 acquitte de %02x : maitre actif", d.source);
      break;
    case rescue::Seen::foreign_failed:
      ESP_LOGW(TAG, "B510 de %02x non acquitte", d.source);
      break;
    default:
      break;
  }
}

}  // namespace

namespace app {
Shared& shared() { return s_shared; }
uint32_t droppedEvents() { return s_dropped.load(); }
const ebus::Controller* controller() { return s_controller; }
uint64_t nowMs() { return static_cast<uint64_t>(esp_timer_get_time() / 1000); }
bool synRecent(uint64_t now_ms) {
  const uint64_t syn = s_last_syn_ms.load();
  return syn != 0 && now_ms - syn < 1000;
}
}  // namespace app

extern "C" void app_main() {
#if CONFIG_EBUS_V5_LISTEN_ONLY
  ESP_LOGI(TAG, "ebus-v5-fw E1, variante LISTEN_ONLY (RX IO%d, TX non configure)",
           CONFIG_EBUS_V5_RX_GPIO);
#else
  ESP_LOGW(TAG, "ebus-v5-fw E1, variante normale : bus NON demarre");
#endif
  static StaticSemaphore_t mtx_buf;
  s_shared.mtx = xSemaphoreCreateMutexStatic(&mtx_buf);

  s_events = xQueueCreateStatic(kQueueLen, sizeof(glue::Event),
                                s_queue_storage, &s_queue_buf);

  static EspRandom rng;
  rescue::Params params;
  params.own = kOwn;
  params.armed = false;           // armement (API + bouton) : etapes suivantes
  params.setpoint_valid = false;  // consigne vide : aucune emission
  params.simulation = true;
  static rescue::Rescue rescue(params, rng, nowMs());

#if CONFIG_EBUS_V5_LISTEN_ONLY
  static ebus::Controller controller;
  if (startListening(controller)) {
    s_controller = &controller;
    app::Lock l;
    s_shared.bus_started = true;
  } else {
    ESP_LOGE(TAG, "demarrage de l'ecoute impossible");
  }
#endif
  // Reseau apres le bus : la bibliotheque installe le service d'interruptions
  // GPIO elle-meme.
  app::netStart();
  app::httpStart();
  app::consoleStart();

  // Au-dessus des taches ebus_reactor et httpd (5), sous le Wi-Fi et la
  // tache bus : la boucle (100 ms) ne doit pas etre affamee par une charge
  // HTTP, sinon la file s_events deborde.
  vTaskPrioritySet(nullptr, 6);

  // Demarrage arrive jusqu'ici : l'image est gardee (retour arriere sinon).
  // TODO E8 : ne valider qu'apres 2 min de bus sain (conception §7).
  esp_ota_mark_app_valid_cancel_rollback();
  ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));

  rescue::State last_state = rescue.state();
  uint64_t last_stats = nowMs();
  uint64_t last_lib_check = nowMs();
  uint32_t lib_dropped_seen = 0;
  uint32_t telegrams = 0, errors = 0;

  for (;;) {
    const uint64_t now = nowMs();
    glue::Event ev;
    while (xQueueReceive(s_events, &ev, 0) == pdTRUE) {
      {
        app::Lock l;
        if (ev.observed) {
          ++s_shared.telegrams;
          s_shared.seen.record(ev.master, ev.len, ev.slave, ev.slave_len, now);
        }
        if (ev.counts_as_error) {
          ++s_shared.errors;
          ++s_shared.perr[ev.perr < app::kPerrSlots ? ev.perr
                                                    : app::kPerrSlots - 1];
        }
      }
      if (ev.observed) ++telegrams;
      if (ev.counts_as_error) ++errors;
      logDetection(glue::apply(ev, rescue, kOwn, now));
    }
    // Pertes dans les files de la bibliotheque (evincees sans rappel) :
    // relevees chaque seconde dans ses metriques, meme effet qu'une perte
    // dans notre file.
    if (s_controller != nullptr && now - last_lib_check >= 1000) {
      last_lib_check = now;
      uint32_t dropped = 0;
      s_controller->fetchMetrics([&](const ebus::Metrics& m) {
        dropped = m.reactor.protocol_queue_dropped +
                  m.reactor.bus_queue_dropped +
                  m.reactor.signal_queue_dropped;
      });
      if (dropped != lib_dropped_seen) {
        lib_dropped_seen = dropped;
        s_lost.store(true);
        app::Lock l;
        s_shared.lib_dropped = dropped;
      }
    }
    if (s_lost.exchange(false)) rescue.onEventsLost(now);
    const uint64_t syn = s_last_syn_ms.load();
    if (syn != 0) rescue.onSyn(syn);

    switch (rescue.tick(now)) {
      case rescue::Action::would_send:
        ESP_LOGI(TAG, "SIMULATION : enverrait la consigne de secours");
        break;
      case rescue::Action::send:
        // Impossible en E0 (simulation forcee) : par prudence, DEFAUT.
        ESP_LOGE(TAG, "envoi demande en E0 : passage en DEFAUT");
        rescue.enterFault(now);
        break;
      case rescue::Action::none:
        break;
    }

    {
      app::Lock l;
      s_shared.last_syn_ms = syn;
      s_shared.rescue_state = rescue.state();
      s_shared.rescue_reason = rescue.lastReason();
    }
    if (rescue.state() != last_state) {
      ESP_LOGW(TAG, "secours : %s -> %s (%s)", rescue::toString(last_state),
               rescue::toString(rescue.state()),
               rescue::toString(rescue.lastReason()));
      last_state = rescue.state();
    }
    if (now - last_stats >= 60000) {
      ESP_LOGI(TAG,
               "telegrammes %" PRIu32 ", erreurs %" PRIu32
               ", file pleine %" PRIu32 ", dernier SYN il y a %" PRIu64 " ms",
               telegrams, errors, s_dropped.load(),
               syn && now > syn ? now - syn : 0);
      last_stats = now;
    }

    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}
