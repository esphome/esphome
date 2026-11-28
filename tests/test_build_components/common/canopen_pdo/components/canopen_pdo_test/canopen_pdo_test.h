#pragma once

#include "esphome/components/canopen/canopen.h"
#include "esphome/core/component.h"

// A PDO user for the build tests: OD entries, one TPDO and one RPDO, configured before the hub's setup(), and a
// periodic request_tpdo(). With storage (the default), canopen.enable_pdo(storage=True) also builds the parameter
// storage.
namespace esphome::canopen_pdo_test {

// stores a received command, then logs it
struct Command : canopen::OdObject {
  canopen::OdResult od_write(canopen::OdStream stream, const void *buf, size_t count, size_t *done);
};

class CANopenPdoTest : public Component {
 public:
  explicit CANopenPdoTest(canopen::CANopenComponent *hub) : hub_(hub) {}

  // before the hub's setup() (setup_priority::HARDWARE - 1)
  float get_setup_priority() const override { return setup_priority::HARDWARE - 0.5f; }
  void setup() override;

 protected:
  canopen::CANopenComponent *hub_;
  uint16_t state_{0};
  uint8_t command_{0};
  canopen::OdObject state_handler_;
  Command command_handler_;
};

}  // namespace esphome::canopen_pdo_test
