#pragma once
// Test only (esphome#23338 A/B): send hand-built climate frames through the transmitter to the shared receiver.
#include "esphome/components/remote_transmitter/remote_transmitter.h"
namespace inj {
using esphome::remote_transmitter::RemoteTransmitterComponent;
// Toshiba generic F2 0D frame, sent twice with the generic timings, MSB first
inline void toshiba(RemoteTransmitterComponent *tx, uint8_t mode_fan, uint8_t temp_c) {
  uint8_t m[9] = {0xF2, 0x0D, 0x03, 0xFC, 0x01, (uint8_t) ((temp_c - 17) << 4), mode_fan, 0x00, 0};
  m[8] = m[4] ^ m[5] ^ m[6] ^ m[7];
  auto call = tx->transmit();
  auto *d = call.get_data();
  d->set_carrier_frequency(38000);
  for (int copy = 0; copy < 2; copy++) {
    d->item(4380, 4370);
    for (uint8_t b : m)
      for (int bit = 7; bit >= 0; bit--)
        d->item(540, (b >> bit) & 1 ? 1620 : 540);
    d->mark(540);
    d->space(5480);
  }
  call.perform();
}
// Islandaire 14 byte frame, LSB first
inline void islandaire(RemoteTransmitterComponent *tx, uint8_t power, uint8_t mode, uint8_t temp_f, uint8_t fan) {
  uint8_t m[14] = {0x22, 0x22, 0x22, 0x22, 0x22, power, mode, temp_f, fan, 0, 0, 0, 0, 0};
  for (int i = 0; i < 13; i++)
    m[13] += m[i];
  auto call = tx->transmit();
  auto *d = call.get_data();
  d->set_carrier_frequency(38000);
  d->item(3608, 1520);
  for (uint8_t b : m)
    for (int bit = 0; bit < 8; bit++)
      d->item(560, (b >> bit) & 1 ? 1208 : 408);
  d->mark(560);
  call.perform();
}
}  // namespace inj
