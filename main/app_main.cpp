// SPDX-License-Identifier: GPL-3.0-or-later
// E1 : LISTEN_ONLY ecoute le bus, tient la table /seen et fait tourner
// l'automate de secours en simulation (journal seulement) ; Wi-Fi station,
// console USB et API HTTP en lecture seule.
// E5 : la variante normale ecoute de meme, avec notre adresse maitre et sans
// jamais repondre quand on l'adresse ; TX reste relache (non route) jusqu'a
// une activation par l'API, sous garde (tx.cpp), pour des lectures seulement.
#include <atomic>
#include <cinttypes>
#include <ctime>
#include <cstdint>
#include <string_view>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "observe/seen.hpp"
#include "esp_rom_sys.h"
#include "driver/gpio.h"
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
#if CONFIG_EBUS_V5_LED_ACTIVE_LOW
constexpr bool kLedActiveLow = true;
#else
constexpr bool kLedActiveLow = false;
#endif

std::atomic<bool> s_rx_activity{false};

// LED verte : allumee pendant un tour de boucle (100 ms) apres tout octet
// recu autre que SYN.
void ledInit() {
#if CONFIG_EBUS_V5_LED_RX_GPIO >= 0
  gpio_config_t c = {};
  c.pin_bit_mask = 1ULL << CONFIG_EBUS_V5_LED_RX_GPIO;
  c.mode = GPIO_MODE_OUTPUT;
  c.intr_type = GPIO_INTR_DISABLE;
  if (gpio_config(&c) == ESP_OK)
    gpio_set_level(static_cast<gpio_num_t>(CONFIG_EBUS_V5_LED_RX_GPIO),
                   kLedActiveLow ? 1 : 0);
#endif
}

void ledRx(bool on) {
#if CONFIG_EBUS_V5_LED_RX_GPIO >= 0
  gpio_set_level(static_cast<gpio_num_t>(CONFIG_EBUS_V5_LED_RX_GPIO),
                 on != kLedActiveLow);
#else
  (void)on;
#endif
}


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

// Tache bus de la bibliotheque, pile de 3 Ko : copie dans la file, rien
// d'autre (ni journal, ni allocation, ni attente).
void onProtocol(const ebus::ProtocolInfo& info) {
#if !CONFIG_EBUS_V5_LISTEN_ONLY
  app::txOnProtocol(info);  // resultat d'une de nos lectures
#endif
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
  if (!glue::isSyn(info.byte)) s_rx_activity.store(true, std::memory_order_relaxed);
  // Horodatage de reception (horloge de la bibliotheque = esp_timer, meme
  // domaine que nowMs()), pas celui du traitement : un SYN reste en file
  // sous charge ne doit pas paraitre recent (revue Codex).
  if (glue::isSyn(info.byte)) {
    const auto us = info.timestamp.time_since_epoch().count();
    s_last_syn_ms.store(us > 0 ? static_cast<uint64_t>(us) / 1000 : nowMs());
  }
}

// Part du temps (pour mille) ou la broche RX est basse, mesuree pendant
// duration_ms avant le demarrage du bus (la bibliotheque reconfigure ensuite
// la broche).
uint32_t sampleRxLowPermille(uint32_t duration_ms) {
  const auto pin = static_cast<gpio_num_t>(CONFIG_EBUS_V5_RX_GPIO);
  gpio_config_t c = {};
  c.pin_bit_mask = 1ULL << CONFIG_EBUS_V5_RX_GPIO;
  c.mode = GPIO_MODE_INPUT;
  c.pull_up_en = GPIO_PULLUP_ENABLE;
  c.pull_down_en = GPIO_PULLDOWN_DISABLE;
  c.intr_type = GPIO_INTR_DISABLE;
  if (gpio_config(&c) != ESP_OK) return 0;
  uint32_t low = 0, n = 0;
  const int64_t end = esp_timer_get_time() + int64_t{duration_ms} * 1000;
  while (esp_timer_get_time() < end) {
    if (gpio_get_level(pin) == 0) ++low;
    ++n;
    esp_rom_delay_us(50);
  }
  return n ? low * 1000 / n : 0;
}

