// SPDX-License-Identifier: GPL-3.0-or-later
// SHA-256 (FIPS 180-4), sans dependance : meme code sur PC et sur l'ESP32.
#pragma once

#include <cstddef>
#include <cstdint>

namespace defs {

class Sha256 {
 public:
  Sha256();
  void update(const uint8_t* data, size_t len);
  void finish(uint8_t out[32]);

 private:
  void block(const uint8_t* p);
  uint32_t h_[8];
  uint8_t buf_[64];
  size_t buf_len_ = 0;
  uint64_t total_ = 0;
};

void sha256(const uint8_t* data, size_t len, uint8_t out[32]);

}  // namespace defs
