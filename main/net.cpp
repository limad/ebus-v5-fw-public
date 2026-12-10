// SPDX-License-Identifier: GPL-3.0-or-later
// Wi-Fi station seule (pas de point d'acces ni de portail) et console USB.
// Identifiants dans la NVS, saisis par la console : `wifi set SSID MOTDEPASSE`.
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esp_console.h"
#include "esp_event.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "shared.hpp"

namespace app {
namespace {

constexpr const char* TAG = "net";
constexpr const char* kNs = "wifi";
constexpr const char* kHostname = "ebus-v5";

esp_netif_t* s_sta = nullptr;
std::atomic<bool> s_connected{false};
std::atomic<bool> s_have_creds{false};
std::atomic<bool> s_ntp_ok{false};

// Rappel du client NTP (tache lwip, pile courte) : un drapeau, pas de journal.
void onTimeSync(struct timeval*) { s_ntp_ok.store(true); }
std::atomic<uint32_t> s_disconnects{0};
esp_timer_handle_t s_retry = nullptr;
uint32_t s_retry_ms = 0;  // tache des evenements seulement

bool loadCreds(wifi_config_t& cfg) {
  nvs_handle_t h;
  if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) return false;
  // Tampons avec la place du terminateur : un SSID de 32 octets ou un mot
  // de passe de 63 tiennent (les champs de wifi_config_t n'en ont pas).
  char ssid[sizeof cfg.sta.ssid + 1] = {};
  char pass[sizeof cfg.sta.password + 1] = {};
  size_t ls = sizeof ssid, lp = sizeof pass;
  const bool ok = nvs_get_str(h, "ssid", ssid, &ls) == ESP_OK &&
                  nvs_get_str(h, "pass", pass, &lp) == ESP_OK;
  nvs_close(h);
  if (!ok || ssid[0] == 0) return false;
  std::memcpy(cfg.sta.ssid, ssid, std::strlen(ssid));
  std::memcpy(cfg.sta.password, pass, std::strlen(pass));
  return true;
}

void applyCreds() {
  wifi_config_t cfg = {};
  s_have_creds = loadCreds(cfg);
  if (!s_have_creds) {
    ESP_LOGW(TAG, "Aucun identifiant Wi-Fi enregistré : à saisir par la console USB (wifi set SSID MOTDEPASSE)");
    return;
  }
  cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
  cfg.sta.pmf_cfg.capable = true;
  esp_wifi_disconnect();
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
  esp_wifi_connect();
  // %.32s : le champ ssid n'a pas de terminateur quand le SSID fait 32 octets
  ESP_LOGI(TAG, "Connexion au Wi-Fi « %.32s »", reinterpret_cast<char*>(cfg.sta.ssid));
}

void onEvent(void*, esp_event_base_t base, int32_t id, void* data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    applyCreds();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    s_connected = false;
    ++s_disconnects;
    // Reconnexion espacee (2 s, doublee jusqu'a 30 s) : sans routeur, des
    // balayages Wi-Fi continus prendraient le coeur unique a la tache bus.
    s_retry_ms = s_retry_ms == 0 ? 2000 : (s_retry_ms >= 15000 ? 30000 : s_retry_ms * 2);
    if (s_have_creds && s_retry) {
      esp_timer_stop(s_retry);
      esp_timer_start_once(s_retry, uint64_t{s_retry_ms} * 1000);
    }
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    const auto* ev = static_cast<ip_event_got_ip_t*>(data);
    s_connected = true;
    s_retry_ms = 0;
    ESP_LOGI(TAG, "Wi-Fi connecté, adresse IP " IPSTR, IP2STR(&ev->ip_info.ip));
    static bool sntp_started = false;
    if (!sntp_started) {
      // Heure reelle pour dater le journal (et plus tard le push).
      esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
      c.sync_cb = &onTimeSync;
      sntp_started = esp_netif_sntp_init(&c) == ESP_OK;
      if (!sntp_started) ESP_LOGW(TAG, "client NTP non démarré : journal daté en temps depuis le démarrage");
    }
  }
}

void onRetry(void*) {
  if (s_have_creds && !s_connected) esp_wifi_connect();
}

int cmdWifi(int argc, char** argv) {
  if (argc >= 2 && std::strcmp(argv[1], "set") == 0 && argc == 4) {
    if (std::strlen(argv[2]) > 32 || std::strlen(argv[3]) > 63) {
      printf("SSID <= 32, mot de passe <= 63 caracteres\n");
      return 1;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(kNs, NVS_READWRITE, &h);
    if (err == ESP_OK) {
      err = nvs_set_str(h, "ssid", argv[2]);
      if (err == ESP_OK) err = nvs_set_str(h, "pass", argv[3]);
      if (err == ESP_OK) err = nvs_commit(h);
      nvs_close(h);
    }
    if (err != ESP_OK) {
      printf("ecriture NVS impossible : %s\n", esp_err_to_name(err));
      return 1;
    }
    printf("enregistre, connexion...\n");
    applyCreds();
    return 0;
  }
  if (argc == 2 && std::strcmp(argv[1], "clear") == 0) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(kNs, NVS_READWRITE, &h);
    if (err == ESP_OK) {
      err = nvs_erase_all(h);
      if (err == ESP_OK) err = nvs_commit(h);
      nvs_close(h);
    }
    if (err != ESP_OK) {
      printf("effacement NVS impossible : %s\n", esp_err_to_name(err));
      return 1;
    }
    s_have_creds = false;
    esp_wifi_disconnect();
    printf("identifiants effaces\n");
    return 0;
  }
  if (argc == 1 || (argc == 2 && std::strcmp(argv[1], "status") == 0)) {
    wifi_ap_record_t ap = {};
    esp_netif_ip_info_t ip = {};
    esp_netif_get_ip_info(s_sta, &ip);
    if (s_connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
      printf("connecte a \"%s\", RSSI %d dBm, IP " IPSTR "\n",
             reinterpret_cast<char*>(ap.ssid), ap.rssi, IP2STR(&ip.ip));
    } else {
      printf("non connecte (%s), deconnexions %" PRIu32 "\n",
             s_have_creds ? "identifiants presents" : "aucun identifiant",
             s_disconnects.load());
    }
    return 0;
  }
  printf("usage : wifi [status] | wifi set SSID MOTDEPASSE | wifi clear\n");
  return 1;
}