bool rxInverted(uint32_t low_permille) {
#if CONFIG_EBUS_V5_RX_INVERTED
  (void)low_permille;
  return true;
#elif CONFIG_EBUS_V5_RX_NORMAL
  (void)low_permille;
  return false;
#else
  return observe::rxLooksInverted(low_permille);
#endif
}

bool startListening(ebus::Controller& controller, bool rx_invert) {
  ebus::EbusConfig cfg;
#if CONFIG_EBUS_V5_LISTEN_ONLY
  cfg.runtime.address = 0xff;  // aucune adresse utile : on n'emet pas
  // (esclave associe 0x04 : absent de ce bus, cf. ebusctl info)
#else
  cfg.runtime.address = kOwn;  // pour nos lectures ; jamais de reponse
#endif
  // Explicite : la bibliotheque filtre les rappels d'erreur sous ce niveau,
  // et les B510 en echec arrivent par des erreurs.
  cfg.runtime.log_level = ebus::LogLevel::error;
  cfg.runtime.system_inquiry = false;
  cfg.runtime.system_response = false;
  cfg.runtime.device.scan_on_startup = false;
  cfg.runtime.network.enable_server = false;
  cfg.bus.uart_port = UART_NUM_1;  // UART0 = IO20/21, les LED du v5
  cfg.bus.rx_pin = CONFIG_EBUS_V5_RX_GPIO;
  // Ecoute seule : jamais route (0001). Normale : route seulement par
  // Controller::routeTx (0005, tx.cpp).
  cfg.bus.tx_pin = CONFIG_EBUS_V5_TX_GPIO;
  cfg.bus.rx_invert = rx_invert;  // correctif 0003
  cfg.bus.timer_group = 1;
  cfg.bus.timer_idx = 0;
  if (!controller.configure(cfg)) return false;
#if !CONFIG_EBUS_V5_LISTEN_ONLY
  // Adresse 37/3C : on observe ce qui nous est adresse sans ACK ni reponse.
  controller.setReactive(false);
#endif
  // Le Delegate de la bibliotheque prend un objet appelable, pas un
  // pointeur de fonction : lambdas sans capture.
  controller.setProtocolCallback(
      [](const ebus::ProtocolInfo& info) { onProtocol(info); });
  controller.setTraceCallback(
      [](const ebus::BusEventInfo& info) { onTrace(info); });
  return controller.start();
}

const char* addrName(uint8_t a) {
  switch (a) {
    case 0x03: return "chaudière, maître";
    case 0x08: return "chaudière";
    case 0x10: return "MiGo";
    case 0x15: return "MiGo, esclave";
    case 0x31: return "box ebusd";
    case 0x36: return "box ebusd, esclave";
    case 0xfe: return "diffusion";
    default: return "inconnu";
  }
}

// Regulateurs vus envoyer SetModeOverride (B510) : le journal n'annonce
// en info que leur arrivee et leur silence, chaque telegramme est en debug.
struct Pilot {
  uint8_t addr;
  uint64_t last_ms;
  bool announced;
};
Pilot s_pilots[4] = {};
constexpr uint64_t kPilotSilenceMs = 120000;

void logDetection(const rescue::Detection& d, uint64_t now) {
  switch (d.seen) {
    case rescue::Seen::foreign_ok: {
      ESP_LOGD(TAG, "SetModeOverride (B510) de %02x (%s) acquitté par la chaudière",
               d.source, addrName(d.source));
      Pilot* p = nullptr;
      for (auto& x : s_pilots)
        if (x.last_ms && x.addr == d.source) p = &x;
      if (!p)
        for (auto& x : s_pilots)
          if (!x.last_ms || (!p && now - x.last_ms > kPilotSilenceMs)) { p = &x; break; }
      if (!p) break;
      if (p->addr != d.source || !p->announced) {
        ESP_LOGI(TAG, "Régulateur %02x (%s) actif : il envoie SetModeOverride à la chaudière, qui l'acquitte",
                 d.source, addrName(d.source));
      }
      p->addr = d.source;
      p->last_ms = now;
      p->announced = true;
      break;
    }
    case rescue::Seen::foreign_failed:
      ESP_LOGW(TAG, "SetModeOverride (B510) de %02x (%s) non acquitté par la chaudière : télégramme perdu ou refusé",
               d.source, addrName(d.source));
      break;
    default:
      break;
  }
}

