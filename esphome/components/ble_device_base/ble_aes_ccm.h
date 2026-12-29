#pragma once

#include "esphome/components/aes_ccm/aes_ccm.h"
#include "esphome/core/helpers.h"

namespace esphome::ble_device_base {

// Remove before 2027.7.0
ESPDEPRECATED("Use aes_ccm::aes128_encrypt_block() instead. Removed in 2027.7.0", "2027.1.0")
inline void aes128_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
  aes_ccm::aes128_encrypt_block(key, in, out);
}

// Remove before 2027.7.0
ESPDEPRECATED("Use aes_ccm::auth_decrypt() instead. Removed in 2027.7.0", "2027.1.0")
inline bool aes_ccm_auth_decrypt(const uint8_t key[16], const uint8_t *nonce, size_t nonce_len, const uint8_t *aad,
                                 size_t aad_len, const uint8_t *ciphertext, size_t ct_len, uint8_t *plaintext,
                                 const uint8_t *tag, size_t tag_len) {
  return aes_ccm::auth_decrypt(key, nonce, nonce_len, aad, aad_len, ciphertext, ct_len, plaintext, tag, tag_len);
}

}  // namespace esphome::ble_device_base
