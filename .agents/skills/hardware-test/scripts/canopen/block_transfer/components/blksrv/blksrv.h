#pragma once
// Test-only SDO server objects for the esphome#23502 block transfer bench test.
#include "esphome/core/component.h"
#include "esphome/components/canopen/canopen.h"
#include "esphome/components/canopen/od_handler.h"

namespace esphome::blksrv {

using canopen::OdObject;
using canopen::OdResult;
using canopen::OdStream;

// download pattern (client and server agree)
inline uint8_t dl_pat(uint32_t i) { return static_cast<uint8_t>((i * 13u) ^ (i >> 8) ^ 0x5Au); }
// upload pattern
inline uint8_t ul_pat(uint32_t i) { return static_cast<uint8_t>((i * 7u + 3u) ^ (i >> 8)); }

struct Sink : OdObject {
  uint32_t n{0}, bad{0}, chunks{0}, done_count{0}, starts{0};
  int32_t first_bad{-1};
  uint16_t crc{0};
  uint32_t t0{0};
  OdResult od_write(OdStream s, const void *buf, size_t count, size_t *done);
};

struct Source : OdObject {
  uint32_t *size_ptr{nullptr};
  uint32_t size{0}, chunks{0}, done_count{0};
  OdResult od_read(OdStream s, void *buf, size_t count, size_t *done);
};

class BlkSrv : public Component {
 public:
  explicit BlkSrv(canopen::CANopenComponent *hub) : hub_(hub) {}
  void setup() override;
  void set_listen(canopen::CANopenComponent *other) { this->listen_ = other; }
  // entries go in before the hub's setup (HARDWARE - 1)
  float get_setup_priority() const override { return setup_priority::HARDWARE - 0.5f; }

 protected:
  static void on_pdo_(void *ctx, uint32_t can_id, const uint8_t *data, uint8_t len);
  static void on_hb_(void *ctx, uint32_t can_id, const uint8_t *data, uint8_t len);
  void log_stim_();

  canopen::CANopenComponent *hub_;
  canopen::CANopenComponent *listen_{nullptr};
  canopen::FrameListener fl_{0x1B0, 0x7FF, &BlkSrv::on_pdo_, this};
  canopen::FrameListener fl_hb_{0x730, 0x7FF, &BlkSrv::on_hb_, this};
  uint32_t pdo_rx_{0}, pdo_gaps_{0}, pdo_lost_{0}, pdo_last_{0}, hb_rx_{0};
  bool pdo_seen_{false};
  Sink sink_;
  Source src_;
  uint32_t ul_size_{1000};
};

}  // namespace esphome::blksrv
