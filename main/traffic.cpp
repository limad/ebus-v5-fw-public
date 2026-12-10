// SPDX-License-Identifier: GPL-3.0-or-later
// Mesures M4/M5 : trafic par maitre et par message (observe/traffic.hpp),
// gardees en NVS toutes les 30 min et avant chaque redemarrage logiciel
// (mise a jour, bouton Redemarrer). Une coupure de courant perd au plus
// 30 min, temps d'observation compris : les mesures restent coherentes.
#include <cstdlib>
#include <cstring>

#include "esp_err.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"

#include "observe/json_out.hpp"
#include "observe/traffic.hpp"
#include "shared.hpp"

namespace app {
bool httpAuthorized(httpd_req_t* req);                          // ota.cpp
bool httpRegister(httpd_handle_t server, const httpd_uri_t& u);  // http_api.cpp

namespace {

constexpr const char* TAG = "trafic";
constexpr const char* kNs = "traffic";
constexpr const char* kKey = "s";
constexpr uint64_t kSaveEveryMs = 30ull * 60 * 1000;

// Etat de la sauvegarde, sous le verrou partage.
uint64_t s_saved_ms = 0;  // 0 : jamais dans ce demarrage
uint32_t s_saves = 0, s_save_failures = 0;
esp_err_t s_save_err = ESP_OK;
size_t s_saved_bytes = 0;
uint64_t s_last_tick_ms = 0;
uint64_t s_obs_ms = 0;  // reste de temps d'observation (< 1 s)

bool save() {
  auto* buf = static_cast<uint8_t*>(std::malloc(observe::TrafficStats::kMaxBlob));
  if (buf == nullptr) {
    Lock l;
    ++s_save_failures;
    s_save_err = ESP_ERR_NO_MEM;
    return false;
  }
  size_t n;
  {
    Lock l;
    n = shared().traffic.serialize(buf, observe::TrafficStats::kMaxBlob);
  }
  nvs_handle_t h;
  esp_err_t err = nvs_open(kNs, NVS_READWRITE, &h);
  if (err == ESP_OK) {
    err = nvs_set_blob(h, kKey, buf, n);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
  }
  std::free(buf);
  Lock l;
  s_save_err = err;
  if (err != ESP_OK) {
    ++s_save_failures;
    return false;
  }
  ++s_saves;
  s_saved_ms = nowMs();
  s_saved_bytes = n;
  return true;
}

void onShutdown() {
  if (!save()) ESP_LOGW(TAG, "Mesures de trafic non sauvegardées avant le redémarrage");
}

// Anti-CSRF, comme /api/v1/log/clear : un formulaire ne peut pas envoyer
// ce type sans requete preliminaire CORS.
bool jsonRequest(httpd_req_t* req) {
  char ct[40];
  return httpd_req_get_hdr_value_str(req, "Content-Type", ct, sizeof ct) == ESP_OK &&
         std::strncmp(ct, "application/json", 16) == 0;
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

void optEpoch(observe::JsonOut& j, uint32_t s) {
  if (s) j.num(s); else j.null();
}

esp_err_t getTraffic(httpd_req_t* req) {
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char buf[512];
  observe::JsonOut j(buf, sizeof buf, &sinkHttp, req);
  const uint64_t now = nowMs();
  observe::TrafficHeader h;
  uint16_t boot;
  uint64_t saved_ms;
  uint32_t saves, failures;
  esp_err_t err;
  size_t bytes;
  {
    Lock l;
    h = shared().traffic.header();
    boot = shared().traffic.boot();
    saved_ms = s_saved_ms;
    saves = s_saves;
    failures = s_save_failures;
    err = s_save_err;
    bytes = s_saved_bytes;
  }
  j.open('{').key("since");
  optEpoch(j, h.since_s);
  j.key("now");
  optEpoch(j, epochS(now));
  j.key("observed_s").num(h.observed_s).key("boots").num(h.boots);
  j.key("overflow").num(h.overflow).key("overflow_key");
  if (h.overflow) j.hex(h.overflow_key, 5); else j.null();
  j.key("buckets_s").open('[');
  for (uint32_t b : observe::kTrafficBucketS) j.item().num(b);
  j.close(']');
  j.key("capacity").num(static_cast<uint32_t>(observe::kTrafficCap));
  j.key("saved").open('{').key("age_s");
  if (saved_ms) j.num((now - saved_ms) / 1000); else j.null();
  j.key("count").num(saves).key("failures").num(failures);
  j.key("bytes").num(static_cast<uint32_t>(bytes)).key("err").str(esp_err_to_name(err));
  nvs_stats_t st;
  if (nvs_get_stats(nullptr, &st) == ESP_OK)
    j.key("nvs_used").num(static_cast<uint32_t>(st.used_entries))
        .key("nvs_free").num(static_cast<uint32_t>(st.free_entries));
  j.close('}');
  j.key("entries").open('[');
  for (size_t i = 0; i < h.count; ++i) {
    observe::TrafficEntry e;
    {
      Lock l;
      if (i >= shared().traffic.size()) break;  // remis a zero entre-temps
      e = shared().traffic.at(i);
    }
    const uint8_t id[2] = {e.pb, e.sb};
    j.open('{').key("qq").hex(&e.qq, 1).key("zz").hex(&e.zz, 1).key("id").hex(id, 2);
    j.key("op");
    if (e.op != observe::kNoOp) j.hex(&e.op, 1); else j.null();
    j.key("count").num(e.count).key("errs").num(e.errs);
    j.key("first");
    optEpoch(j, e.first_s);
    j.key("last");
    optEpoch(j, e.last_s);
    j.key("last_age_s");
    if (e.boot == boot && boot != 0) j.num((now - e.last_ms) / 1000); else j.null();
    j.key("n").num(e.n_dt);
    if (e.n_dt) {
      j.key("min_ms").num(e.min_dt_ms).key("avg_ms").num(e.sum_dt_ms / e.n_dt);
      j.key("max_ms").num(e.max_dt_ms);
    }
    j.key("hist").open('[');
    for (uint32_t c : e.hist) j.item().num(c);
    j.close(']').key("gaps").open('[');
    for (const auto& g : e.gaps) {
      if (g.ms == 0) break;
      j.open('[').item().num(g.ms);
      j.item();
      optEpoch(j, g.end_s);
      j.close(']');
    }
    j.close(']').close('}');
  }
  j.close(']').close('}');
  j.flush();
  if (!j.ok()) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

esp_err_t postReset(httpd_req_t* req) {
  if (!httpAuthorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  if (!jsonRequest(req))
    return reply(req, "415 Unsupported Media Type", "{\"error\":\"content_type\"}");
  {
    Lock l;
    shared().traffic.clear(epochS(nowMs()));
  }
  save();
  ESP_LOGW(TAG, "Mesures de trafic remises à zéro");
  return reply(req, "200 OK", "{\"ok\":true}");
}

}  // namespace

uint32_t epochS(uint64_t now_ms) {
  const uint64_t b = bootEpochMs();
  return b ? static_cast<uint32_t>((b + now_ms) / 1000) : 0;
}

void trafficInit() {
  bool restored = false;
  auto* buf = static_cast<uint8_t*>(std::malloc(observe::TrafficStats::kMaxBlob));
  if (buf != nullptr) {
    size_t n = observe::TrafficStats::kMaxBlob;
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READONLY, &h) == ESP_OK) {
      if (nvs_get_blob(h, kKey, buf, &n) == ESP_OK) {
        Lock l;
        restored = shared().traffic.restore(buf, n);
      }
      nvs_close(h);
    }
    std::free(buf);
  }
  uint32_t entries, boots, observed;
  {
    Lock l;
    shared().traffic.beginBoot();
    entries = static_cast<uint32_t>(shared().traffic.size());
    boots = shared().traffic.header().boots;
    observed = shared().traffic.header().observed_s;
  }
  s_last_tick_ms = nowMs();
  esp_register_shutdown_handler(&onShutdown);
  if (restored)
    ESP_LOGI(TAG, "Mesures de trafic reprises : %u messages, %u démarrages, %u h d'observation",
             static_cast<unsigned>(entries), static_cast<unsigned>(boots),
             static_cast<unsigned>(observed / 3600));
  else
    ESP_LOGI(TAG, "Mesures de trafic : début");
}

void trafficTick(uint64_t now_ms) {
  const uint64_t d = now_ms - s_last_tick_ms;
  s_last_tick_ms = now_ms;
  // Temps d'observation : seulement quand le bus vit (SYN recent).
  if (synRecent(now_ms)) s_obs_ms += d;
  if (s_obs_ms >= 1000) {
    const uint32_t s = static_cast<uint32_t>(s_obs_ms / 1000);
    s_obs_ms -= static_cast<uint64_t>(s) * 1000;
    Lock l;
    shared().traffic.addObserved(s, epochS(now_ms));
  }
  uint64_t saved;
  {
    Lock l;
    saved = s_saved_ms;
  }
  static uint64_t s_last_try = 0;
  if (now_ms - (saved > s_last_try ? saved : s_last_try) >= kSaveEveryMs) {
    s_last_try = now_ms;
    if (!save()) ESP_LOGW(TAG, "Sauvegarde des mesures de trafic impossible");
  }
}

void trafficRegister(httpd_handle_t server) {
  const httpd_uri_t uris[] = {
      {.uri = "/api/v1/traffic", .method = HTTP_GET, .handler = &getTraffic, .user_ctx = nullptr},
      {.uri = "/api/v1/traffic/reset", .method = HTTP_POST, .handler = &postReset,
       .user_ctx = nullptr},
  };
  for (const auto& u : uris)
    if (!httpRegister(server, u)) ESP_LOGE(TAG, "Route %s non enregistrée", u.uri);
}

}  // namespace app
