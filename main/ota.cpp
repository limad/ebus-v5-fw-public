// SPDX-License-Identifier: GPL-3.0-or-later
// Mise a jour par le reseau : POST /api/v1/ota (image brute dans le corps),
// jeton dans « Authorization: Bearer ... ».
//
// Garde-fous :
//  - jeton enregistre dans la NVS par la console USB (`ota token ...`) ;
//    sans jeton, la mise a jour par le reseau est fermee ;
//  - en-tete de l'image controle avant toute ecriture (projet, variante :
//    une LISTEN_ONLY n'accepte qu'une LISTEN_ONLY, cf. ota_policy) ;
//  - signature verifiee par ESP-IDF a la fin (esp_ota_end) : seules nos
//    images signees s'installent ;
//  - la nouvelle image doit prouver qu'elle tourne (bus et Wi-Fi) en moins
//    de 3 min, sinon retour a l'ancienne (otaBootTick).
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "ota_policy/ota_policy.hpp"

#include "shared.hpp"

namespace app {
bool httpRegister(httpd_handle_t server, const httpd_uri_t& u);  // http_api.cpp

namespace {

constexpr const char* TAG = "ota";
constexpr const char* kNs = "ota";
constexpr size_t kChunk = 4096;
constexpr size_t kTokenMax = 64;
constexpr size_t kTokenMin = 16;
// En-tete d'image + 1er segment + description de l'application.
constexpr size_t kHeadLen = sizeof(esp_image_header_t) +
                            sizeof(esp_image_segment_header_t) +
                            sizeof(esp_app_desc_t);

std::atomic<bool> s_busy{false};
bool s_pending = false;  // tache principale seulement
esp_timer_handle_t s_reboot = nullptr;

#if CONFIG_EBUS_V5_LISTEN_ONLY
constexpr bool kListenOnly = true;
#else
constexpr bool kListenOnly = false;
#endif

bool loadToken(char* out, size_t cap, size_t* len) {
  nvs_handle_t h;
  if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) return false;
  size_t l = cap;
  const bool ok = nvs_get_str(h, "token", out, &l) == ESP_OK && l > 1;
  nvs_close(h);
  if (ok) *len = l - 1;  // l compte le terminateur
  return ok;
}

bool authorized(httpd_req_t* req) {
  char token[kTokenMax + 1];
  size_t tlen = 0;
  if (!loadToken(token, sizeof token, &tlen)) return false;
  char hdr[8 + kTokenMax + 1];
  if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof hdr) != ESP_OK)
    return false;
  if (std::strncmp(hdr, "Bearer ", 7) != 0) return false;
  const char* given = hdr + 7;
  return ota::tokenEquals(given, std::strlen(given), token, tlen);
}

esp_err_t reply(httpd_req_t* req, const char* status, const char* json) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_sendstr(req, json);
}

void onReboot(void*) { esp_restart(); }

struct Busy {
  ~Busy() { s_busy = false; }
};

esp_err_t postOta(httpd_req_t* req) {
  bool idle = false;
  if (!s_busy.compare_exchange_strong(idle, true))
    return reply(req, "409 Conflict", "{\"error\":\"busy\"}");
  Busy busy;
  if (!authorized(req))
    return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");

  const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
  if (part == nullptr)
    return reply(req, "500 Internal Server Error", "{\"error\":\"partition\"}");
  const size_t total = req->content_len;
  if (total < kHeadLen || total > part->size)
    return reply(req, "413 Payload Too Large", "{\"error\":\"size\"}");

  std::unique_ptr<char[]> buf(new (std::nothrow) char[kChunk]);
  if (!buf) return reply(req, "500 Internal Server Error", "{\"error\":\"memory\"}");

  // En-tete lu et controle avant d'ouvrir la partition.
  size_t got = 0;
  int timeouts = 0;
  while (got < kHeadLen) {
    const int r = httpd_req_recv(req, buf.get() + got, kHeadLen - got);
    if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
    if (r <= 0) return reply(req, "400 Bad Request", "{\"error\":\"transfer\"}");
    got += static_cast<size_t>(r);
  }
  esp_image_header_t img;
  esp_app_desc_t desc;
  std::memcpy(&img, buf.get(), sizeof img);
  std::memcpy(&desc, buf.get() + sizeof(esp_image_header_t) +
                         sizeof(esp_image_segment_header_t),
              sizeof desc);
  if (img.magic != ESP_IMAGE_HEADER_MAGIC || desc.magic_word != ESP_APP_DESC_MAGIC_WORD)
    return reply(req, "400 Bad Request", "{\"error\":\"not_an_app\"}");
  const ota::Verdict v = ota::check(desc.project_name, desc.version, kListenOnly);
  if (v != ota::Verdict::ok) {
    ESP_LOGW(TAG, "Mise à jour refusée : %s (projet %.32s, version %.32s)", ota::verdictName(v),
             desc.project_name, desc.version);
    char out[80];
    std::snprintf(out, sizeof out, "{\"error\":\"%s\"}", ota::verdictName(v));
    return reply(req, "403 Forbidden", out);
  }
  ESP_LOGI(TAG, "Mise à jour : réception de la version %.32s (%u octets) vers la partition %s", desc.version,
           static_cast<unsigned>(total), part->label);

  esp_ota_handle_t h = 0;
  if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK)
    return reply(req, "500 Internal Server Error", "{\"error\":\"begin\"}");
  if (esp_ota_write(h, buf.get(), got) != ESP_OK) {
    esp_ota_abort(h);
    return reply(req, "500 Internal Server Error", "{\"error\":\"write\"}");
  }
  while (got < total) {
    const size_t want = total - got < kChunk ? total - got : kChunk;
    const int r = httpd_req_recv(req, buf.get(), want);
    if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
    if (r <= 0) {
      esp_ota_abort(h);
      return reply(req, "400 Bad Request", "{\"error\":\"transfer\"}");
    }
    if (esp_ota_write(h, buf.get(), static_cast<size_t>(r)) != ESP_OK) {
      esp_ota_abort(h);
      return reply(req, "500 Internal Server Error", "{\"error\":\"write\"}");
    }
    got += static_cast<size_t>(r);
  }
  // Somme de controle et signature : une image non signee par notre cle
  // echoue ici (ESP_ERR_OTA_VALIDATE_FAILED).
  const esp_err_t err = esp_ota_end(h);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Mise à jour refusée : image invalide ou non signée (%s)", esp_err_to_name(err));
    return reply(req, "400 Bad Request", "{\"error\":\"invalid_or_unsigned\"}");
  }
  if (esp_ota_set_boot_partition(part) != ESP_OK)
    return reply(req, "500 Internal Server Error", "{\"error\":\"boot\"}");
  ESP_LOGW(TAG, "Mise à jour : version %.32s installée sur %s, redémarrage dans 1 s", desc.version, part->label);
  reply(req, "200 OK", "{\"ok\":true,\"reboot\":true}");
  esp_timer_start_once(s_reboot, 1000 * 1000);
  return ESP_OK;
}

