#pragma once

#include <cstdint>

#include "esphome/core/helpers.h"

namespace esphome::esp32_ble {

// Connection handles stop here; a pending link holds 0xFFFF until it connects
static constexpr uint16_t MAX_CONNECTION_HANDLE = 0x0EFF;
// No link has this handle
static constexpr uint16_t NO_LINK_HANDLE = 0xFFFE;
// Unknown Connection Identifier: the connect was cancelled, by the app or by the host connect timeout
static constexpr uint8_t CONNECT_CANCELLED_STATUS = 0x02;

/// For a failed LE Connection Complete event (status, then the little-endian handle), replace a connection handle a
/// live link holds with one no link has. A pending link's 0xFFFF is left alone, so Bluedroid still cleans it up.
/// After a cancel the handle is always replaced: Bluedroid already released that link, and 0xFFFF would match the
/// next waiting open, which then never completes (esp-idf#19777).
template<typename IsLinkHandle>
inline void clear_failed_connection_handle(uint8_t *p, uint16_t evt_len, IsLinkHandle is_link_handle) {
  if (evt_len < 3 || p[0] == 0) {
    return;
  }
  const uint16_t handle = encode_uint16(p[2], p[1]);
  if (p[0] == CONNECT_CANCELLED_STATUS || (handle <= MAX_CONNECTION_HANDLE && is_link_handle(handle))) {
    put_le16(p + 1, NO_LINK_HANDLE);
  }
}

}  // namespace esphome::esp32_ble