void checkPilots(uint64_t now) {
  for (auto& x : s_pilots) {
    if (x.announced && now - x.last_ms > kPilotSilenceMs) {
      ESP_LOGW(TAG, "Régulateur %02x (%s) silencieux : plus de SetModeOverride depuis %u s",
               x.addr, addrName(x.addr), static_cast<unsigned>((now - x.last_ms) / 1000));
      x.announced = false;
    }
  }
}

const char* stateText(rescue::State s) {
  switch (s) {
    case rescue::State::listen: return "écoute (n'émet rien)";
    case rescue::State::active: return "émission de la consigne de secours";
    case rescue::State::pause: return "pause (un régulateur a repris la main)";
    case rescue::State::fault: return "défaut (émission bloquée)";
  }
  return "?";
}

const char* reasonText(rescue::Reason r) {
  switch (r) {
    case rescue::Reason::boot: return "démarrage";
    case rescue::Reason::armed: return "secours armé";
    case rescue::Reason::disarmed: return "secours désarmé";
    case rescue::Reason::setpoint_invalid: return "consigne de secours invalide";
    case rescue::Reason::foreign_master: return "un autre régulateur envoie SetModeOverride";
    case rescue::Reason::no_syn: return "plus de signal sur le bus (aucun SYN)";
    case rescue::Reason::error_rate: return "trop d'erreurs sur le bus";
    case rescue::Reason::send_failed: return "échec d'envoi";
    case rescue::Reason::send_result_missing: return "résultat d'envoi absent";
    case rescue::Reason::fault: return "défaut";
    case rescue::Reason::fault_cleared: return "défaut levé";
    case rescue::Reason::takeover: return "aucun régulateur depuis le délai de garde : le secours prend le relais";
    case rescue::Reason::yield: return "un régulateur est revenu : le secours se retire";
    case rescue::Reason::resume: return "reprise";
    case rescue::Reason::events_lost: return "des événements du bus ont été perdus";
    case rescue::Reason::clock_backwards: return "horloge revenue en arrière";
  }
  return "?";
}

}  // namespace

namespace app {
Shared& shared() { return s_shared; }
uint32_t droppedEvents() { return s_dropped.load(); }
const ebus::Controller* controller() { return s_controller; }
uint64_t nowMs() { return static_cast<uint64_t>(esp_timer_get_time() / 1000); }
uint64_t lastSynMs() { return s_last_syn_ms.load(); }
bool synRecent(uint64_t now_ms) {
  const uint64_t syn = s_last_syn_ms.load();
  return syn != 0 && now_ms - syn < 1000;
}
}  // namespace app

