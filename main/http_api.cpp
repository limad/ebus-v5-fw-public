// SPDX-License-Identifier: GPL-3.0-or-later
// API HTTP : /api/v1/status, /seen, /metrics, /log en lecture ; IHM
// embarquee sur / ; OTA et redemarrage (avec jeton) dans ota.cpp.
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_chip_info.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <ebus/controller.hpp>

#include "observe/json_out.hpp"
#include "observe/log_ring.hpp"
#include "shared.hpp"

#if CONFIG_EBUS_V5_LISTEN_ONLY
#include "bus_glue/listen_only_guard.hpp"
#endif

namespace app {
void otaRegister(httpd_handle_t server);   // ota.cpp
void defsRegister(httpd_handle_t server);  // defs_store.cpp
void pushRegister(httpd_handle_t server);  // push.cpp
void trafficRegister(httpd_handle_t server);  // traffic.cpp
void accessRegister(httpd_handle_t server);   // access.cpp
#if !CONFIG_EBUS_V5_LISTEN_ONLY
void txRegister(httpd_handle_t server);       // tx.cpp
#endif
namespace {

constexpr const char* TAG = "http";
#if CONFIG_EBUS_V5_LISTEN_ONLY
constexpr bool kListenOnly = true;
#else
constexpr bool kListenOnly = false;
#endif
constexpr const char* kPerrNames[] = {
    "none",
    "passive_master",
    "passive_master_ack",
    "passive_slave",
    "passive_slave_ack",
    "reactive_master",
    "reactive_master_ack",
    "reactive_slave",
    "reactive_slave_ack",
    "active_master_echo",
    "active_master",
    "active_master_ack",
    "active_slave",
    "active_slave_ack",
};

bool sink(void* ctx, const char* d, size_t n) {
  return httpd_resp_send_chunk(static_cast<httpd_req_t*>(ctx), d, n) ==
         ESP_OK;
}

// Les gestionnaires tournent un par un dans la tache du serveur.
char s_buf[1024];

esp_err_t finish(httpd_req_t* req, observe::JsonOut& j) {
  j.flush();
  if (!j.ok()) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

void begin(httpd_req_t* req) {
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
}

const char* resetCause() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    default: return "unknown";
  }
}

// Chaque reponse ferme sa connexion : aucune session inactive (navigateur
// en keep-alive) n'occupe une des 7 places, et les connexions en trop
// attendent dans la file au lieu d'evincer une requete en cours.
struct Route {
  esp_err_t (*fn)(httpd_req_t*) = nullptr;
};
Route s_routes[40];
size_t s_route_count = 0;

esp_err_t dispatch(httpd_req_t* req) {
  const Route* r = static_cast<const Route*>(req->user_ctx);
  // Annonce la fermeture : un client (curl_multi de jeebusd) ne doit pas
  // reutiliser la connexion pour la requete suivante.
  httpd_resp_set_hdr(req, "Connection", "close");
  esp_err_t e;
  if (accessAllowed(req)) {
    e = r->fn(req);
  } else {
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_set_type(req, "application/json");
    e = httpd_resp_sendstr(req, "{\"error\":\"ip\"}");
  }
  httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
  return e;
}

esp_err_t getStatus(httpd_req_t* req) {
  begin(req);
  const uint64_t now = nowMs();
  observe::JsonOut j(s_buf, sizeof s_buf, &sink, req);
  const esp_app_desc_t* app = esp_app_get_description();
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);

