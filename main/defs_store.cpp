// SPDX-License-Identifier: GPL-3.0-or-later
// Definitions (E3) : paquet EBB1 dans la partition « storage » (deux
// emplacements de 192 Ko, l'actif note en NVS), projete en memoire et lu en
// place ; cache des messages observes ; API :
//   GET  /api/v1/defs              paquet actif, autre emplacement, cache
//   PUT  /api/v1/defs              televersement (jeton), bascule si valide
//   POST /api/v1/defs/rollback     retour a l'autre emplacement (jeton)
//   GET  /api/v1/ebus/list[?from=N]               (compatible micro-ebusd)
//   PUT  /api/v1/ebus/get[?from=0|1|2]  {f,e}      (compatible micro-ebusd)
//   GET  /api/v1/ebus/:circuit/:name/get?from=     (compatible micro-ebusd)
//   PUT  /api/v1/ebus/:circuit/:name/set           (refuse en ecoute seule)
//   GET  /api/v1/values[?from=N]   messages vus, decodes (IHM)
// En ecoute seule, from=0 et from=1 repondent depuis le cache (valeurs vues
// passer sur le bus, y compris les reponses aux lectures de la box) ;
// from=2 (lecture forcee) et set sont refuses.
#include <atomic>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "codec/codec.hpp"
#include "defs/bundle.hpp"
#include "defs/cache.hpp"
#include "observe/json_out.hpp"
#include "shared.hpp"

