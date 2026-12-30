#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::aes_ccm {

// Software, because the platforms often lack CCM: the esp32 component turns it off in mbedTLS, and a LibreTiny SDK may
// keep its mbedTLS internal. For one short message it is also faster than PSA on the ESP32.

void aes128_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);

/// Returns true only if the tag matches; discard `plaintext` otherwise. A nonce that is not 7 to 13 bytes, or a tag
/// that is not 4 to 16 bytes and even, is rejected. `aad` may be null if `aad_len` is 0. `plaintext` may be the same
/// buffer as `ciphertext`, but must not overlap it in another way; `nonce` may overlap either. `aad` and `tag` must
/// not overlap `plaintext`, as they are read after it is written. Not checked: `ct_len` must be below 65536 and
/// `aad_len` below 65280.
bool auth_decrypt(const uint8_t key[16], const uint8_t *nonce, size_t nonce_len, const uint8_t *aad, size_t aad_len,
                  const uint8_t *ciphertext, size_t ct_len, uint8_t *plaintext, const uint8_t *tag, size_t tag_len);

/// Returns false if the nonce or the tag has a size that auth_decrypt() rejects. As there, `len` must be below 65536
/// and `aad_len` below 65280, which is not checked, and `ciphertext` may be the same buffer as `plaintext`, but must
/// not overlap it in another way. `tag` is written last, so it may overlap `plaintext` but not `ciphertext`. A nonce
/// must never be used twice with the same key.
bool encrypt_and_tag(const uint8_t key[16], const uint8_t *nonce, size_t nonce_len, const uint8_t *aad, size_t aad_len,
                     const uint8_t *plaintext, size_t len, uint8_t *ciphertext, uint8_t *tag, size_t tag_len);

}  // namespace esphome::aes_ccm