  j.open('{').key("running").boolean(true);
  j.key("build").open('{').key("version").str(app->version);
  j.key("date").str(app->date).key("idf").str(app->idf_ver);
#if CONFIG_EBUS_V5_LISTEN_ONLY
  j.key("variant").str("listen_only");
#else
  j.key("variant").str("normal");
#endif
  j.close('}');
  j.key("chip").open('{').key("model").str("esp32c3");
  j.key("revision").num(static_cast<uint32_t>(chip.revision)).close('}');
  j.key("id").hex(mac, sizeof mac);
  j.key("hostname").str("ebus-v5");
  j.key("sta").open('{').key("connected").boolean(wifiConnected());
  wifi_ap_record_t ap = {};
  if (wifiConnected() && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
    j.key("ssid").str(reinterpret_cast<const char*>(ap.ssid));
    j.key("rssi").num(static_cast<int>(ap.rssi));
  }
  j.close('}');
  j.key("uptime").num(now / 1000);
  j.key("time").open('{').key("synced").boolean(timeSynced());
  j.key("boot_ms").num(bootEpochMs()).close('}');
  j.key("heap").open('{').key("free").num(esp_get_free_heap_size());
  j.key("min").num(esp_get_minimum_free_heap_size()).close('}');
  j.key("resetCause").str(resetCause());

  uint32_t telegrams, errors;
  bool started;
  uint64_t syn;
  rescue::State st;
  rescue::Reason why;
  bool rx_inv, threads_ok;
  int32_t bus_free, reactor_free;
  uint32_t rx_boot;
  uint8_t rx_pct, rx_lvl;
  {
    Lock l;
    telegrams = shared().telegrams;
    errors = shared().errors;
    started = shared().bus_started;
    syn = shared().last_syn_ms;
    st = shared().rescue_state;
    why = shared().rescue_reason;
    rx_inv = shared().rx_inverted;
    threads_ok = shared().lib_threads_ok;
    bus_free = shared().bus_stack_free;
    reactor_free = shared().reactor_stack_free;
    rx_boot = shared().rx_boot_low_permille;
    rx_pct = shared().rx_low_pct;
    rx_lvl = shared().rx_level;
  }
  j.key("ebus").open('{').key("started").boolean(started);
  j.key("listen_only").boolean(kListenOnly);
  j.key("threads_ok").boolean(threads_ok);
  j.key("stack_free").open('{').key("bus").num(static_cast<int>(bus_free));
  j.key("reactor").num(static_cast<int>(reactor_free)).close('}');
  // Pile libre au plus bas (octets) des autres taches qui ecrivent au journal.
  j.key("tasks").open('{');
  for (const char* name : {"main", "sys_evt", "httpd", "esp_timer", "tiT", "wifi", "push"}) {
    TaskHandle_t t = xTaskGetHandle(name);
    if (t) j.key(name).num(static_cast<uint32_t>(uxTaskGetStackHighWaterMark(t)));
  }
  j.close('}');
  j.key("signal").boolean(synRecent(now));
  j.key("last_syn_age_ms");
  if (syn) j.num(now > syn ? now - syn : 0); else j.null();
  j.key("telegrams").num(telegrams).key("errors").num(errors);
  j.key("push");
  pushStatus(j);
  j.key("rx").open('{').key("inverted").boolean(rx_inv);
  j.key("boot_low_permille").num(rx_boot);
  j.key("low_pct").num(static_cast<uint32_t>(rx_pct));
  j.key("level").num(static_cast<uint32_t>(rx_lvl)).key("glitch_filter");
  accessStatus(j);
  j.close('}');
#if !CONFIG_EBUS_V5_LISTEN_ONLY
  j.key("tx");
  txStatus(j);
#endif
  j.close('}');
  const esp_partition_t* run = esp_ota_get_running_partition();
  j.key("ota").open('{').key("partition").str(run ? run->label : "?");
  j.key("pending").boolean(otaPending()).close('}');
  j.key("rescue").open('{').key("state").str(rescue::toString(st));
  j.key("reason").str(rescue::toString(why));
  j.key("armed").boolean(false).key("simulation").boolean(true).close('}');
  j.close('}');
  return finish(req, j);
}

