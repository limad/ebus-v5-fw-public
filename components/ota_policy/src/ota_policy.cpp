// SPDX-License-Identifier: GPL-3.0-or-later
#include "ota_policy/ota_policy.hpp"

#include <cstring>

namespace ota {
namespace {

constexpr size_t kField = 32;  // taille des champs de esp_app_desc_t

size_t boundedLen(const char* s) {
  size_t n = 0;
  while (n < kField && s[n] != '\0') ++n;
  return n;
}

}  // namespace

const char* verdictName(Verdict v) {
  switch (v) {
    case Verdict::ok: return "ok";
    case Verdict::wrong_project: return "wrong_project";
    case Verdict::listen_only_required: return "listen_only_required";
  }
  return "?";
}

bool isListenOnlyVersion(const char* version) {
  const size_t n = boundedLen(version);
  const size_t s = std::strlen(kListenOnlySuffix);
  return n >= s && std::memcmp(version + n - s, kListenOnlySuffix, s) == 0;
}

Verdict check(const char* project, const char* version, bool running_listen_only) {
  const size_t n = boundedLen(project);
  if (n != std::strlen(kProject) || std::memcmp(project, kProject, n) != 0)
    return Verdict::wrong_project;
  if (running_listen_only && !isListenOnlyVersion(version))
    return Verdict::listen_only_required;
  return Verdict::ok;
}

bool tokenEquals(const char* a, size_t alen, const char* b, size_t blen) {
  unsigned diff = alen == blen ? 0u : 1u;
  const size_t n = alen < blen ? alen : blen;
  for (size_t i = 0; i < n; ++i)
    diff |= static_cast<unsigned>(static_cast<uint8_t>(a[i]) ^ static_cast<uint8_t>(b[i]));
  return diff == 0 && alen > 0;
}

Boot pendingImage(uint64_t uptime_ms, bool bus_ok, bool wifi_ok) {
  if (uptime_ms >= kValidateAfterMs && bus_ok && wifi_ok) return Boot::validate;
  if (uptime_ms >= kRollbackAfterMs) return Boot::rollback;
  return Boot::wait;
}

}  // namespace ota
