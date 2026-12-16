#pragma once

#include "esphome/core/helpers.h"

#include <cstddef>
#include <cstdint>

namespace esphome::uart_ssh {

static constexpr size_t AUTHORIZED_KEY_LEN_SIZE = 4;

/// Whether blob is one of keys, consecutive SSH strings. Every key is compared in constant time,
/// so the time taken does not show which key matched or how much of it did.
inline bool is_authorized_key(const uint8_t *keys, size_t keys_len, const uint8_t *blob, size_t blob_len) {
  bool found = false;
  size_t offset = 0;
  while (keys_len - offset >= AUTHORIZED_KEY_LEN_SIZE) {
    const uint8_t *prefix = keys + offset;
    size_t len = encode_uint32(prefix[0], prefix[1], prefix[2], prefix[3]);
    offset += AUTHORIZED_KEY_LEN_SIZE;
    if (len > keys_len - offset) {
      break;
    }
    if (len == blob_len && constant_time_equals(keys + offset, blob, len)) {
      found = true;
    }
    offset += len;
  }
  return found;
}

}  // namespace esphome::uart_ssh