esp_err_t getSeen(httpd_req_t* req) {
  begin(req);
  const uint64_t now = nowMs();
  observe::JsonOut j(s_buf, sizeof s_buf, &sink, req);
  size_t n;
  uint32_t overflow;
  uint64_t total;
  {
    Lock l;
    n = shared().seen.size();
    overflow = shared().seen.overflow();
    total = shared().seen.total();
  }
  j.open('{').key("now_ms").num(now).key("total").num(total);
  j.key("overflow").num(overflow).key("entries").open('[');
  // Les entrees ne sont jamais retirees : indice stable, copie une a une.
  for (size_t i = 0; i < n && j.ok(); ++i) {
    observe::SeenEntry e;
    {
      Lock l;
      e = shared().seen.at(i);
    }
    j.open('{').key("key").hex(e.key, e.key_len);
    j.key("count").num(e.count);
    j.key("first_ms").num(e.first_ms).key("last_ms").num(e.last_ms);
    j.key("master").hex(e.master, e.master_len);
    j.key("slave").hex(e.slave, e.slave_len).close('}');
  }
  j.close(']').close('}');
  return finish(req, j);
}

esp_err_t getMetrics(httpd_req_t* req) {
  begin(req);
  observe::JsonOut j(s_buf, sizeof s_buf, &sink, req);
  uint32_t telegrams, errors, perr[kPerrSlots], lib_dropped;
  {
    Lock l;
    telegrams = shared().telegrams;
    errors = shared().errors;
    lib_dropped = shared().lib_dropped;
    std::memcpy(perr, shared().perr, sizeof perr);
  }
  j.open('{').key("fw").open('{');
  j.key("telegrams").num(telegrams).key("errors").num(errors);
  j.key("queue_dropped").num(droppedEvents());
  j.key("lib_queue_dropped").num(lib_dropped);
  j.key("heap_min").num(esp_get_minimum_free_heap_size());
  j.key("errors_by_kind").open('{');
  for (size_t i = 1; i < sizeof kPerrNames / sizeof kPerrNames[0]; ++i)
    if (perr[i]) j.key(kPerrNames[i]).num(perr[i]);
  uint32_t other = 0;
  for (size_t i = sizeof kPerrNames / sizeof kPerrNames[0]; i < kPerrSlots; ++i)
    other += perr[i];
  if (other) j.key("other").num(other);
  j.close('}');
  // Derniers telegrammes en erreur, du plus recent au plus ancien.
  app::ErrRec recs[kErrRecs];
  uint32_t next;
  {
    Lock l;
    std::memcpy(recs, shared().last_errs, sizeof recs);
    next = shared().last_errs_next;
  }
  const uint64_t now_ms = nowMs();
  j.key("last_errors").open('[');
  for (uint32_t k = 0; k < kErrRecs && k < next; ++k) {
    const app::ErrRec& r = recs[(next - 1 - k) % kErrRecs];
    j.open('{').key("age_ms").num(now_ms - r.ms);
    j.key("kind").str(r.perr < sizeof kPerrNames / sizeof kPerrNames[0] ? kPerrNames[r.perr] : "other");
    j.key("master").hex(r.master, r.len).close('}');
  }
  j.close(']').close('}');
  j.key("bus");
  const ebus::Controller* c = controller();
  if (c != nullptr) {
    bool any = false;
    c->fetchMetrics([&](std::string_view s) {
      any = true;
      j.value(s.data(), s.size());
    });
    if (!any) j.null();
  } else {
    j.null();
  }
  j.close('}');
  return finish(req, j);
}

