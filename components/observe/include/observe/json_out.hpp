// SPDX-License-Identifier: GPL-3.0-or-later
// Ecriture JSON dans un tampon fixe, videe par morceaux vers un puits
// (reponse HTTP decoupee). Aucune allocation.
#pragma once

#include <cstddef>
#include <cstdint>

namespace observe {

class JsonOut {
 public:
  // Puits : recoit chaque morceau ; retourne faux pour arreter (client parti).
  using Sink = bool (*)(void* ctx, const char* data, size_t len);

  JsonOut(char* buf, size_t cap, Sink sink, void* ctx)
      : buf_(buf), cap_(cap), sink_(sink), ctx_(ctx), ok_(buf && cap && sink) {}

  JsonOut& raw(const char* s);
  JsonOut& raw(const char* s, size_t n);
  JsonOut& str(const char* s);  // chaine JSON echappee, entre guillemets
  JsonOut& key(const char* k);  // "k": avec virgule si besoin
  JsonOut& num(uint64_t v);
  JsonOut& num(int64_t v);
  JsonOut& num(uint32_t v) { return num(static_cast<uint64_t>(v)); }
  JsonOut& num(int v) { return num(static_cast<int64_t>(v)); }
  JsonOut& boolean(bool v);
  JsonOut& null();
  // Valeur JSON deja formee (ex. metriques de la bibliotheque).
  JsonOut& value(const char* s, size_t n);
  JsonOut& hex(const uint8_t* data, size_t n);  // "0a1b..."
  JsonOut& open(char c);   // '{' ou '[' (avec virgule si besoin)
  JsonOut& close(char c);  // '}' ou ']'
  // Avant une valeur dans un tableau : virgule si ce n'est pas la premiere.
  JsonOut& item();

  bool flush();
  bool ok() const { return ok_; }

 private:
  void put(char c);
  char* buf_;
  size_t cap_;
  size_t len_ = 0;
  Sink sink_;
  void* ctx_;
  bool ok_;
  bool need_comma_ = false;
};

}  // namespace observe
