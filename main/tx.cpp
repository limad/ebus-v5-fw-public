// SPDX-License-Identifier: GPL-3.0-or-later
// E5 : emission sous garde, lectures seulement (variante normale).
//
// - Au demarrage, TX n'est pas route (correctif 0005) : la broche IO10 garde
//   son etat de reset, comme en ecoute seule. Rien ne part sur le bus.
// - La polarite de TX est un reglage (NVS « tx/inv »), inversee par defaut
//   comme sur la passerelle C6 du meme firmware ; la sonde la verifie.
// - Activation (PUT /api/v1/tx {"enable":true}) : juste apres un SYN, TX est
//   route avec cette polarite, puis la ligne est surveillee 6 ms ; si elle
//   reste dominante plus de 4,5 ms (plus long qu'un octet 0x00), TX est
//   relache aussitot et l'etat passe en DEFAUT, garde en NVS.
// - Pendant que TX est route, une minuterie de 1 ms relache TX et passe en
//   DEFAUT si la ligne reste dominante plus de 15 ms.
// - POST /api/v1/bus/send n'accepte que les lectures de
//   observe::checkReadRequest, vers la chaudiere, une a la fois.
// - Jamais d'activation automatique : chaque demarrage repart TX relache.
#include "sdkconfig.h"

#if !CONFIG_EBUS_V5_LISTEN_ONLY
#include <atomic>
#include <cstdio>
#include <cstring>

#include "driver/gpio.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "sdkconfig.h"

#include <ebus/controller.hpp>
#include <ebus/priority.hpp>

#include "observe/json_out.hpp"
#include "observe/txguard.hpp"
#include "shared.hpp"

