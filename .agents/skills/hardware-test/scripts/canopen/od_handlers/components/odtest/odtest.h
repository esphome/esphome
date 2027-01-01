#pragma once
// Test-only OD handlers for the esphome#23440 bench test: logging, error-returning, plain and domain objects.
#include "esphome/core/component.h"
#include "esphome/components/canopen/canopen.h"
#include "esphome/components/canopen/od_handler.h"

namespace esphome::odtest {

using canopen::OdObject;
using canopen::OdResult;
using canopen::OdStream;

// logs every call, default storage access
struct LogObj : OdObject {
  explicit LogObj(const char *n) : name(n) {}
  const char *name;
  uint32_t reads{0}, writes{0};
  OdResult od_read(OdStream s, void *buf, size_t count, size_t *done);
  OdResult od_write(OdStream s, const void *buf, size_t count, size_t *done);
};

// returns error results: write 2000+ VALUE_HIGH, 13 HARDWARE, 14 INVALID_VALUE; a write of 21 / 22 arms the next read
// to fail with HARDWARE / DATA_TRANSFER
struct ErrObj : OdObject {
  uint32_t reads{0}, writes{0};
  OdResult next_read{OdResult::OD_RESULT_OK};
  OdResult od_read(OdStream s, void *buf, size_t count, size_t *done);
  OdResult od_write(OdStream s, const void *buf, size_t count, size_t *done);
};

// no overrides: OdObject's defaults
struct PlainObj : OdObject {};

// domain without storage: reads generate read_size bytes (i * 7 + 3), writes are summed
struct DomObj : OdObject {
  uint32_t reads{0}, writes{0}, w_total{0}, w_sum{0}, w_last_size{0};
  size_t read_size{300};
  OdResult od_read(OdStream s, void *buf, size_t count, size_t *done);
  OdResult od_write(OdStream s, const void *buf, size_t count, size_t *done);
};

class OdTest : public Component {
 public:
  OdTest(canopen::CANopenComponent *hub, bool full, uint32_t v2100, int bad)
      : hub_(hub), full_(full), v2100_(v2100), bad_(bad) {}
  void setup() override;
  // above the hub (HARDWARE - 1): entries go in before its setup()
  float get_setup_priority() const override { return setup_priority::HARDWARE - 0.5f; }

 protected:
  void local_checks_();
  void check_(const char *name, bool ok, int got, int exp);
  static void on_trigger_(void *ctx, uint32_t can_id, const uint8_t *data, uint8_t len);

  canopen::CANopenComponent *hub_;
  bool full_;
  uint32_t v2100_;
  int bad_;
  uint32_t v2109_{0x09090909};
  LogObj h2109_{"2109"};
  uint32_t v2102_{0}, v2103_{0x5A5A0003}, v2104_{0x44440000}, v2106_{0}, v_late_{0};
  uint8_t b2101_[120]{}, b2108_[120]{};
  uint8_t rec_highest_{2};
  uint16_t rec1_{0}, rec2_{0};
  LogObj h2100_{"2100"}, h2101_{"2101"}, h2103_{"2103"}, h2106_{"2106"}, h2107_{"2107"};
  ErrObj h2102_;
  PlainObj h2104_, h2108_;
  DomObj h2105_;
  LogObj h_late_{"late"};
  uint32_t pass_{0}, fail_{0};
  canopen::FrameListener fl_{0x7E3, 0x7FF, &OdTest::on_trigger_, this};
};

}  // namespace esphome::odtest