// ?from=N&max=M : lignes a partir du numero N (par defaut la plus ancienne
// encore presente), M au plus (50 par defaut, 100 au plus).
esp_err_t getLog(httpd_req_t* req) {
  begin(req);
  uint32_t from = logFirst();
  uint32_t max = 50;
  char q[48];
  if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
    char v[12];
    if (httpd_query_key_value(q, "from", v, sizeof v) == ESP_OK)
      from = static_cast<uint32_t>(strtoul(v, nullptr, 10));
    if (httpd_query_key_value(q, "max", v, sizeof v) == ESP_OK)
      max = static_cast<uint32_t>(strtoul(v, nullptr, 10));
  }
  if (max == 0 || max > 100) max = 100;
  const uint32_t first = logFirst();
  const uint32_t next = logNext();
  if (from < first) from = first;
  const uint64_t boot = bootEpochMs();
  observe::JsonOut j(s_buf, sizeof s_buf, &sink, req);
  j.open('{').key("first").num(first).key("total").num(next);
  j.key("level").str(logLevelName());
  j.key("entries").open('[');
  uint32_t i = from;
  for (uint32_t n = 0; i < next && n < max && j.ok(); ++i, ++n) {
    observe::LogEntry e;
    if (!logGet(i, e)) continue;  // ecrasee entre-temps
    const char lvl[2] = {e.level, 0};
    // ts : heure reelle (ms depuis 1970) ; up : seulement le temps depuis
    // le demarrage (ligne d'avant l'heure NTP d'un demarrage precedent).
    j.open('{').key("i").num(e.index);
    if (e.flags & observe::kEpoch) j.key("ts").num(e.ms);
    else if (!(e.flags & observe::kPrevBoot) && boot) j.key("ts").num(boot + e.ms);
    else j.key("up").num(e.ms);
    j.key("l").str(lvl).key("g").str(e.tag).key("m").str(e.msg);
    if (e.flags & observe::kPrevBoot) j.key("prev").boolean(true);
    j.close('}');
  }
  j.close(']').key("to").num(i).close('}');
  return finish(req, j);
}

// Ecritures sans jeton (journal) : exiger un corps JSON bloque les
// formulaires d'un site tiers (CSRF), qui ne peuvent pas poser ce type.
bool jsonRequest(httpd_req_t* req) {
  char ct[40];
  return httpd_req_get_hdr_value_str(req, "Content-Type", ct, sizeof ct) == ESP_OK &&
         std::strncmp(ct, "application/json", 16) == 0;
}

esp_err_t replyJson(httpd_req_t* req, const char* status, const char* body) {
  httpd_resp_set_status(req, status);
  begin(req);
  return httpd_resp_sendstr(req, body);
}

esp_err_t postLogClear(httpd_req_t* req) {
  if (!jsonRequest(req))
    return replyJson(req, "415 Unsupported Media Type", "{\"error\":\"content_type\"}");
  logClear();
  ESP_LOGI(TAG, "Journal effacé depuis l'interface web");
  return replyJson(req, "200 OK", "{\"ok\":true}");
}

esp_err_t getLogLevel(httpd_req_t* req) {
  char out[40];
  snprintf(out, sizeof out, "{\"level\":\"%s\"}", logLevelName());
  return replyJson(req, "200 OK", out);
}

// Corps {"level":"debug"} (none, error, warning, info, debug).
esp_err_t putLogLevel(httpd_req_t* req) {
  if (!jsonRequest(req))
    return replyJson(req, "415 Unsupported Media Type", "{\"error\":\"content_type\"}");
  char body[64] = {};
  if (req->content_len >= sizeof body)
    return replyJson(req, "413 Payload Too Large", "{\"error\":\"size\"}");
  int got = 0;
  while (got < static_cast<int>(req->content_len)) {
    const int r = httpd_req_recv(req, body + got, req->content_len - got);
    if (r <= 0) return replyJson(req, "400 Bad Request", "{\"error\":\"transfer\"}");
    got += r;
  }
  char lvl[12] = {};
  const char* k = std::strstr(body, "\"level\"");
  const char* q = k ? std::strchr(k + 7, '"') : nullptr;
  const char* e = q ? std::strchr(q + 1, '"') : nullptr;
  if (!e || e - q - 1 <= 0 || e - q - 1 >= static_cast<int>(sizeof lvl))
    return replyJson(req, "400 Bad Request", "{\"error\":\"level\"}");
  std::memcpy(lvl, q + 1, static_cast<size_t>(e - q - 1));
  if (!logSetLevel(lvl, true))
    return replyJson(req, "400 Bad Request", "{\"error\":\"level\"}");
  ESP_LOGW(TAG, "Niveau du journal réglé sur « %s » (enregistré)", lvl);
  return getLogLevel(req);
}

