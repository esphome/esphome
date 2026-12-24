#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>

#include "esphome/components/ble_device_base/ble_aes_ccm.h"

// The old names must keep working until they are removed. Remove before 2027.7.0.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

namespace esphome::ble_device_base::testing {

TEST(DeprecatedAesCcm, ForwardsDecryption) {
  // NIST SP 800-38C example 1
  const uint8_t key[16] = {0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47,
                           0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f};
  const uint8_t nonce[7] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16};
  const uint8_t aad[8] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
  const uint8_t ciphertext[4] = {0x71, 0x62, 0x01, 0x5b};
  const uint8_t tag[4] = {0x4d, 0xac, 0x25, 0x5d};
  uint8_t out[4] = {};
  EXPECT_TRUE(aes_ccm_auth_decrypt(key, nonce, sizeof(nonce), aad, sizeof(aad), ciphertext, sizeof(ciphertext), out,
                                   tag, sizeof(tag)));
  for (uint8_t i = 0; i < sizeof(out); i++)
    EXPECT_EQ(out[i], 0x20 + i);
}

TEST(DeprecatedAesCcm, ForwardsBlockEncryption) {
  const uint8_t key[16] = {1, 2, 3};
  const uint8_t in[16] = {4, 5, 6};
  uint8_t expected[16];
  uint8_t out[16] = {};
  aes_ccm::aes128_encrypt_block(key, in, expected);
  aes128_encrypt_block(key, in, out);
  EXPECT_EQ(0, memcmp(out, expected, sizeof(out)));
}

}  // namespace esphome::ble_device_base::testing

#pragma GCC diagnostic pop