namespace app {
bool httpAuthorized(httpd_req_t* req);                          // ota.cpp
bool httpRegister(httpd_handle_t server, const httpd_uri_t& u);  // http_api.cpp

namespace {

constexpr const char* TAG = "emission";
constexpr const char* kNs = "tx";
constexpr uint32_t kProbeUs = 6000;
constexpr uint32_t kSendGapUs = 200000;  // 5 lectures/s au plus
constexpr TickType_t kSendWait = pdMS_TO_TICKS(3000);

enum class St : uint8_t { off, on, fault };

std::atomic<St> s_state{St::off};
ebus::Controller* s_ctl = nullptr;
bool s_rx_inv = false;
int8_t s_invert = 1;  // 0 normale, 1 inversee ; par defaut inversee, comme le
                      // firmware officiel (TX=..(inv) RX=..(inv) sur la .81)
gpio_io_config_t s_boot_io = {};
bool s_boot_io_ok = false;
char s_fault[64] = "";
esp_timer_handle_t s_watch = nullptr;
observe::LowWatch s_low{15000};
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

// Compteurs (diagnostic)
std::atomic<uint32_t> s_probes{0}, s_sent{0}, s_ok{0}, s_failed{0}, s_refused{0};

// Une lecture en cours au plus.
SemaphoreHandle_t s_send_mtx = nullptr;
SemaphoreHandle_t s_done = nullptr;
std::atomic<uint32_t> s_pending{0};
struct Result {
  bool error = false;
  uint8_t perr = 0;
  uint8_t attempts = 0;
  uint8_t mlen = 0, slen = 0;
  uint8_t master[24] = {};
  uint8_t slave[24] = {};
} s_res;
uint64_t s_last_send_us = 0;

bool dominant() {
  const int lvl = gpio_get_level(static_cast<gpio_num_t>(CONFIG_EBUS_V5_RX_GPIO));
  return s_rx_inv ? lvl == 1 : lvl == 0;
}

bool saveU8(const char* key, uint8_t v) {
  nvs_handle_t h;
  if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t err = nvs_set_u8(h, key, v);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err == ESP_OK;
}

bool saveFault(const char* text) {
  nvs_handle_t h;
  if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t err = text[0] ? nvs_set_str(h, "fault", text) : nvs_erase_key(h, "fault");
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err == ESP_OK;
}

// Relache TX : plus aucun octet, signal UART detache, broche rendue a son
// etat de demarrage (tirages compris).
void release(const char* why, bool fault) {
  if (s_watch) esp_timer_stop(s_watch);
  if (s_ctl) s_ctl->routeTx(false, false);
  const auto pin = static_cast<gpio_num_t>(CONFIG_EBUS_V5_TX_GPIO);
  if (s_boot_io_ok) {
    if (s_boot_io.pu) gpio_pullup_en(pin); else gpio_pullup_dis(pin);
    if (s_boot_io.pd) gpio_pulldown_en(pin); else gpio_pulldown_dis(pin);
  }
  if (fault) {
    taskENTER_CRITICAL(&s_mux);
    std::snprintf(s_fault, sizeof s_fault, "%s", why);
    taskEXIT_CRITICAL(&s_mux);
    s_state.store(St::fault);
    saveFault(why);
    ESP_LOGE(TAG, "Émission coupée et verrouillée en défaut : %s", why);
  } else {
    s_state.store(St::off);
    ESP_LOGW(TAG, "Émission coupée : %s", why);
  }
}

void onWatch(void*) {
  if (s_state.load() != St::on) return;
  if (s_low.feed(dominant(), static_cast<uint64_t>(esp_timer_get_time())))
    release("ligne du bus tenue basse plus de 15 ms pendant l'émission", true);
}

const char* stateName(St s) {
  switch (s) {
    case St::off: return "off";
    case St::on: return "on";
    case St::fault: return "fault";
  }
  return "?";
}

void hex(const uint8_t* b, size_t n, char* out, size_t cap) {
  size_t o = 0;
  for (size_t i = 0; i < n && o + 3 <= cap; ++i) o += std::snprintf(out + o, cap - o, "%02x", b[i]);
  if (o < cap) out[o] = 0;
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

bool readBody(httpd_req_t* req, char* body, size_t cap) {
  if (req->content_len >= cap) return false;
  int got = 0;
  while (got < static_cast<int>(req->content_len)) {
    const int r = httpd_req_recv(req, body + got, req->content_len - got);
    if (r <= 0) return false;
    got += r;
  }
  body[got] = 0;
  return true;
}

void writeStatus(observe::JsonOut& j) {
  char fault[sizeof s_fault];
  taskENTER_CRITICAL(&s_mux);
  std::memcpy(fault, s_fault, sizeof fault);
  taskEXIT_CRITICAL(&s_mux);
  j.open('{').key("available").boolean(s_ctl != nullptr);
  j.key("state").str(stateName(s_state.load()));
  j.key("invert");
  if (s_invert < 0) j.null(); else j.boolean(s_invert == 1);
  j.key("fault").str(fault);
  j.key("probes").num(s_probes.load()).key("sent").num(s_sent.load());
  j.key("ok").num(s_ok.load()).key("failed").num(s_failed.load());
  j.key("refused").num(s_refused.load()).close('}');
}

esp_err_t getTx(httpd_req_t* req) {
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char buf[256];
  observe::JsonOut j(buf, sizeof buf, &sinkHttp, req);
  writeStatus(j);
  j.flush();
  if (!j.ok()) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

// Active TX avec la sonde ; renvoie nullptr si TX est route, sinon l'erreur
// JSON (statut dans *status).
const char* enable(const char** status) {
  *status = "409 Conflict";
  if (!s_ctl) { *status = "503 Service Unavailable"; return "{\"error\":\"bus\"}"; }
  if (s_state.load() == St::fault) return "{\"error\":\"fault\"}";
  if (s_state.load() == St::on) return nullptr;
  if (s_invert < 0) return "{\"error\":\"polarity_unknown\"}";
  if (!synRecent(nowMs())) return "{\"error\":\"no_signal\"}";
  // Juste apres un SYN : le moment ou le bus est le plus probablement libre.
  const uint64_t syn0 = lastSynMs();
  const int64_t end = esp_timer_get_time() + 300000;
  while (lastSynMs() == syn0 && esp_timer_get_time() < end) esp_rom_delay_us(100);
  if (lastSynMs() == syn0) return "{\"error\":\"no_syn\"}";
  if (dominant()) return "{\"error\":\"busy\"}";
  ++s_probes;
  if (!s_ctl->routeTx(true, s_invert == 1)) {
    release("routage de TX refusé", false);
    *status = "500 Internal Server Error";
    return "{\"error\":\"route\"}";
  }
  observe::LowWatch probe(observe::kProbeHeldLowUs);
  const int64_t t0 = esp_timer_get_time();
  for (int64_t t = t0; t - t0 < kProbeUs; t = esp_timer_get_time()) {
    if (probe.feed(dominant(), static_cast<uint64_t>(t))) {
      release("sonde : ligne tenue basse dès l'activation de TX (polarité fausse ?)", true);
      return "{\"error\":\"held_low\"}";
    }
    esp_rom_delay_us(25);
  }
  s_low.reset();
  s_state.store(St::on);
  esp_timer_start_periodic(s_watch, 1000);
  ESP_LOGW(TAG, "Émission activée (TX %s) : sonde réussie, surveillance de la ligne en marche",
           s_invert == 1 ? "inversé" : "normal");
  return nullptr;
}

esp_err_t putTx(httpd_req_t* req) {
  if (!httpAuthorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  if (!jsonRequest(req))
    return reply(req, "415 Unsupported Media Type", "{\"error\":\"content_type\"}");
  char body[128];
  if (!readBody(req, body, sizeof body)) return reply(req, "400 Bad Request", "{\"error\":\"body\"}");
  char v[16];
  bool str;
  bool any = false;
  auto flag = [&](const char* key, bool& out) -> int {  // 1 lu, 0 absent, -1 invalide
    if (!jsonGetField(body, key, v, sizeof v, str)) return 0;
    if (str) return -1;
    if (std::strcmp(v, "true") == 0) { out = true; return 1; }
    if (std::strcmp(v, "false") == 0) { out = false; return 1; }
    return -1;
  };
  bool b;
  int r = flag("invert", b);
  if (r < 0) return reply(req, "400 Bad Request", "{\"error\":\"invert\"}");
  if (r > 0) {
    if (s_state.load() == St::on) return reply(req, "409 Conflict", "{\"error\":\"tx_on\"}");
    if (!saveU8("inv", b ? 1 : 0)) return reply(req, "500 Internal Server Error", "{\"error\":\"nvs\"}");
    s_invert = b ? 1 : 0;
    ESP_LOGW(TAG, "Polarité de TX réglée : %s", b ? "inversée" : "normale");
    any = true;
  }
  r = flag("clear_fault", b);
  if (r < 0) return reply(req, "400 Bad Request", "{\"error\":\"clear_fault\"}");
  if (r > 0 && b) {
    if (s_state.load() == St::fault) {
      taskENTER_CRITICAL(&s_mux);
      s_fault[0] = 0;
      taskEXIT_CRITICAL(&s_mux);
      saveFault("");
      s_state.store(St::off);
      ESP_LOGW(TAG, "Défaut d'émission levé");
    }
    any = true;
  }
  r = flag("enable", b);
  if (r < 0) return reply(req, "400 Bad Request", "{\"error\":\"enable\"}");
  if (r > 0) {
    if (b) {
      const char* status;
      if (const char* err = enable(&status)) return reply(req, status, err);
    } else if (s_state.load() == St::on) {
      release("arrêt demandé", false);
    }
    any = true;
  }
  if (!any) return reply(req, "400 Bad Request", "{\"error\":\"empty\"}");
  return getTx(req);
}

esp_err_t postSend(httpd_req_t* req) {
  if (!httpAuthorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  if (!jsonRequest(req))
    return reply(req, "415 Unsupported Media Type", "{\"error\":\"content_type\"}");
  if (s_state.load() != St::on) return reply(req, "409 Conflict", "{\"error\":\"tx_off\"}");
  char body[160];
  if (!readBody(req, body, sizeof body)) return reply(req, "400 Bad Request", "{\"error\":\"body\"}");
  char text[100];
  bool str;
  if (!jsonGetField(body, "hex", text, sizeof text, str) || !str)
    return reply(req, "400 Bad Request", "{\"error\":\"hex\"}");
  uint8_t m[4 + observe::kTxMaxData];
  size_t n = 0;
  observe::TxCheck c = observe::parseHexBytes(text, m, sizeof m, n)
                           ? observe::checkReadRequest(m, n)
                           : observe::TxCheck::bad_hex;
  if (c != observe::TxCheck::ok) {
    ++s_refused;
    char out[64];
    std::snprintf(out, sizeof out, "{\"error\":\"refused\",\"reason\":\"%s\"}", observe::txCheckText(c));
    return reply(req, "403 Forbidden", out);
  }
  if (xSemaphoreTake(s_send_mtx, 0) != pdTRUE)
    return reply(req, "429 Too Many Requests", "{\"error\":\"busy\"}");
  const uint64_t now_us = static_cast<uint64_t>(esp_timer_get_time());
  if (s_last_send_us && now_us - s_last_send_us < kSendGapUs) {
    xSemaphoreGive(s_send_mtx);
    return reply(req, "429 Too Many Requests", "{\"error\":\"rate\"}");
  }
  s_last_send_us = now_us;
  xSemaphoreTake(s_done, 0);
  const uint32_t id = s_ctl->enqueue(ebus::priority::send, ebus::ByteView(m, n));
  if (id == 0) {
    xSemaphoreGive(s_send_mtx);
    return reply(req, "503 Service Unavailable", "{\"error\":\"queue\"}");
  }
  s_pending.store(id);
  ++s_sent;
  if (xSemaphoreTake(s_done, kSendWait) != pdTRUE) {
    s_pending.store(0);
    s_ctl->cancel(id);
    ++s_failed;
    xSemaphoreGive(s_send_mtx);
    return reply(req, "504 Gateway Timeout", "{\"error\":\"timeout\"}");
  }
  const Result res = s_res;
  xSemaphoreGive(s_send_mtx);
  if (res.error) ++s_failed; else ++s_ok;
  char mh[2 * sizeof res.master + 1], sh[2 * sizeof res.slave + 1];
  hex(res.master, res.mlen, mh, sizeof mh);
  hex(res.slave, res.slen, sh, sizeof sh);
  char out[256];
  std::snprintf(out, sizeof out,
                "{\"ok\":%s,\"attempts\":%u,\"error\":%u,\"master\":\"%s\",\"slave\":\"%s\"}",
                res.error ? "false" : "true", static_cast<unsigned>(res.attempts),
                static_cast<unsigned>(res.perr), mh, sh);
  return reply(req, res.error ? "502 Bad Gateway" : "200 OK", out);
}

}  // namespace

// Tout premier appel d'app_main : etat de reset de la broche TX, restaure a
// chaque relachement.
void txCapturePin() {
  s_boot_io_ok = gpio_get_io_config(static_cast<gpio_num_t>(CONFIG_EBUS_V5_TX_GPIO), &s_boot_io) == ESP_OK;
}

void txInit(ebus::Controller* ctl, bool rx_inverted) {
  s_ctl = ctl;
  s_rx_inv = rx_inverted;
  static StaticSemaphore_t mtx_buf, done_buf;
  s_send_mtx = xSemaphoreCreateMutexStatic(&mtx_buf);
  s_done = xSemaphoreCreateBinaryStatic(&done_buf);
  nvs_handle_t h;
  if (nvs_open(kNs, NVS_READONLY, &h) == ESP_OK) {
    uint8_t inv = 0xff;
    if (nvs_get_u8(h, "inv", &inv) == ESP_OK && inv <= 1) s_invert = static_cast<int8_t>(inv);
    size_t len = sizeof s_fault;
    if (nvs_get_str(h, "fault", s_fault, &len) == ESP_OK && s_fault[0]) s_state.store(St::fault);
    nvs_close(h);
  }
  const esp_timer_create_args_t a = {.callback = &onWatch, .arg = nullptr,
                                     .dispatch_method = ESP_TIMER_TASK,
                                     .name = "tx_watch", .skip_unhandled_events = true};
  if (esp_timer_create(&a, &s_watch) != ESP_OK) s_ctl = nullptr;  // pas de garde : pas d'emission
  if (!s_ctl) {
    ESP_LOGE(TAG, "Émission indisponible (bus non démarré ou surveillance impossible)");
  } else if (s_state.load() == St::fault) {
    ESP_LOGE(TAG, "Émission verrouillée en défaut depuis un démarrage précédent : %s", s_fault);
  } else {
    ESP_LOGI(TAG, "Émission relâchée (TX non routé) ; polarité %s ; activation par l'API seulement",
             s_invert < 0 ? "inconnue" : s_invert == 1 ? "inversée" : "normale");
  }
}

// Tache bus (3 Ko de pile) : copie et signal, rien d'autre.
void txOnProtocol(const ebus::ProtocolInfo& info) {
  const uint32_t id = s_pending.load(std::memory_order_acquire);
  if (id == 0 || info.session_id != id) return;
  s_res.error = info.is_error;
  s_res.perr = static_cast<uint8_t>(info.protocol_error);
  s_res.attempts = info.attempts;
  s_res.mlen = static_cast<uint8_t>(info.master_view.size() < sizeof s_res.master
                                        ? info.master_view.size() : sizeof s_res.master);
  std::memcpy(s_res.master, info.master_view.data(), s_res.mlen);
  s_res.slen = static_cast<uint8_t>(info.slave_view.size() < sizeof s_res.slave
                                        ? info.slave_view.size() : sizeof s_res.slave);
  std::memcpy(s_res.slave, info.slave_view.data(), s_res.slen);
  s_pending.store(0, std::memory_order_release);
  xSemaphoreGive(s_done);
}

void txStatus(observe::JsonOut& j) { writeStatus(j); }

void txOff(const char* why) {
  if (s_state.load() == St::on) release(why, false);
}

bool txClearFault() {
  if (s_state.load() != St::fault) return false;
  taskENTER_CRITICAL(&s_mux);
  s_fault[0] = 0;
  taskEXIT_CRITICAL(&s_mux);
  saveFault("");
  s_state.store(St::off);
  return true;
}

void txRegister(httpd_handle_t server) {
  const httpd_uri_t uris[] = {
      {.uri = "/api/v1/tx", .method = HTTP_GET, .handler = &getTx, .user_ctx = nullptr},
      {.uri = "/api/v1/tx", .method = HTTP_PUT, .handler = &putTx, .user_ctx = nullptr},
      {.uri = "/api/v1/bus/send", .method = HTTP_POST, .handler = &postSend, .user_ctx = nullptr},
  };
  for (const auto& u : uris)
    if (!httpRegister(server, u)) ESP_LOGE(TAG, "Route %s non enregistrée", u.uri);
}

}  // namespace app

#endif  // !CONFIG_EBUS_V5_LISTEN_ONLY
