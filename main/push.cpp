// SPDX-License-Identifier: GPL-3.0-or-later
// Envoi vers Jeedom (ou toute URL HTTP) : une tache de basse priorite
// (sous le bus et la bibliotheque) joue le role de « cron » :
//   - toutes les `gap` s : messages du cache MODIFIES depuis le dernier envoi
//     reussi et acceptes par le filtre ;
//   - toutes les `full` s : tous les messages filtres (resynchronisation,
//     et signe de vie meme si rien ne change).
// Un envoi = un POST JSON (plusieurs si le lot depasse le tampon) :
//   {"v5":1,"host","ver","up","ts","full","bus":{"tel","err"},
//    "messages":[{"c":circuit,"n":nom,"age":s,"qq":"10","f":[[champ,valeur],...]}]}
// Echec : on garde le point de reprise (les valeurs les plus recentes partent
// au prochain essai) et on espace les essais (10 s, 20 s... 5 min).
// Configuration en NVS (« push ») ; l'URL contient la cle API de Jeedom :
// elle n'est jamais renvoyee par l'API.
//   GET  /api/v1/push        configuration (URL masquee) et compteurs
//   PUT  /api/v1/push        {"url","enabled","gap","full","filter"} (jeton)
//   POST /api/v1/push/now    envoi complet immediat (jeton)
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include "observe/json_out.hpp"
#include "shared.hpp"