extern "C" void app_main() {
#if !CONFIG_EBUS_V5_LISTEN_ONLY
  app::txCapturePin();  // etat de reset de IO10, avant tout
#endif
  app::logInit();
#if CONFIG_EBUS_V5_LISTEN_ONLY
  ESP_LOGI(TAG, "ebus-v5-fw %s, variante écoute seule : réception sur IO%d, émission impossible (TX non configuré)",
           esp_app_get_description()->version, CONFIG_EBUS_V5_RX_GPIO);
#else
  ESP_LOGW(TAG, "ebus-v5-fw %s, variante émission : réception sur IO%d, TX (IO%d) relâché jusqu'à une activation par l'API, lectures seulement",
           esp_app_get_description()->version, CONFIG_EBUS_V5_RX_GPIO, CONFIG_EBUS_V5_TX_GPIO);
#endif
  ledInit();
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

  const uint32_t rx_low = sampleRxLowPermille(400);
  const bool rx_inv = rxInverted(rx_low);
  ESP_LOGI(TAG, "Ligne RX (IO%d) au niveau bas %" PRIu32 " ‰ du temps avant l'écoute : polarité %s",
           CONFIG_EBUS_V5_RX_GPIO, rx_low, rx_inv ? "inversée, corrigée par l'UART" : "normale");
  {
    app::Lock l;
    s_shared.rx_inverted = rx_inv;
    s_shared.rx_boot_low_permille = rx_low;
  }
  static ebus::Controller controller;
  if (startListening(controller, rx_inv)) {
    s_controller = &controller;
    // Pile de ebus_bus trop juste pour formater une ligne de journal.
    app::logSkipTask("ebus_bus");
    app::Lock l;
    s_shared.bus_started = true;
  } else {
    ESP_LOGE(TAG, "Écoute du bus impossible à démarrer : aucun télégramme ne sera reçu");
  }
  // Reseau apres le bus : la bibliotheque installe le service d'interruptions
  // GPIO elle-meme.
  app::netStart();
  app::defsInit();
  app::trafficInit();
  app::accessInit();
#if !CONFIG_EBUS_V5_LISTEN_ONLY
  app::txInit(s_controller ? &controller : nullptr, rx_inv);
#endif
  app::httpStart();
  app::pushStart();
  app::consoleStart();

  // Au-dessus des taches ebus_reactor et httpd (5), sous le Wi-Fi et la
  // tache bus : la boucle (100 ms) ne doit pas etre affamee par une charge
  // HTTP, sinon la file s_events deborde.
  vTaskPrioritySet(nullptr, 6);

  // Une image installee par le reseau n'est validee qu'une fois le bus et le
  // Wi-Fi en marche (otaBootTick) ; sinon retour a la precedente.
  app::otaInit();
  ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));

  rescue::State last_state = rescue.state();
  uint64_t last_stats = nowMs();
  uint32_t stats_minutes = 0;
  bool time_logged = false;
  uint64_t last_lib_check = nowMs();
  uint32_t lib_dropped_seen = 0;
  uint32_t telegrams = 0, errors = 0;
  // Diagnostic RX : niveau de la broche echantillonne a chaque tour (100 ms),
  // part du temps a l'etat bas sur les 100 derniers tours.
  uint8_t rx_ring[100] = {};
  size_t rx_idx = 0;
  uint32_t rx_lows = 0;

  for (;;) {
    const uint64_t now = nowMs();
    glue::Event ev;
    while (xQueueReceive(s_events, &ev, 0) == pdTRUE) {
      {
        app::Lock l;
        if (ev.observed) {
          ++s_shared.telegrams;
          s_shared.seen.record(ev.master, ev.len, ev.slave, ev.slave_len, now);
          s_shared.traffic.record(ev.master, ev.len, false, now, app::epochS(now));
        } else if (ev.counts_as_error && ev.len >= 4) {
          s_shared.traffic.record(ev.master, ev.len, true, now, app::epochS(now));
        }
      }
      // Hors du verrou de l'etat partage : le cache a le sien.
      if (ev.observed) app::defsObserve(ev.master, ev.len, ev.slave, ev.slave_len, now);
      {
        app::Lock l;
        if (ev.counts_as_error) {
          ++s_shared.errors;
          ++s_shared.perr[ev.perr < app::kPerrSlots ? ev.perr
                                                    : app::kPerrSlots - 1];
          app::ErrRec& r = s_shared.last_errs[s_shared.last_errs_next++ % app::kErrRecs];
          r.ms = now;
          r.perr = ev.perr;
          r.len = ev.len < sizeof r.master ? ev.len : sizeof r.master;
          std::memcpy(r.master, ev.master, r.len);
        }
      }
      if (ev.observed) ++telegrams;
      if (ev.counts_as_error) ++errors;
      logDetection(glue::apply(ev, rescue, kOwn, now), now);
    }
    app::trafficTick(now);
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
      // Taches de la bibliotheque reellement creees et en marche : sa
      // creation de tache n'est pas verifiee (ServiceThread::start), une
      // tache absente a sa pile « libre » egale a sa taille.
      bool bus_alive = false, reactor_alive = false;
      int32_t bus_free = -1, reactor_free = -1;
      s_controller->fetchStatus([&](const ebus::SystemResources& r) {
        for (const auto& t : r.threads) {
          const bool alive = t.stack_free >= 0 && t.stack_free < t.stack_size;
          const std::string_view n = t.name;
          if (n == "ebus_bus") { bus_alive = alive; bus_free = t.stack_free; }
          if (n == "ebus_reactor") { reactor_alive = alive; reactor_free = t.stack_free; }
        }
      });
      {
        app::Lock l;
        s_shared.lib_threads_ok = bus_alive && reactor_alive;
        s_shared.bus_stack_free = bus_free;
        s_shared.reactor_stack_free = reactor_free;
      }
      if (dropped != lib_dropped_seen) {
        lib_dropped_seen = dropped;
        s_lost.store(true);
        app::Lock l;
        s_shared.lib_dropped = dropped;
      }
    }
    if (s_lost.exchange(false)) rescue.onEventsLost(now);
    {
      const uint8_t low =
          gpio_get_level(static_cast<gpio_num_t>(CONFIG_EBUS_V5_RX_GPIO)) == 0;
      rx_lows = rx_lows - rx_ring[rx_idx] + low;
      rx_ring[rx_idx] = low;
      rx_idx = (rx_idx + 1) % sizeof rx_ring;
      app::Lock l;
      s_shared.rx_level = low ? 0 : 1;
      s_shared.rx_low_pct = static_cast<uint8_t>(rx_lows);
    }
    {
      bool started;
      {
        app::Lock l;
        started = s_shared.bus_started && s_shared.lib_threads_ok;
      }
      app::otaBootTick(now, started);
    }
    const uint64_t syn = s_last_syn_ms.load();
    if (syn != 0) rescue.onSyn(syn);

    switch (rescue.tick(now)) {
      case rescue::Action::would_send:
        ESP_LOGI(TAG, "Simulation : le secours enverrait maintenant SetModeOverride à la chaudière (aucune émission réelle)");
        break;
      case rescue::Action::send:
        // Impossible en E0 (simulation forcee) : par prudence, DEFAUT.
        ESP_LOGE(TAG, "Envoi demandé alors que l'émission est interdite dans cette version : secours mis en défaut");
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
      ESP_LOGW(TAG, "Secours : %s → %s ; raison : %s", stateText(last_state),
               stateText(rescue.state()), reasonText(rescue.lastReason()));
      last_state = rescue.state();
    }
    if (now - last_stats >= 60000) {
      // Bilan : chaque minute en debug, chaque heure en info.
      const bool hour = ++stats_minutes % 60 == 0;
      ESP_LOG_LEVEL_LOCAL(hour ? ESP_LOG_INFO : ESP_LOG_DEBUG, TAG,
               "Bilan depuis le démarrage : %" PRIu32 " télégrammes, %" PRIu32
               " erreurs, %" PRIu32 " événements perdus ; dernier SYN il y a %" PRIu64 " ms",
               telegrams, errors, s_dropped.load(),
               syn && now > syn ? now - syn : 0);
      last_stats = now;
      checkPilots(now);
    }
    if (!time_logged && app::ntpSynced()) {
      time_logged = true;
      time_t t = time(nullptr);
      struct tm lt;
      localtime_r(&t, &lt);
      char buf[32];
      strftime(buf, sizeof buf, "%d/%m/%Y %H:%M:%S", &lt);
      ESP_LOGI(TAG, "Heure réelle obtenue par NTP : %s (heure de Paris)", buf);
    }

    ledRx(s_rx_activity.exchange(false, std::memory_order_relaxed));

    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}
