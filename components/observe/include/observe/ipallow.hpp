// SPDX-License-Identifier: GPL-3.0-or-later
// Liste d'adresses IPv4 autorisees a joindre l'API et l'IHM, sous la forme
// « 192.168.1.0/24, 192.168.1.89 » (4 entrees au plus). Liste vide : tout
// est autorise. Adresses en ordre reseau converti en entier (a.b.c.d ->
// a<<24 | b<<16 | c<<8 | d).
#pragma once

#include <cstddef>
#include <cstdint>

namespace observe {

inline constexpr size_t kIpAllowMax = 4;

struct IpNet {
  uint32_t addr = 0;
  uint32_t mask = 0;
};

class IpAllow {
 public:
  // Analyse la liste ; faux (liste inchangee) si une entree est invalide ou
  // s'il y en a trop. Blancs ignores, separateurs « , » ou « ; ».
  bool parse(const char* text);
  bool allows(uint32_t ip) const;
  bool empty() const { return n_ == 0; }
  size_t size() const { return n_; }
  const IpNet& at(size_t i) const { return net_[i]; }
  // Forme canonique (« 192.168.1.0/24,192.168.1.89 ») ; tronquee si cap est
  // trop petit, toujours terminee par un zero.
  void format(char* out, size_t cap) const;

 private:
  IpNet net_[kIpAllowMax] = {};
  size_t n_ = 0;
};

// « a.b.c.d » strict (0 a 255, sans zeros de tete superflus) ; faux sinon.
bool parseIpv4(const char* s, size_t len, uint32_t& out);

}  // namespace observe
