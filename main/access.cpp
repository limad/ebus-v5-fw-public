// SPDX-License-Identifier: GPL-3.0-or-later
// Acces au v5 et filtre RX.
//
// - Liste d'adresses IPv4 autorisees (observe::IpAllow) pour toute l'API et
//   l'IHM, gardee en NVS. Vide : tout est autorise (comportement d'avant).
//   PUT refuse une liste qui exclurait le client qui l'envoie ; en cas
//   d'erreur malgre tout, `access clear` sur la console USB la vide.
// - Filtre de glitch de la broche RX (C3 : impulsions de moins de 2 cycles
//   d'horloge), commutable a chaud pour une mesure avant/apres en ecoute.
#include <atomic>
#include <cstring>

#include "driver/gpio_filter.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "observe/ipallow.hpp"
#include "observe/json_out.hpp"
#include "shared.hpp"

namespace app {
bool httpAuthorized(httpd_req_t* req);                          // ota.cpp
bool httpRegister(httpd_handle_t server, const httpd_uri_t& u);  // http_api.cpp

namespace {

constexpr const char* TAG = "acces";
constexpr const char* kNs = "access";
constexpr size_t kTextMax = 80;

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
observe::IpAllow s_allow;  // sous s_mux
std::atomic<uint32_t> s_refused{0};
std::atomic<uint32_t> s_last_refused{0};

gpio_glitch_filter_handle_t s_filter = nullptr;
bool s_filter_wanted = false;
bool s_filter_on = false;

observe::IpAllow snapshot() {
  taskENTER_CRITICAL(&s_mux);
  observe::IpAllow a = s_allow;
  taskEXIT_CRITICAL(&s_mux);
  return a;
}

void install(const observe::IpAllow& a) {
  taskENTER_CRITICAL(&s_mux);
  s_allow = a;
  taskEXIT_CRITICAL(&s_mux);
}

// Adresse IPv4 du client (IPv4 ou IPv4 dans IPv6) ; faux si inconnue.
bool peerIpv4(httpd_req_t* req, uint32_t& ip) {
  sockaddr_storage ss = {};
  socklen_t len = sizeof ss;
  if (getpeername(httpd_req_to_sockfd(req), reinterpret_cast<sockaddr*>(&ss), &len) != 0)
    return false;
  if (ss.ss_family == AF_INET) {
    ip = ntohl(reinterpret_cast<sockaddr_in*>(&ss)->sin_addr.s_addr);
    return true;
  }
#if CONFIG_LWIP_IPV6
  if (ss.ss_family == AF_INET6) {
    const auto* b = reinterpret_cast<const uint8_t*>(&reinterpret_cast<sockaddr_in6*>(&ss)->sin6_addr);
    for (int i = 0; i < 10; ++i)
      if (b[i] != 0) return false;
    if (b[10] != 0xff || b[11] != 0xff) return false;
    ip = uint32_t{b[12]} << 24 | uint32_t{b[13]} << 16 | uint32_t{b[14]} << 8 | b[15];
    return true;
  }
#endif
  return false;
}

void ipText(uint32_t ip, char* out, size_t cap) {
  snprintf(out, cap, "%u.%u.%u.%u", static_cast<unsigned>(ip >> 24),
           static_cast<unsigned>(ip >> 16 & 255), static_cast<unsigned>(ip >> 8 & 255),
           static_cast<unsigned>(ip & 255));
}

bool saveAllow(const observe::IpAllow& a) {
  char text[kTextMax];
  a.format(text, sizeof text);
  nvs_handle_t h;
  if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t err = nvs_set_str(h, "allow", text);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err == ESP_OK;
}

bool saveFilter(bool on) {
  nvs_handle_t h;
  if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t err = nvs_set_u8(h, "rxglitch", on ? 1 : 0);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err == ESP_OK;
}

void applyFilter(bool on) {
  s_filter_wanted = on;
  if (s_filter == nullptr) {
    s_filter_on = false;
    return;
  }
  const esp_err_t err = on ? gpio_glitch_filter_enable(s_filter) : gpio_glitch_filter_disable(s_filter);
  if (err == ESP_OK) s_filter_on = on;
  ESP_LOGW(TAG, "Filtre de glitch RX %s%s", on ? "activé" : "désactivé",
           err == ESP_OK ? "" : " : échec");
}

esp_err_t reply(httpd_req_t* req, const char* status, const char* json) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_sendstr(req, json);
}

bool sinkHttp(void* ctx, const char* d, size_t n) {
  return httpd_resp_send_chunk(static_cast<httpd_req_t*>(ctx), d, n) == ESP_OK;
}

bool jsonRequest(httpd_req_t* req) {
  char ct[40];
  return httpd_req_get_hdr_value_str(req, "Content-Type", ct, sizeof ct) == ESP_OK &&
         std::strncmp(ct, "application/json", 16) == 0;
}

esp_err_t getAccess(httpd_req_t* req) {
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char buf[256];
  observe::JsonOut j(buf, sizeof buf, &sinkHttp, req);
  char text[kTextMax], you[16] = "", last[16] = "";
  snapshot().format(text, sizeof text);
  uint32_t ip;
  if (peerIpv4(req, ip)) ipText(ip, you, sizeof you);
  const uint32_t lr = s_last_refused.load();
  if (lr) ipText(lr, last, sizeof last);
  j.open('{').key("allow").str(text).key("you").str(you);
  j.key("refused").num(s_refused.load()).key("last_refused").str(last);
  j.key("rx_glitch_filter").open('{').key("wanted").boolean(s_filter_wanted);
  j.key("active").boolean(s_filter_on).key("available").boolean(s_filter != nullptr).close('}');
  j.close('}');
  j.flush();
  if (!j.ok()) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

esp_err_t putAccess(httpd_req_t* req) {
  if (!httpAuthorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  if (!jsonRequest(req))
    return reply(req, "415 Unsupported Media Type", "{\"error\":\"content_type\"}");
  char body[256] = {};
  if (req->content_len >= sizeof body) return reply(req, "413 Payload Too Large", "{\"error\":\"size\"}");
  int got = 0;
  while (got < static_cast<int>(req->content_len)) {
    const int r = httpd_req_recv(req, body + got, req->content_len - got);
    if (r <= 0) return reply(req, "400 Bad Request", "{\"error\":\"transfer\"}");
    got += r;
  }
  char v[kTextMax + 8];
  bool str;
  bool any = false;
  if (jsonGetField(body, "allow", v, sizeof v, str)) {
    observe::IpAllow a;
    if (!str || !a.parse(v)) return reply(req, "400 Bad Request", "{\"error\":\"allow\"}");
    uint32_t ip;
    if (!a.empty() && (!peerIpv4(req, ip) || !a.allows(ip)))
      return reply(req, "409 Conflict", "{\"error\":\"lockout\",\"detail\":\"la liste exclut ce client\"}");
    if (!saveAllow(a)) return reply(req, "500 Internal Server Error", "{\"error\":\"nvs\"}");
    install(a);
    char text[kTextMax];
    a.format(text, sizeof text);
    ESP_LOGW(TAG, "Adresses autorisées : %s", text[0] ? text : "toutes");
    any = true;
  }
  if (jsonGetField(body, "rx_glitch_filter", v, sizeof v, str)) {
    const bool on = std::strcmp(v, "true") == 0;
    if (str || (!on && std::strcmp(v, "false") != 0))
      return reply(req, "400 Bad Request", "{\"error\":\"rx_glitch_filter\"}");
    if (!saveFilter(on)) return reply(req, "500 Internal Server Error", "{\"error\":\"nvs\"}");
    applyFilter(on);
    any = true;
  }
  if (!any) return reply(req, "400 Bad Request", "{\"error\":\"empty\"}");
  return getAccess(req);
}

}  // namespace

bool accessAllowed(httpd_req_t* req) {
  const observe::IpAllow a = snapshot();
  if (a.empty()) return true;
  uint32_t ip = 0;
  if (peerIpv4(req, ip) && a.allows(ip)) return true;
  s_refused.fetch_add(1);
  s_last_refused.store(ip);
  return false;
}

void accessInit() {
  nvs_handle_t h;
  uint8_t glitch = 0;
  if (nvs_open(kNs, NVS_READONLY, &h) == ESP_OK) {
    char text[kTextMax] = "";
    size_t n = sizeof text;
    observe::IpAllow a;
    if (nvs_get_str(h, "allow", text, &n) == ESP_OK && a.parse(text)) install(a);
    nvs_get_u8(h, "rxglitch", &glitch);
    nvs_close(h);
  }
  // Le filtre s'ajoute a la broche deja configuree par la bibliotheque.
  bool bus_started;
  {
    Lock l;
    bus_started = shared().bus_started;
  }
  if (bus_started) {
    gpio_pin_glitch_filter_config_t cfg = {};
    cfg.clk_src = GLITCH_FILTER_CLK_SRC_DEFAULT;
    cfg.gpio_num = static_cast<gpio_num_t>(CONFIG_EBUS_V5_RX_GPIO);
    if (gpio_new_pin_glitch_filter(&cfg, &s_filter) != ESP_OK) {
      s_filter = nullptr;
      ESP_LOGW(TAG, "Filtre de glitch RX indisponible");
    }
  }
  if (glitch) applyFilter(true);
  const observe::IpAllow a = snapshot();
  if (!a.empty()) {
    char text[kTextMax];
    a.format(text, sizeof text);
    ESP_LOGI(TAG, "Accès limité à : %s", text);
  }
}

void accessStatus(observe::JsonOut& j) {
  j.open('{').key("wanted").boolean(s_filter_wanted).key("active").boolean(s_filter_on).close('}');
}

void accessClear() {
  observe::IpAllow none;
  install(none);
  if (!saveAllow(none)) ESP_LOGE(TAG, "Liste d'adresses non effacée en NVS");
  ESP_LOGW(TAG, "Liste d'adresses autorisées effacée : accès ouvert à tout le réseau");
}

void accessRegister(httpd_handle_t server) {
  const httpd_uri_t uris[] = {
      {.uri = "/api/v1/access", .method = HTTP_GET, .handler = &getAccess, .user_ctx = nullptr},
      {.uri = "/api/v1/access", .method = HTTP_PUT, .handler = &putAccess, .user_ctx = nullptr},
  };
  for (const auto& u : uris)
    if (!httpRegister(server, u)) ESP_LOGE(TAG, "Route %s non enregistrée", u.uri);
}

}  // namespace app
