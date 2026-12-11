#pragma once
// Test-only writable domain (esphome#23830): stalls on every Nth od_write chunk and logs an SRVDL line per
// transfer with the byte count and CRC32 of what arrived.
#include "esphome/components/canopen/canopen.h"
#include "esphome/components/canopen/od_handler.h"
#include "esphome/core/component.h"

namespace esphome::slow_domain {

class SlowDomain final : public Component, public canopen::OdObject {
 public:
  SlowDomain(uint16_t index, uint32_t stall_every, uint32_t stall_ms)
      : stall_every_(stall_every), stall_ms_(stall_ms), index_(index) {}
  void set_canopen(canopen::CANopenComponent *hub) {
    hub->get_od().add_var(this->index_, canopen::OD_WRITE, nullptr, 0);
    hub->get_od().set_object(this->index_, this);
  }
  canopen::OdResult od_write(canopen::OdStream stream, const void *buf, size_t count, size_t *done);

 protected:
  uint32_t stall_every_;
  uint32_t stall_ms_;
  uint32_t chunks_{0};
  uint32_t xfer_chunks_{0};
  uint32_t stalls_{0};
  uint32_t bytes_{0};
  uint32_t crc_{0};
  uint32_t t0_{0};
  uint16_t index_;
};

}  // namespace esphome::slow_domain