extern const uint8_t kIndexGzStart[] asm("_binary_index_html_gz_start");
extern const uint8_t kIndexGzEnd[] asm("_binary_index_html_gz_end");

esp_err_t getIndex(httpd_req_t* req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  return httpd_resp_send(req, reinterpret_cast<const char*>(kIndexGzStart),
                         kIndexGzEnd - kIndexGzStart);
}

esp_err_t getFavicon(httpd_req_t* req) {
  httpd_resp_set_status(req, "204 No Content");
  return httpd_resp_send(req, nullptr, 0);
}

}  // namespace

bool httpRegister(httpd_handle_t server, const httpd_uri_t& u) {
  if (s_route_count >= sizeof s_routes / sizeof s_routes[0]) return false;
  Route& r = s_routes[s_route_count++];
  r.fn = u.handler;
  httpd_uri_t w = u;
  w.handler = &dispatch;
  w.user_ctx = &r;
  return httpd_register_uri_handler(server, &w) == ESP_OK;
}

void httpStart() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  // jeebusd envoie ses lectures par lots de 10 en parallele. lwIP a 10
  // sockets : 3 pour le serveur, 1 pour l'envoi vers Jeedom, 6 sessions.
  // Pas d'eviction (elle coupait des requetes en cours) : chaque reponse
  // ferme sa connexion (dispatch) et les suivantes attendent dans la file.
  cfg.max_open_sockets = 6;
  cfg.backlog_conn = 12;
  cfg.lru_purge_enable = false;
  cfg.stack_size = 6144;
  cfg.max_uri_handlers = 32;
  cfg.uri_match_fn = httpd_uri_match_wildcard;  // /api/v1/ebus/<circuit>/<nom>/get
  cfg.recv_wait_timeout = 10;  // s : envoi d'une image par le reseau
  httpd_handle_t server = nullptr;
  if (httpd_start(&server, &cfg) != ESP_OK) {
    ESP_LOGE(TAG, "Serveur web non démarré : interface et API indisponibles");
    return;
  }
  const httpd_uri_t uris[] = {
      {.uri = "/api/v1/status", .method = HTTP_GET, .handler = &getStatus,
       .user_ctx = nullptr},
      {.uri = "/api/v1/seen", .method = HTTP_GET, .handler = &getSeen,
       .user_ctx = nullptr},
      {.uri = "/api/v1/metrics", .method = HTTP_GET, .handler = &getMetrics,
       .user_ctx = nullptr},
      {.uri = "/api/v1/log", .method = HTTP_GET, .handler = &getLog,
       .user_ctx = nullptr},
      {.uri = "/api/v1/log/clear", .method = HTTP_POST, .handler = &postLogClear,
       .user_ctx = nullptr},
      {.uri = "/api/v1/log/level", .method = HTTP_GET, .handler = &getLogLevel,
       .user_ctx = nullptr},
      {.uri = "/api/v1/log/level", .method = HTTP_PUT, .handler = &putLogLevel,
       .user_ctx = nullptr},
      {.uri = "/", .method = HTTP_GET, .handler = &getIndex,
       .user_ctx = nullptr},
      {.uri = "/favicon.ico", .method = HTTP_GET, .handler = &getFavicon,
       .user_ctx = nullptr},
  };
  for (const auto& u : uris) httpRegister(server, u);
  otaRegister(server);
  defsRegister(server);
  pushRegister(server);
  trafficRegister(server);
  accessRegister(server);
#if !CONFIG_EBUS_V5_LISTEN_ONLY
  txRegister(server);
#endif
  ESP_LOGI(TAG, "Interface web et API sur le port %d (mise à jour et redémarrage protégés par jeton)",
           cfg.server_port);
}

}  // namespace app