int cmdStatus(int, char**) {
  const uint64_t now = nowMs();
  uint32_t telegrams, errors;
  size_t keys;
  bool started;
  {
    Lock l;
    telegrams = shared().telegrams;
    errors = shared().errors;
    keys = shared().seen.size();
    started = shared().bus_started;
  }
  printf("uptime %" PRIu64 " s, tas %" PRIu32 " (min %" PRIu32 ")\n",
         now / 1000, esp_get_free_heap_size(),
         esp_get_minimum_free_heap_size());
  printf("bus %s, signal %s, telegrammes %" PRIu32 ", erreurs %" PRIu32
         ", cles %u, file pleine %" PRIu32 "\n",
         started ? "demarre (ecoute seule)" : "NON demarre",
         synRecent(now) ? "oui" : "non", telegrams, errors,
         static_cast<unsigned>(keys), droppedEvents());
  return 0;
}

int cmdReboot(int, char**) {
  esp_restart();
  return 0;
}

}  // namespace

bool wifiConnected() { return s_connected; }

bool ntpSynced() { return s_ntp_ok.load(); }

void netStart() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
      err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_LOGE(TAG, "NVS illisible (%s) : effacee, identifiants perdus",
             esp_err_to_name(err));
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);
  logLoadLevel();
  // Heure de Paris pour les dates affichees ; le journal garde l'heure UTC.
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  s_sta = esp_netif_create_default_wifi_sta();
  esp_netif_set_hostname(s_sta, kHostname);
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  esp_timer_create_args_t retry = {};
  retry.callback = &onRetry;
  retry.name = "wifi_retry";
  ESP_ERROR_CHECK(esp_timer_create(&retry, &s_retry));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             &onEvent, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                             &onEvent, nullptr));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  // Pas d'economie d'energie, des avant le demarrage du Wi-Fi : latence des
  // interruptions UART et du reseau stable des la premiere connexion.
  if (esp_wifi_set_ps(WIFI_PS_NONE) != ESP_OK)
    ESP_LOGW(TAG, "Économie d'énergie Wi-Fi non désactivée : la latence réseau peut varier");
  ESP_ERROR_CHECK(esp_wifi_start());
}

#if !CONFIG_EBUS_V5_LISTEN_ONLY
int cmdTx(int argc, char** argv) {
  if (argc == 2 && std::strcmp(argv[1], "off") == 0) {
    txOff("arrêt demandé sur la console");
    printf("emission relachee\n");
    return 0;
  }
  if (argc == 2 && std::strcmp(argv[1], "clear") == 0) {
    printf(txClearFault() ? "defaut leve\n" : "aucun defaut\n");
    return 0;
  }
  printf("usage : tx off | tx clear\n");
  return 1;
}
#endif

int cmdAccess(int argc, char** argv) {
  if (argc == 2 && std::strcmp(argv[1], "clear") == 0) {
    accessClear();
    printf("liste d'adresses effacee : acces ouvert\n");
    return 0;
  }
  printf("usage : access clear\n");
  return 1;
}

void consoleStart() {
  esp_console_repl_t* repl = nullptr;
  esp_console_repl_config_t cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
  cfg.prompt = "ebus-v5>";
  cfg.max_cmdline_length = 160;
  esp_console_dev_usb_serial_jtag_config_t dev =
      ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&dev, &cfg, &repl));
  const esp_console_cmd_t cmds[] = {
      {.command = "wifi",
       .help = "wifi [status] | wifi set SSID MOTDEPASSE | wifi clear",
       .hint = nullptr, .func = &cmdWifi, .argtable = nullptr,
       .func_w_context = nullptr, .context = nullptr},
      {.command = "status", .help = "etat du bus et de la memoire",
       .hint = nullptr, .func = &cmdStatus, .argtable = nullptr,
       .func_w_context = nullptr, .context = nullptr},
      {.command = "ota",
       .help = "ota [status] | ota token JETON (16 a 64 car.) | ota clear",
       .hint = nullptr, .func = &cmdOta, .argtable = nullptr,
       .func_w_context = nullptr, .context = nullptr},
      {.command = "access", .help = "access clear : ouvre l'API a tout le reseau",
       .hint = nullptr, .func = &cmdAccess, .argtable = nullptr,
       .func_w_context = nullptr, .context = nullptr},
#if !CONFIG_EBUS_V5_LISTEN_ONLY
      {.command = "tx", .help = "tx off : relache l'emission | tx clear : leve le defaut",
       .hint = nullptr, .func = &cmdTx, .argtable = nullptr,
       .func_w_context = nullptr, .context = nullptr},
#endif
      {.command = "reboot", .help = "redemarrer", .hint = nullptr,
       .func = &cmdReboot, .argtable = nullptr, .func_w_context = nullptr,
       .context = nullptr},
  };
  for (const auto& c : cmds) ESP_ERROR_CHECK(esp_console_cmd_register(&c));
  ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

}  // namespace app