namespace app {
bool httpAuthorized(httpd_req_t* req);  // ota.cpp
bool httpRegister(httpd_handle_t server, const httpd_uri_t& u);  // http_api.cpp

namespace {

constexpr const char* TAG = "push";
constexpr size_t kBatch = 4096;     // corps d'un POST
constexpr size_t kMsgMax = 2048;    // un message encode
constexpr uint32_t kBackoffMin = 10, kBackoffMax = 300;

struct Config {
  bool enabled = false;
  char url[192] = "";
  uint16_t gap_s = 5;
  uint16_t full_s = 300;
  char filter[128] = "Status*";
};

struct Stats {
  uint32_t posts = 0, messages = 0, failures = 0, consecutive = 0;
  int last_http = 0;
  uint64_t last_ok_ms = 0, last_try_ms = 0;
  uint32_t last_ms = 0;        // duree du dernier POST
  uint32_t last_bytes = 0;
  uint32_t build_us = 0;       // decodage + JSON du dernier lot
  uint32_t build_msgs = 0;
  uint32_t max_build_us = 0;
  uint32_t too_big = 0;        // messages trop longs pour un envoi (ignores)
  char last_err[48] = "";
};

SemaphoreHandle_t s_mtx = nullptr;
StaticSemaphore_t s_mtx_buf;
Config s_cfg;
Stats s_st;
std::atomic<bool> s_force{false};
TaskHandle_t s_task = nullptr;
char s_run_filter[128];  // copie du filtre pour la tache (accept)
char s_body[kBatch];
char s_msg[kMsgMax];
char s_jbuf[256];

struct CfgLock {
  CfgLock() { xSemaphoreTake(s_mtx, portMAX_DELAY); }
  ~CfgLock() { xSemaphoreGive(s_mtx); }
};

// Motif avec « * », insensible a la casse ; iteratif, cout borne
// (longueur du motif x longueur du nom).
char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool glob(const char* p, const char* s) {
  const char* star = nullptr;
  const char* retry = nullptr;
  while (*s) {
    if (*p == '*') {
      star = ++p;
      retry = s;
    } else if (*p && lower(*p) == lower(*s)) {
      ++p, ++s;
    } else if (star) {
      p = star;
      s = ++retry;
    } else {
      return false;
    }
  }
  while (*p == '*') ++p;
  return *p == 0;
}

// Filtre : motifs separes par des virgules, sur « nom » ou « circuit.nom » ;
// vide ou « * » : tout.
bool accept(const char* circuit, const char* name) {
  const char* f = s_run_filter;
  if (!*f) return true;
  char full[112];
  snprintf(full, sizeof full, "%s.%s", circuit, name);
  while (*f) {
    char pat[64];
    size_t n = 0;
    while (*f == ' ') ++f;
    while (*f && *f != ',' && n < sizeof pat - 1) pat[n++] = *f++;
    while (n && pat[n - 1] == ' ') --n;
    pat[n] = 0;
    if (*f == ',') ++f;
    if (n && (glob(pat, name) || glob(pat, full))) return true;
  }
  return false;
}

void load() {
  nvs_handle_t h;
  if (nvs_open("push", NVS_READONLY, &h) != ESP_OK) return;
  uint8_t en = 0;
  nvs_get_u8(h, "en", &en);
  s_cfg.enabled = en != 0;
  size_t len = sizeof s_cfg.url;
  nvs_get_str(h, "url", s_cfg.url, &len);
  len = sizeof s_cfg.filter;
  nvs_get_str(h, "filter", s_cfg.filter, &len);
  nvs_get_u16(h, "gap", &s_cfg.gap_s);
  nvs_get_u16(h, "full", &s_cfg.full_s);
  nvs_close(h);
}

bool save(const Config& c) {
  nvs_handle_t h;
  if (nvs_open("push", NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t e = nvs_set_u8(h, "en", c.enabled ? 1 : 0);
  if (e == ESP_OK) e = nvs_set_str(h, "url", c.url);
  if (e == ESP_OK) e = nvs_set_str(h, "filter", c.filter);
  if (e == ESP_OK) e = nvs_set_u16(h, "gap", c.gap_s);
  if (e == ESP_OK) e = nvs_set_u16(h, "full", c.full_s);
  if (e == ESP_OK) e = nvs_commit(h);
  nvs_close(h);
  return e == ESP_OK;
}

// URL sans sa requete (la cle API n'apparait jamais).
void maskedUrl(const char* url, char* out, size_t cap) {
  snprintf(out, cap, "%s", url);
  char* q = std::strchr(out, '?');
  if (q) snprintf(q, cap - static_cast<size_t>(q - out), "?…");
}

struct Mem {
  char* buf;
  size_t cap, len;
};
bool sinkMem(void* ctx, const char* d, size_t n) {
  auto* m = static_cast<Mem*>(ctx);
  if (m->len + n > m->cap) return false;
  std::memcpy(m->buf + m->len, d, n);
  m->len += n;
  return true;
}

int post(const char* url, const char* body, size_t len, char* err, size_t errcap) {
  esp_http_client_config_t c = {};
  c.url = url;
  c.method = HTTP_METHOD_POST;
  c.timeout_ms = 10000;  // Jeedom peut mettre plusieurs secondes sur un gros lot
  c.buffer_size = 512;
  c.buffer_size_tx = 512;
  c.disable_auto_redirect = true;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (!h) {
    snprintf(err, errcap, "client");
    return -1;
  }
  esp_http_client_set_header(h, "Content-Type", "application/json");
  esp_http_client_set_post_field(h, body, static_cast<int>(len));
  const esp_err_t e = esp_http_client_perform(h);
  int code = -1;
  if (e == ESP_OK) code = esp_http_client_get_status_code(h);
  else snprintf(err, errcap, "%s", esp_err_to_name(e));
  esp_http_client_cleanup(h);
  return code;
}

// Un cycle d'envoi : changements depuis since (ou tout si full).
// Retourne false si un POST a echoue.
bool sendCycle(const Config& cfg, bool full, uint32_t& since) {
  const uint64_t now = nowMs();
  const uint32_t seq_now = defsSeq();
  uint32_t telegrams, errors;
  {
    app::Lock l;
    telegrams = shared().telegrams;
    errors = shared().errors;
  }
  const esp_app_desc_t* app = esp_app_get_description();
  size_t cursor = 0;
  uint32_t seq_max = since;
  bool more = true, sent_any = false;
  while (more) {
    Mem body{s_body, sizeof s_body, 0};
    observe::JsonOut j(s_jbuf, sizeof s_jbuf, &sinkMem, &body);
    j.open('{').key("v5").num(uint64_t{1}).key("host").str("ebus-v5").key("ver").str(app->version);
    j.key("up").num(now / 1000);
    j.key("ts").num(bootEpochMs() ? (bootEpochMs() + now) / 1000 : 0);
    j.key("full").boolean(full);
    j.key("bus").open('{').key("tel").num(telegrams).key("err").num(errors).close('}');
    j.key("messages").open('[');
    j.flush();
    const size_t header_len = body.len;
    uint32_t count = 0;
    const int64_t t0 = esp_timer_get_time();
    more = false;
    for (;;) {
      Mem one{s_msg, sizeof s_msg, 0};
      observe::JsonOut m(s_jbuf, sizeof s_jbuf, &sinkMem, &one);
      const size_t before = cursor;
      if (!defsPushNext(m, cursor, since, full, &accept, seq_max, now)) break;
      m.flush();
      if (!m.ok() || one.len + 2 > body.cap - header_len - 64) {
        // Ne tiendrait dans aucun lot : compte et ignore (jamais de boucle).
        CfgLock l;
        ++s_st.too_big;
        continue;
      }
      if (body.len + one.len + 2 > body.cap - 64) {
        cursor = before;  // repris dans le POST suivant
        more = true;
        break;
      }
      if (count) body.buf[body.len++] = ',';
      std::memcpy(body.buf + body.len, one.buf, one.len);
      body.len += one.len;
      ++count;
    }
    const uint32_t us = static_cast<uint32_t>(esp_timer_get_time() - t0);
    if (body.len + 3 > body.cap) return false;
    body.buf[body.len++] = ']';
    body.buf[body.len++] = '}';
    if (count == 0 && !full) break;  // rien de neuf
    char err[48] = "";
    const int64_t p0 = esp_timer_get_time();
    const int code = post(cfg.url, body.buf, body.len, err, sizeof err);
    const uint32_t ms = static_cast<uint32_t>((esp_timer_get_time() - p0) / 1000);
    CfgLock l;
    s_st.last_try_ms = nowMs();
    s_st.last_http = code;
    s_st.last_ms = ms;
    s_st.last_bytes = static_cast<uint32_t>(body.len);
    s_st.build_us = us;
    s_st.build_msgs = count;
    if (us > s_st.max_build_us) s_st.max_build_us = us;
    if (code < 200 || code >= 300) {
      if (!err[0]) snprintf(err, sizeof err, "HTTP %d", code);
      snprintf(s_st.last_err, sizeof s_st.last_err, "%s", err);
      ++s_st.failures;
      ++s_st.consecutive;
      return false;
    }
    ++s_st.posts;
    s_st.messages += count;
    s_st.consecutive = 0;
    s_st.last_ok_ms = s_st.last_try_ms;
    s_st.last_err[0] = 0;
    sent_any = true;
  }
  // Tout est parti : reprise au numero lu AVANT le parcours ; tout ce qui a
  // change pendant l'envoi (seq > seq_now) repartira au prochain cycle.
  since = seq_now;
  (void)sent_any;
  (void)seq_max;
  return true;
}

void task(void*) {
  uint32_t since = 0;
  uint64_t last_gap = 0, last_full = 0, retry_at = 0;
  uint32_t backoff = kBackoffMin;
  bool was_failing = false;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    Config cfg;
    {
      CfgLock l;
      cfg = s_cfg;
    }
    if (!cfg.enabled || !cfg.url[0] || !wifiConnected()) continue;
    // Demande d'envoi immediat : consommee seulement quand l'envoi est tente.
    const bool force = s_force.exchange(false);
    const uint64_t now = nowMs();
    if (!force && now < retry_at) continue;
    const bool full = force || last_full == 0 || now - last_full >= uint64_t{cfg.full_s} * 1000;
    if (!full && now - last_gap < uint64_t{cfg.gap_s} * 1000) continue;
    std::memcpy(s_run_filter, cfg.filter, sizeof s_run_filter);
    last_gap = now;
    if (sendCycle(cfg, full, since)) {
      if (full) last_full = now;
      backoff = kBackoffMin;
      retry_at = 0;
      if (was_failing) ESP_LOGW(TAG, "Envoi vers Jeedom rétabli");
      was_failing = false;
    } else {
      char err[48];
      {
        CfgLock l;
        snprintf(err, sizeof err, "%s", s_st.last_err);
      }
      if (!was_failing)
        ESP_LOGW(TAG, "Envoi vers Jeedom en échec (%s) : nouvel essai dans %u s", err,
                 static_cast<unsigned>(backoff));
      was_failing = true;
      retry_at = now + uint64_t{backoff} * 1000;
      backoff = backoff * 2 > kBackoffMax ? kBackoffMax : backoff * 2;
    }
  }
}

// ---------------------------------------------------------------- HTTP

esp_err_t reply(httpd_req_t* req, const char* status, const char* json) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_sendstr(req, json);
}

bool sinkHttp(void* ctx, const char* d, size_t n) {
  return httpd_resp_send_chunk(static_cast<httpd_req_t*>(ctx), d, n) == ESP_OK;
}

esp_err_t getPush(httpd_req_t* req) {
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char buf[256];
  observe::JsonOut j(buf, sizeof buf, &sinkHttp, req);
  pushStatus(j);
  j.flush();
  if (!j.ok()) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

// Valeur d'une cle d'un objet JSON plat : chaine (echappements \" \\ \/)
// ou litteral (nombre, true, false). false si absente ou invalide.
bool jsonField(const char* body, const char* key, char* out, size_t cap, bool& is_str) {
  char pat[24];
  snprintf(pat, sizeof pat, "\"%s\"", key);
  const char* p = std::strstr(body, pat);
  if (!p) return false;
  p += std::strlen(pat);
  auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
  while (blank(*p)) ++p;
  if (*p++ != ':') return false;
  while (blank(*p)) ++p;
  size_t n = 0;
  if (*p == '"') {
    is_str = true;
    for (++p; *p && *p != '"'; ++p) {
      if (*p == '\\') {
        ++p;
        if (*p != '"' && *p != '\\' && *p != '/') return false;
      }
      if (n + 1 >= cap) return false;
      out[n++] = *p;
    }
    if (*p != '"') return false;
  } else {
    is_str = false;
    while (*p && *p != ',' && *p != '}' && !blank(*p)) {
      if (n + 1 >= cap) return false;
      out[n++] = *p++;
    }
  }
  out[n] = 0;
  return true;
}

bool parseU16(const char* v, uint16_t lo, uint16_t hi, uint16_t& out) {
  char* end = nullptr;
  const long n = strtol(v, &end, 10);
  if (end == v || *end || n < lo || n > hi) return false;
  out = static_cast<uint16_t>(n);
  return true;
}

esp_err_t putPush(httpd_req_t* req) {
  if (!httpAuthorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  char body[512] = {};
  if (req->content_len >= sizeof body) return reply(req, "413 Payload Too Large", "{\"error\":\"size\"}");
  int got = 0;
  while (got < static_cast<int>(req->content_len)) {
    const int r = httpd_req_recv(req, body + got, req->content_len - got);
    if (r <= 0) return reply(req, "400 Bad Request", "{\"error\":\"transfer\"}");
    got += r;
  }
  Config c;
  {
    CfgLock l;
    c = s_cfg;
  }
  char v[200];
  bool str;
  if (jsonField(body, "url", v, sizeof v, str)) {
    if (!str || (v[0] && std::strncmp(v, "http://", 7) != 0) || std::strlen(v) >= sizeof c.url)
      return reply(req, "400 Bad Request", "{\"error\":\"url\",\"detail\":\"http:// seulement\"}");
    std::memcpy(c.url, v, std::strlen(v) + 1);  // longueur verifiee
  }
  if (jsonField(body, "filter", v, sizeof v, str)) {
    if (!str || std::strlen(v) >= sizeof c.filter)
      return reply(req, "400 Bad Request", "{\"error\":\"filter\"}");
    std::memcpy(c.filter, v, std::strlen(v) + 1);  // longueur verifiee
  }
  if (jsonField(body, "enabled", v, sizeof v, str)) {
    if (str || (std::strcmp(v, "true") != 0 && std::strcmp(v, "false") != 0))
      return reply(req, "400 Bad Request", "{\"error\":\"enabled\"}");
    c.enabled = v[0] == 't';
  }
  if (jsonField(body, "gap", v, sizeof v, str) && (str || !parseU16(v, 1, 3600, c.gap_s)))
    return reply(req, "400 Bad Request", "{\"error\":\"gap\",\"detail\":\"1 a 3600 s\"}");
  if (jsonField(body, "full", v, sizeof v, str) && (str || !parseU16(v, 10, 65535, c.full_s)))
    return reply(req, "400 Bad Request", "{\"error\":\"full\",\"detail\":\"10 a 65535 s\"}");
  if (c.enabled && !c.url[0]) return reply(req, "400 Bad Request", "{\"error\":\"url\"}");
  if (!save(c)) return reply(req, "500 Internal Server Error", "{\"error\":\"nvs\"}");
  {
    CfgLock l;
    s_cfg = c;
    s_st.consecutive = 0;
  }
  s_force = true;
  char m[64];
  maskedUrl(c.url, m, sizeof m);
  ESP_LOGW(TAG, "Envoi vers Jeedom %s (%s, changements toutes les %u s, tout toutes les %u s, filtre « %s »)",
           c.enabled ? "activé" : "désactivé", m, c.gap_s, c.full_s, c.filter);
  return getPush(req);
}

esp_err_t postNow(httpd_req_t* req) {
  if (!httpAuthorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  s_force = true;
  return reply(req, "202 Accepted", "{\"ok\":true}");
}

}  // namespace

bool jsonGetField(const char* body, const char* key, char* out, size_t cap, bool& is_str) {
  return jsonField(body, key, out, cap, is_str);
}

void pushStatus(observe::JsonOut& j) {
  Config c;
  Stats st;
  {
    CfgLock l;
    c = s_cfg;
    st = s_st;
  }
  const uint64_t now = nowMs();
  char m[200];
  maskedUrl(c.url, m, sizeof m);
  j.open('{').key("enabled").boolean(c.enabled).key("url").str(m);
  j.key("gap").num(static_cast<uint32_t>(c.gap_s)).key("full").num(static_cast<uint32_t>(c.full_s));
  j.key("filter").str(c.filter);
  j.key("posts").num(st.posts).key("messages").num(st.messages);
  j.key("failures").num(st.failures).key("consecutive").num(st.consecutive);
  j.key("last_http").num(static_cast<int64_t>(st.last_http));
  j.key("last_ok_s");
  if (st.last_ok_ms) j.num((now - st.last_ok_ms) / 1000); else j.null();
  j.key("last_ms").num(st.last_ms).key("last_bytes").num(st.last_bytes);
  j.key("build_us").num(st.build_us).key("build_msgs").num(st.build_msgs);
  j.key("max_build_us").num(st.max_build_us).key("too_big").num(st.too_big);
  j.key("last_err").str(st.last_err);
  j.key("stack_free");
  if (s_task) j.num(static_cast<uint32_t>(uxTaskGetStackHighWaterMark(s_task))); else j.null();
  j.close('}');
}

void pushStart() {
  s_mtx = xSemaphoreCreateMutexStatic(&s_mtx_buf);
  load();
  // Priorite 2 : sous le bus (15), la bibliotheque (5) et le serveur HTTP.
  xTaskCreate(&task, "push", 4096, nullptr, 2, &s_task);
  if (s_cfg.enabled) {
    char m[64];
    maskedUrl(s_cfg.url, m, sizeof m);
    ESP_LOGI(TAG, "Envoi vers Jeedom actif : %s, filtre « %s »", m, s_cfg.filter);
  }
}

void pushRegister(httpd_handle_t server) {
  const httpd_uri_t uris[] = {
      {.uri = "/api/v1/push", .method = HTTP_GET, .handler = &getPush, .user_ctx = nullptr},
      {.uri = "/api/v1/push", .method = HTTP_PUT, .handler = &putPush, .user_ctx = nullptr},
      {.uri = "/api/v1/push/now", .method = HTTP_POST, .handler = &postNow, .user_ctx = nullptr},
  };
  for (const auto& u : uris) httpRegister(server, u);
}

}  // namespace app
