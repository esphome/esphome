#pragma once

#include "esphome/components/aes_ccm/aes_ccm.h"
#include "esphome/core/component.h"

namespace esphome::aes_ccm_test {

// Runs each function once at setup, so the build test compiles and links aes_ccm without Bluetooth
class AESCCMTest : public Component {
 public:
  void setup() override {
    uint8_t key[16]{};
    uint8_t block[16]{};
    aes_ccm::aes128_encrypt_block(key, block, block);
    uint8_t nonce[13]{};
    uint8_t data[8]{};
    uint8_t tag[4]{};
    aes_ccm::encrypt_and_tag(key, nonce, sizeof(nonce), nullptr, 0, data, sizeof(data), data, tag, sizeof(tag));
    this->tag_matched_ =
        aes_ccm::auth_decrypt(key, nonce, sizeof(nonce), nullptr, 0, data, sizeof(data), data, tag, sizeof(tag));
  }

 protected:
  bool tag_matched_{false};
};

}  // namespace esphome::aes_ccm_test