esp_err_t postReboot(httpd_req_t* req) {
  if (!authorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  reply(req, "200 OK", "{\"ok\":true,\"reboot\":true}");
  esp_timer_start_once(s_reboot, 1000 * 1000);
  return ESP_OK;
}

}  // namespace

void otaInit() {
  esp_timer_create_args_t a = {};
  a.callback = &onReboot;
  a.name = "reboot";
  ESP_ERROR_CHECK(esp_timer_create(&a, &s_reboot));
  esp_ota_img_states_t st;
  s_pending = esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK &&
              st == ESP_OTA_IMG_PENDING_VERIFY;
  if (s_pending) ESP_LOGW(TAG, "Nouvelle version à l'essai : validée après 60 s de bon fonctionnement, sinon retour à la précédente (3 min au plus)");
}

void otaBootTick(uint64_t now_ms, bool bus_ok) {
  if (!s_pending) return;
  switch (ota::pendingImage(now_ms, bus_ok, wifiConnected())) {
    case ota::Boot::validate:
      esp_ota_mark_app_valid_cancel_rollback();
      s_pending = false;
      ESP_LOGI(TAG, "Nouvelle version validée : elle est conservée");
      break;
    case ota::Boot::rollback:
      ESP_LOGE(TAG, "Nouvelle version non validée (bus ou Wi-Fi défaillant) : retour à la version précédente");
      esp_ota_mark_app_invalid_rollback_and_reboot();
      break;
    case ota::Boot::wait:
      break;
  }
}

bool otaPending() { return s_pending; }

bool httpAuthorized(httpd_req_t* req) { return authorized(req); }

void otaRegister(httpd_handle_t server) {
  const httpd_uri_t uris[] = {
      {.uri = "/api/v1/ota", .method = HTTP_POST, .handler = &postOta,
       .user_ctx = nullptr},
      {.uri = "/api/v1/reboot", .method = HTTP_POST, .handler = &postReboot,
       .user_ctx = nullptr},
  };
  for (const auto& u : uris) httpRegister(server, u);
}

int cmdOta(int argc, char** argv) {
  if (argc == 3 && std::strcmp(argv[1], "token") == 0) {
    const size_t n = std::strlen(argv[2]);
    if (n < kTokenMin || n > kTokenMax) {
      printf("jeton de %u a %u caracteres\n", static_cast<unsigned>(kTokenMin),
             static_cast<unsigned>(kTokenMax));
      return 1;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(kNs, NVS_READWRITE, &h);
    if (err == ESP_OK) {
      err = nvs_set_str(h, "token", argv[2]);
      if (err == ESP_OK) err = nvs_commit(h);
      nvs_close(h);
    }
    printf(err == ESP_OK ? "jeton enregistre\n" : "ecriture NVS impossible : %s\n",
           esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
  }
  if (argc == 2 && std::strcmp(argv[1], "clear") == 0) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(kNs, NVS_READWRITE, &h);
    if (err == ESP_OK) {
      err = nvs_erase_all(h);
      if (err == ESP_OK) err = nvs_commit(h);
      nvs_close(h);
    }
    printf(err == ESP_OK ? "jeton efface : mise a jour reseau fermee\n"
                         : "effacement impossible : %s\n",
           esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
  }
  char token[kTokenMax + 1];
  size_t tlen = 0;
  const esp_partition_t* run = esp_ota_get_running_partition();
  printf("partition %s, image %s, jeton %s\n", run ? run->label : "?",
         s_pending ? "a l'essai" : "validee",
         loadToken(token, sizeof token, &tlen) ? "present" : "absent (OTA fermee)");
  return 0;
}

}  // namespace app