namespace app {
bool httpAuthorized(httpd_req_t* req);  // ota.cpp
bool httpRegister(httpd_handle_t server, const httpd_uri_t& u);  // http_api.cpp

namespace {

constexpr const char* TAG = "defs";
constexpr size_t kSlotSize = 0x30000;  // 192 Ko
constexpr size_t kMaxBundle = 96 * 1024;
#if CONFIG_EBUS_V5_LISTEN_ONLY
constexpr bool kListenOnly = true;
#else
constexpr bool kListenOnly = false;
#endif

SemaphoreHandle_t s_mtx = nullptr;
StaticSemaphore_t s_mtx_buf;
const esp_partition_t* s_part = nullptr;
defs::Bundle s_bundle;
defs::Cache s_cache;
int s_slot = -1;  // emplacement actif, -1 : aucun paquet
esp_partition_mmap_handle_t s_map = 0;
bool s_mapped = false;
uint32_t s_unmatched = 0;   // telegrammes sans definition
std::atomic<uint32_t> s_skipped{0};  // mises a jour sautees (verrou pris), hors verrou
bool s_upload_busy = false;
bool s_persisted = true;
// Etat de l'emplacement non actif (taches HTTP seulement : une requete a la fois).
struct OtherSlot {
  int slot = -1;  // -1 : a recalculer
  bool ok = false;
  uint32_t created = 0;
  uint8_t digest[32] = {};
};
OtherSlot s_other;  // choix de l'emplacement bien enregistre en NVS

std::atomic<uint32_t> s_hold_max_us{0};  // plus longue detention du verrou

struct Guard {
  explicit Guard(TickType_t wait = portMAX_DELAY)
      : ok(xSemaphoreTake(s_mtx, wait) == pdTRUE), t0(esp_timer_get_time()) {}
  ~Guard() {
    if (!ok) return;
    const uint32_t us = static_cast<uint32_t>(esp_timer_get_time() - t0);
    xSemaphoreGive(s_mtx);
    if (us > s_hold_max_us.load()) s_hold_max_us = us;
  }
  bool ok;
  int64_t t0;
};

uint32_t le32(const uint8_t* p) {
  return uint32_t{p[0]} | (uint32_t{p[1]} << 8) | (uint32_t{p[2]} << 16) |
         (uint32_t{p[3]} << 24);
}

// Taille annoncee par l'en-tete d'un emplacement, 0 si pas de paquet.
size_t slotLength(int slot) {
  uint8_t h[12];
  if (!s_part || esp_partition_read(s_part, slot * kSlotSize, h, sizeof h) != ESP_OK)
    return 0;
  if (std::memcmp(h, "EBB1", 4) != 0) return 0;
  const uint32_t len = le32(h + 8);
  return len >= 64 && len <= kMaxBundle ? len : 0;
}

// Projette et valide un emplacement. En cas de succes, remplace le paquet
// actif (verrou tenu par l'appelant).
defs::Error mapSlot(int slot) {
  const size_t len = slotLength(slot);
  if (len == 0) return defs::Error::too_short;
  const void* ptr = nullptr;
  esp_partition_mmap_handle_t h = 0;
  if (esp_partition_mmap(s_part, slot * kSlotSize, len, ESP_PARTITION_MMAP_DATA,
                         &ptr, &h) != ESP_OK)
    return defs::Error::too_short;
  defs::Bundle b;
  const defs::Error e = b.open(static_cast<const uint8_t*>(ptr), len);
  if (e != defs::Error::ok) {
    esp_partition_munmap(h);
    return e;
  }
  if (s_mapped) esp_partition_munmap(s_map);
  s_bundle = b;
  s_map = h;
  s_mapped = true;
  s_slot = slot;
  s_cache.clear();
  s_unmatched = 0;
  return e;
}

// Verifie un emplacement sans l'activer : taille et empreinte.
bool slotValid(int slot, uint32_t* created, uint8_t digest[32]) {
  const size_t len = slotLength(slot);
  if (len == 0) return false;
  const void* ptr = nullptr;
  esp_partition_mmap_handle_t h = 0;
  if (esp_partition_mmap(s_part, slot * kSlotSize, len, ESP_PARTITION_MMAP_DATA,
                         &ptr, &h) != ESP_OK)
    return false;
  defs::Bundle b;
  const bool ok = b.open(static_cast<const uint8_t*>(ptr), len) == defs::Error::ok;
  if (ok) {
    if (created) *created = b.created();
    if (digest) std::memcpy(digest, b.digest(), 32);
  }
  esp_partition_munmap(h);
  return ok;
}

bool saveSlot(int slot) {
  nvs_handle_t h;
  if (nvs_open("defs", NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t e = nvs_set_i8(h, "slot", static_cast<int8_t>(slot));
  if (e == ESP_OK) e = nvs_commit(h);
  nvs_close(h);
  if (e != ESP_OK)
    ESP_LOGE(TAG, "Choix du paquet non enregistré (NVS : %s) : l'ancien reviendra au redémarrage",
             esp_err_to_name(e));
  return e == ESP_OK;
}

int loadSlot() {
  nvs_handle_t h;
  int8_t v = -1;
  if (nvs_open("defs", NVS_READONLY, &h) == ESP_OK) {
    nvs_get_i8(h, "slot", &v);
    nvs_close(h);
  }
  return v == 0 || v == 1 ? v : -1;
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

// Puits memoire : le JSON d'un message est produit sous verrou dans ce
// tampon, puis envoye apres l'avoir rendu (jamais d'envoi reseau sous verrou).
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

char s_out[6144];   // un message complet (serveur HTTP : une requete a la fois)
char s_chunk[512];

int queryInt(httpd_req_t* req, const char* key, int def) {
  char q[64], v[12];
  if (httpd_req_get_url_query_str(req, q, sizeof q) != ESP_OK) return def;
  if (httpd_query_key_value(q, key, v, sizeof v) != ESP_OK) return def;
  char* end = nullptr;
  errno = 0;
  const long n = strtol(v, &end, 10);
  if (end == v || *end != 0 || errno != 0 || n < 0 || n > 65535) return -1;
  return static_cast<int>(n);
}

void hexStr(char* out, const uint8_t* d, size_t n) {
  static const char k[] = "0123456789abcdef";
  for (size_t i = 0; i < n; ++i) {
    out[2 * i] = k[d[i] >> 4];
    out[2 * i + 1] = k[d[i] & 15];
  }
  out[2 * n] = 0;
}

// Valeur d'un champ decode, au format JSON (nombre, texte ou null).
void putValue(observe::JsonOut& j, const codec::Value& v) {
  switch (v.kind) {
    case codec::Kind::Number:
      if (v.named) j.str(v.text);
      else j.value(v.text, std::strlen(v.text));
      break;
    case codec::Kind::Text:
      j.str(v.text);
      break;
    case codec::Kind::Absent:
      // Comme ebusd : null pour un nombre absent, « -.-.- » / « -:-:- »
      // pour une date ou une heure absente.
      if (v.text[0] && std::strcmp(v.text, "-") != 0) j.str(v.text);
      else j.null();
      break;
    default:
      j.null();
  }
}

// Decodage d'une entree du cache, sous verrou : remplit les tableaux
// statiques (hors pile : ~3,7 Ko). Retourne le nombre de champs.
codec::ValueName s_vals[defs::kMaxValues];
codec::Field s_fields[defs::kMaxFields];
const char* s_names[defs::kMaxFields];
codec::Value s_dec[defs::kMaxFields];
bool s_valid[defs::kMaxFields];
bool s_ign[defs::kMaxFields];

// Listes de valeurs de tous les champs du message, cote a cote : un seul
// decodage par message (au lieu d'un par champ, cout en n^2).
constexpr size_t kPool = 512;
codec::ValueName s_pool[kPool];
bool s_split = false;  // listes trop longues pour le pool : un champ a la fois

uint8_t loadFields(const defs::MsgView& m) {
  const uint8_t n = m.field_count < defs::kMaxFields ? m.field_count : defs::kMaxFields;
  size_t used = 0;
  s_split = false;
  for (uint8_t k = 0; k < n; ++k) {
    defs::FieldView fv;
    if (!s_bundle.field(m, k, fv, s_vals, defs::kMaxValues)) return k;
    s_fields[k] = fv.field;
    s_names[k] = fv.name;
    s_ign[k] = fv.field.type == codec::Type::IGN;
    const uint8_t nv = fv.field.value_count;
    if (nv && !s_split && used + nv <= kPool) {
      std::memcpy(s_pool + used, s_vals, nv * sizeof s_vals[0]);
      s_fields[k].values = s_pool + used;
      used += nv;
    } else {
      if (nv) s_split = true;
      s_fields[k].values = nullptr;
      s_fields[k].value_count = 0;
    }
  }
  return n;
}

void decodeAll(const defs::MsgView& m, uint8_t n, const defs::CacheEntry& e) {
  if (!s_split) {
    // Un decodage par cote (maitre, esclave) ; un echec invalide ce cote.
    const codec::Result rm = codec::decode(s_fields, n, true, e.m, e.mlen, s_dec);
    static codec::Value slave[defs::kMaxFields];
    const codec::Result rs = codec::decode(s_fields, n, false, e.s, e.slen, slave);
    for (uint8_t k = 0; k < n; ++k) {
      const bool master = s_fields[k].master;
      const codec::Result r = master ? rm : rs;
      if (!master) s_dec[k] = slave[k];
      s_valid[k] = !s_ign[k] && (r == codec::Result::Ok || r == codec::Result::Empty);
    }
    return;
  }
  // Repli : listes rechargees champ par champ.
  for (uint8_t k = 0; k < n; ++k) {
    s_valid[k] = false;
    if (s_ign[k]) continue;
    defs::FieldView fv;
    if (!s_bundle.field(m, k, fv, s_vals, defs::kMaxValues)) continue;
    const bool master = fv.field.master;
    s_fields[k] = fv.field;
    const codec::Result r = codec::decode(s_fields, n, master, master ? e.m : e.s,
                                          master ? e.mlen : e.slen, s_dec);
    s_fields[k].values = nullptr;
    s_fields[k].value_count = 0;
    s_valid[k] = r == codec::Result::Ok || r == codec::Result::Empty;
  }
}

// Noms en double parmi les champs visibles (ex. 5 champs « error »).
bool duplicateNames(uint8_t n) {
  for (uint8_t a = 0; a < n; ++a) {
    if (s_ign[a] || !s_names[a][0]) continue;
    for (uint8_t b = a + 1; b < n; ++b)
      if (!s_ign[b] && std::strcmp(s_names[a], s_names[b]) == 0) return true;
  }
  return false;
}

// Message complet (definition + derniere valeur vue), sous verrou.
// detail : definition des champs ; data : valeurs decodees si vues.
void writeMessage(observe::JsonOut& j, uint16_t idx, bool detail, uint64_t now) {
  const defs::MsgView m = s_bundle.message(idx);
  j.open('{').key("name").str(m.name).key("circuit").str(m.circuit);
  j.key("f").num(static_cast<uint32_t>(m.circuit_index));
  j.key("e").num(static_cast<uint32_t>(m.index_in_circuit));
  j.key("write").boolean(m.flags & defs::kMsgWrite);
  j.key("passive").boolean(m.flags & defs::kMsgPassive);
  if (m.has_zz) j.key("zz").num(static_cast<uint32_t>(m.zz));
  char idhex[2 * defs::kMaxId + 1];
  hexStr(idhex, m.id, m.id_len);
  j.key("id").str(idhex);
  const uint8_t n = loadFields(m);
  if (detail) {
    j.key("fields").open('[');
    for (uint8_t k = 0; k < n; ++k) {
      defs::FieldView fv;
      if (s_ign[k] || !s_bundle.field(m, k, fv, s_vals, defs::kMaxValues)) continue;
      j.open('{').key("name").str(fv.name).key("type").str(fv.type_name);
      j.key("master").boolean(fv.field.master);
      if (fv.unit[0]) j.key("unit").str(fv.unit);
      if (fv.field.divisor > 1) j.key("divisor").num(static_cast<int>(fv.field.divisor));
      if (fv.field.value_count) {
        j.key("values").open('{');
        char key[12];
        for (uint8_t v = 0; v < fv.field.value_count; ++v) {
          snprintf(key, sizeof key, "%" PRIu32, s_vals[v].value);
          j.key(key).str(s_vals[v].name);
        }
        j.close('}');
      }
      j.close('}');
    }
    j.close(']');
  }
  defs::CacheEntry e;
  if (s_cache.get(idx, e)) {
    j.key("cached").num((now > e.last_ms ? now - e.last_ms : 0) / 1000);
    j.key("data").open('{');
    char qq[3];
    hexStr(qq, &e.qq, 1);
    j.key("qq").str(qq).key("cnt").num(e.count);
    char snd[33], rcv[33];
    hexStr(snd, e.m, e.mlen);
    hexStr(rcv, e.s, e.slen);
    j.key("snd").str(snd).key("rcv").str(rcv);
    decodeAll(m, n, e);
    // Noms en double ou vides : cles numerotees (rang parmi les champs
    // visibles), comme ebusd.
    const bool dup = duplicateNames(n);
    j.key("fields").open('{');
    unsigned vi = 0;
    for (uint8_t k = 0; k < n; ++k) {
      if (s_ign[k]) continue;
      char key[56];
      if (s_names[k][0] && !dup) snprintf(key, sizeof key, "%s", s_names[k]);
      else snprintf(key, sizeof key, "%u", vi);
      ++vi;
      j.key(key);
      if (s_valid[k]) putValue(j, s_dec[k]);
      else j.null();
    }
    j.close('}').close('}');
  }
  j.close('}');
}

esp_err_t sendMem(httpd_req_t* req, const Mem& m, bool ok) {
  if (!ok) return reply(req, "500 Internal Server Error", "{\"error\":\"too_large\"}");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, m.buf, m.len);
}

esp_err_t getDefs(httpd_req_t* req) {
  Mem m{s_out, sizeof s_out, 0};
  observe::JsonOut j(s_chunk, sizeof s_chunk, &sinkMem, &m);
  // Autre emplacement : valide (SHA-256 complet) hors verrou, une seule fois
  // par contenu (cache remis a zero par l'envoi et le retour arriere).
  int other;
  {
    Guard g;
    other = s_slot == 0 ? 1 : 0;
  }
  if (s_other.slot != other) {
    OtherSlot o;
    o.slot = other;
    o.ok = slotValid(other, &o.created, o.digest);
    s_other = o;
  }
  const bool other_ok = s_other.ok;
  const uint32_t other_created = s_other.created;
  const uint8_t* other_digest = s_other.digest;
  {
    Guard g;
    j.open('{').key("listen_only").boolean(kListenOnly).key("persisted").boolean(s_persisted);
    j.key("active");
    if (s_slot >= 0 && s_bundle.valid()) {
      char d[65];
      hexStr(d, s_bundle.digest(), 32);
      j.open('{').key("slot").num(s_slot).key("size").num(static_cast<uint32_t>(s_bundle.size()));
      j.key("sha256").str(d).key("created").num(s_bundle.created());
      j.key("messages").num(static_cast<uint32_t>(s_bundle.messageCount()));
      j.key("circuits").open('[');
      for (uint16_t c = 0; c < s_bundle.circuitCount(); ++c) {
        j.open('{').key("name").str(s_bundle.circuitName(c));
        j.key("messages").num(static_cast<uint32_t>(s_bundle.circuitSize(c))).close('}');
      }
      j.close(']');
      j.key("meta");
      const char* meta = s_bundle.meta();
      if (meta[0] == '{') j.value(meta, std::strlen(meta)); else j.null();
      j.close('}');
    } else {
      j.null();
    }
    j.key("other");
    if (other_ok) {
      char d[65];
      hexStr(d, other_digest, 32);
      j.open('{').key("slot").num(other).key("sha256").str(d);
      j.key("created").num(other_created).close('}');
    } else {
      j.null();
    }
    j.key("cache").open('{').key("used").num(static_cast<uint32_t>(s_cache.used()));
    j.key("capacity").num(static_cast<uint32_t>(defs::Cache::kSlots));
    j.key("overflow").num(s_cache.overflow());
    j.key("unmatched").num(s_unmatched).key("skipped").num(s_skipped.load()).key("lock_max_us").num(s_hold_max_us.load()).close('}');
    j.close('}');
    j.flush();
  }
  return sendMem(req, m, j.ok());
}

esp_err_t putDefs(httpd_req_t* req) {
  if (!httpAuthorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  if (s_part == nullptr) return reply(req, "500 Internal Server Error", "{\"error\":\"partition\"}");
  const size_t len = req->content_len;
  if (len < 64 || len > kMaxBundle)
    return reply(req, "413 Payload Too Large", "{\"error\":\"size\"}");
  if (s_upload_busy) return reply(req, "409 Conflict", "{\"error\":\"busy\"}");
  s_upload_busy = true;
  s_other.slot = -1;
  int target;
  {
    Guard g;
    target = s_slot == 0 ? 1 : 0;
  }
  ESP_LOGI(TAG, "Réception d'un paquet de définitions (%u octets) vers l'emplacement %d",
           static_cast<unsigned>(len), target);
  // Effacement puis ecriture par blocs : pendant ces operations flash, les
  // interruptions hors IRAM sont suspendues (quelques octets du bus peuvent
  // etre perdus, comme pendant une mise a jour).
  const size_t erase = (len + 4095) & ~size_t{4095};
  esp_err_t err = esp_partition_erase_range(s_part, target * kSlotSize, erase);
  size_t got = 0;
  while (err == ESP_OK && got < len) {
    const int r = httpd_req_recv(req, s_chunk, len - got < sizeof s_chunk ? len - got : sizeof s_chunk);
    if (r <= 0) {
      s_upload_busy = false;
      return reply(req, "400 Bad Request", "{\"error\":\"transfer\"}");
    }
    err = esp_partition_write(s_part, target * kSlotSize + got, s_chunk, static_cast<size_t>(r));
    got += static_cast<size_t>(r);
  }
  if (err != ESP_OK) {
    s_upload_busy = false;
    return reply(req, "500 Internal Server Error", "{\"error\":\"write\"}");
  }
  defs::Error e;
  {
    Guard g;
    e = mapSlot(target);
    if (e == defs::Error::ok) s_persisted = saveSlot(target);
  }
  s_upload_busy = false;
  if (e != defs::Error::ok) {
    ESP_LOGW(TAG, "Paquet de définitions refusé : %s (l'ancien reste actif)", defs::toString(e));
    char out[64];
    snprintf(out, sizeof out, "{\"error\":\"%s\"}", defs::toString(e));
    return reply(req, "400 Bad Request", out);
  }
  ESP_LOGW(TAG, "Nouveau paquet de définitions actif (emplacement %d) ; l'ancien reste disponible pour un retour arrière", target);
  return getDefs(req);
}

esp_err_t postRollback(httpd_req_t* req) {
  if (!httpAuthorized(req)) return reply(req, "401 Unauthorized", "{\"error\":\"token\"}");
  s_other.slot = -1;
  defs::Error e;
  int target;
  {
    Guard g;
    target = s_slot == 0 ? 1 : 0;
    e = mapSlot(target);
    if (e == defs::Error::ok) s_persisted = saveSlot(target);
  }
  if (e != defs::Error::ok) {
    char out[64];
    snprintf(out, sizeof out, "{\"error\":\"%s\"}", defs::toString(e));
    return reply(req, "409 Conflict", out);
  }
  ESP_LOGW(TAG, "Retour au paquet de définitions précédent (emplacement %d)", target);
  return getDefs(req);
}

// /api/v1/ebus/list : messages par pages de 40, curseur « more ».
esp_err_t getList(httpd_req_t* req) {
  constexpr int kPage = 40;
  const int from = queryInt(req, "from", 0);
  if (from < 0) return reply(req, "400 Bad Request", "{\"error\":\"from\"}");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char buf[256];
  observe::JsonOut out(buf, sizeof buf, &sinkHttp, req);
  out.open('{').key("files").open('[');
  uint16_t nc = 0, nm = 0;
  {
    Guard g;
    if (s_bundle.valid()) {
      nc = s_bundle.circuitCount();
      nm = s_bundle.messageCount();
    }
  }
  for (uint16_t c = 0; c < nc && out.ok(); ++c) {
    char name[64];
    {
      Guard g;
      snprintf(name, sizeof name, "%s", s_bundle.circuitName(c));
    }
    out.open('{').key("name").str(name).key("file").str(name).close('}');
  }
  out.close(']').key("messages").open('[');
  int i = from;
  for (int k = 0; i < nm && k < kPage && out.ok(); ++i, ++k) {
    Mem m{s_out, sizeof s_out, 0};
    observe::JsonOut j(s_chunk, sizeof s_chunk, &sinkMem, &m);
    {
      Guard g;
      if (!s_bundle.valid() || i >= s_bundle.messageCount()) break;
      const defs::MsgView mv = s_bundle.message(static_cast<uint16_t>(i));
      j.open('{').key("f").num(static_cast<uint32_t>(mv.circuit_index));
      j.key("e").num(static_cast<uint32_t>(mv.index_in_circuit));
      j.key("circuit").str(mv.circuit).key("name").str(mv.name);
      j.key("write").boolean(mv.flags & defs::kMsgWrite);
      j.key("passive").boolean(mv.flags & defs::kMsgPassive).close('}');
      j.flush();
    }
    if (j.ok()) out.item().value(m.buf, m.len);
  }
  out.close(']');
  if (i < nm) out.key("more").num(i);
  out.close('}');
  out.flush();
  if (!out.ok()) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

esp_err_t answerMessage(httpd_req_t* req, int idx, int from) {
  if (from < 0) return reply(req, "400 Bad Request", "{\"error\":\"from\"}");
  if (idx < 0) return reply(req, "404 Not Found", "{\"error\":\"not_found\"}");
  // En ecoute seule, from=2 (lecture forcee) repond aussi depuis le cache :
  // la valeur est celle vue passer sur le bus, son age est dans « cached ».
  Mem m{s_out, sizeof s_out, 0};
  observe::JsonOut j(s_chunk, sizeof s_chunk, &sinkMem, &m);
  {
    Guard g;
    if (!s_bundle.valid() || idx >= s_bundle.messageCount())
      return reply(req, "404 Not Found", "{\"error\":\"not_found\"}");
    writeMessage(j, static_cast<uint16_t>(idx), true, nowMs());
    j.flush();
  }
  return sendMem(req, m, j.ok());
}

// Corps JSON court : lit l'entier associe a une cle (« "f": 3 »).
bool bodyInt(const char* body, const char* key, int& out) {
  char pat[16];
  snprintf(pat, sizeof pat, "\"%s\"", key);
  const char* p = std::strstr(body, pat);
  if (!p) return false;
  p = std::strchr(p + std::strlen(pat), ':');
  if (!p) return false;
  char* end = nullptr;
  errno = 0;
  const long v = strtol(p + 1, &end, 10);
  if (end == p + 1 || errno != 0 || v < 0 || v > 65535) return false;
  while (*end == ' ') ++end;
  if (*end != ',' && *end != '}') return false;
  out = static_cast<int>(v);
  return true;
}

esp_err_t putGetByIndex(httpd_req_t* req) {
  char body[128] = {};
  if (req->content_len >= sizeof body)
    return reply(req, "413 Payload Too Large", "{\"error\":\"size\"}");
  int got = 0;
  while (got < static_cast<int>(req->content_len)) {
    const int r = httpd_req_recv(req, body + got, req->content_len - got);
    if (r <= 0) return reply(req, "400 Bad Request", "{\"error\":\"transfer\"}");
    got += r;
  }
  int f = -1, e = -1;
  if (!bodyInt(body, "f", f) || !bodyInt(body, "e", e))
    return reply(req, "400 Bad Request", "{\"error\":\"f_e\"}");
  int idx = -1;
  {
    Guard g;
    if (s_bundle.valid() && f >= 0 && f < s_bundle.circuitCount() && e >= 0 &&
        e < s_bundle.circuitSize(static_cast<uint16_t>(f)))
      idx = s_bundle.circuitFirst(static_cast<uint16_t>(f)) + e;
  }
  return answerMessage(req, idx, queryInt(req, "from", 1));
}

// /api/v1/ebus/<circuit>/<name>/get|set
esp_err_t ebusByName(httpd_req_t* req) {
  const char* uri = req->uri + std::strlen("/api/v1/ebus/");
  char parts[3][56] = {};
  int n = 0;
  const char* p = uri;
  while (*p && *p != '?' && n < 3) {
    size_t k = 0;
    while (*p && *p != '/' && *p != '?') {
      if (k == sizeof parts[0] - 1) return reply(req, "414 URI Too Long", "{\"error\":\"path\"}");
      parts[n][k++] = *p++;
    }
    if (k == 0) return reply(req, "404 Not Found", "{\"error\":\"path\"}");
    ++n;
    if (*p == '/') ++p;
  }
  if (n != 3 || (*p != 0 && *p != '?')) return reply(req, "404 Not Found", "{\"error\":\"path\"}");
  const bool set = std::strcmp(parts[2], "set") == 0;
  if (!set && std::strcmp(parts[2], "get") != 0)
    return reply(req, "404 Not Found", "{\"error\":\"path\"}");
  if (set) {
    if (kListenOnly)
      return reply(req, "409 Conflict", "{\"error\":\"listen_only\",\"detail\":\"ecriture sur le bus impossible en ecoute seule\"}");
    return reply(req, "501 Not Implemented", "{\"error\":\"not_implemented\"}");
  }
  int idx;
  {
    Guard g;
    idx = s_bundle.find(parts[0], parts[1], false);
  }
  return answerMessage(req, idx, queryInt(req, "from", 1));
}

// /api/v1/values?from=N : messages vus (cache), decodes, par pages de 10.
esp_err_t getValues(httpd_req_t* req) {
  constexpr int kPage = 10;
  const int from = queryInt(req, "from", 0);
  if (from < 0) return reply(req, "400 Bad Request", "{\"error\":\"from\"}");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char buf[256];
  observe::JsonOut out(buf, sizeof buf, &sinkHttp, req);
  out.open('{').key("now_ms").num(nowMs()).key("messages").open('[');
  uint16_t nm = 0;
  {
    Guard g;
    if (s_bundle.valid()) nm = s_bundle.messageCount();
  }
  int i = from, sent = 0;
  for (; i < nm && sent < kPage && out.ok(); ++i) {
    Mem m{s_out, sizeof s_out, 0};
    observe::JsonOut j(s_chunk, sizeof s_chunk, &sinkMem, &m);
    {
      Guard g;
      defs::CacheEntry e;
      if (!s_bundle.valid() || i >= s_bundle.messageCount() ||
          !s_cache.get(static_cast<uint16_t>(i), e))
        continue;
      writeMessage(j, static_cast<uint16_t>(i), false, nowMs());
      j.flush();
    }
    if (j.ok()) {
      out.item().value(m.buf, m.len);
      ++sent;
    }
  }
  out.close(']');
  if (i < nm) out.key("more").num(i);
  out.close('}');
  out.flush();
  if (!out.ok()) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

}  // namespace

void defsInit() {
  s_mtx = xSemaphoreCreateMutexStatic(&s_mtx_buf);
  s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY,
                                    "storage");
  if (s_part == nullptr || s_part->size < 2 * kSlotSize) {
    ESP_LOGE(TAG, "Partition « storage » absente ou trop petite : pas de définitions");
    s_part = nullptr;
    return;
  }
  const int want = loadSlot();
  Guard g;
  defs::Error e = defs::Error::too_short;
  if (want >= 0) e = mapSlot(want);
  if (e != defs::Error::ok && want >= 0) {
    ESP_LOGW(TAG, "Paquet de l'emplacement %d invalide (%s) : essai de l'autre", want,
             defs::toString(e));
    e = mapSlot(want == 0 ? 1 : 0);
    if (e == defs::Error::ok) s_persisted = saveSlot(s_slot);
  }
  if (e == defs::Error::ok)
    ESP_LOGI(TAG, "Définitions chargées : %u messages, %u circuits (emplacement %d, %u octets)",
             s_bundle.messageCount(), s_bundle.circuitCount(), s_slot,
             static_cast<unsigned>(s_bundle.size()));
  else
    ESP_LOGW(TAG, "Aucun paquet de définitions : télégrammes visibles en hexadécimal seulement (page Fichiers pour en charger un)");
}

void defsObserve(const uint8_t* master, size_t mlen, const uint8_t* slave,
                 size_t slen, uint64_t now) {
  if (s_mtx == nullptr) return;
  // Attente bornee : le verrou n'est tenu que le temps de decoder un message
  // (~1 ms) ; les evenements du bus attendent dans leur file entre-temps.
  Guard g(pdMS_TO_TICKS(20));
  if (!g.ok) {
    ++s_skipped;
    return;
  }
  if (!s_bundle.valid()) return;
  uint16_t found[4];
  const size_t n = s_bundle.match(master, mlen, found, 4);
  if (n == 0) {
    ++s_unmatched;
    return;
  }
  for (size_t i = 0; i < n && i < 4; ++i) {
    const defs::MsgView m = s_bundle.message(found[i]);
    s_cache.update(found[i], m.id_len - 2u, master, mlen, slave, slen, now);
  }
}

uint32_t defsSeq() {
  Guard g;
  return s_cache.seq();
}

bool defsPushNext(observe::JsonOut& j, size_t& cursor, uint32_t since, bool full,
                  bool (*accept)(const char*, const char*), uint32_t& seq_max,
                  uint64_t now) {
  Guard g;
  if (!s_bundle.valid()) return false;
  for (; cursor < s_cache.used(); ++cursor) {
    const defs::CacheEntry& e = s_cache.at(cursor);
    if (!full && e.seq <= since) continue;
    const defs::MsgView m = s_bundle.message(e.msg);
    if (accept && !accept(m.circuit, m.name)) continue;
    const uint8_t n = loadFields(m);
    decodeAll(m, n, e);
    char qq[3];
    hexStr(qq, &e.qq, 1);
    j.open('{').key("c").str(m.circuit).key("n").str(m.name);
    j.key("age").num((now > e.last_ms ? now - e.last_ms : 0) / 1000).key("qq").str(qq);
    // [nom, valeur] des champs visibles, dans l'ordre (jeebusd en tire ses
    // identifiants « Message::rang::nom »).
    j.key("f").open('[');
    for (uint8_t k = 0; k < n; ++k) {
      if (s_ign[k]) continue;
      j.open('[').str(s_names[k]).item();
      if (s_valid[k]) putValue(j, s_dec[k]);
      else j.null();
      j.close(']');
    }
    j.close(']').close('}');
    if (e.seq > seq_max) seq_max = e.seq;
    ++cursor;
    return true;
  }
  return false;
}

void defsRegister(httpd_handle_t server) {
  const httpd_uri_t uris[] = {
      {.uri = "/api/v1/defs", .method = HTTP_GET, .handler = &getDefs, .user_ctx = nullptr},
      {.uri = "/api/v1/defs", .method = HTTP_PUT, .handler = &putDefs, .user_ctx = nullptr},
      {.uri = "/api/v1/defs/rollback", .method = HTTP_POST, .handler = &postRollback,
       .user_ctx = nullptr},
      {.uri = "/api/v1/ebus/list", .method = HTTP_GET, .handler = &getList, .user_ctx = nullptr},
      {.uri = "/api/v1/ebus/get", .method = HTTP_PUT, .handler = &putGetByIndex,
       .user_ctx = nullptr},
      {.uri = "/api/v1/values", .method = HTTP_GET, .handler = &getValues, .user_ctx = nullptr},
      {.uri = "/api/v1/ebus/*", .method = HTTP_GET, .handler = &ebusByName, .user_ctx = nullptr},
      {.uri = "/api/v1/ebus/*", .method = HTTP_PUT, .handler = &ebusByName, .user_ctx = nullptr},
  };
  for (const auto& u : uris) httpRegister(server, u);
}

}  // namespace app
