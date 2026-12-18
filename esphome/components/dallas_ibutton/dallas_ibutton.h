#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/components/one_wire/one_wire_bus.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include <string>

namespace esphome::dallas_ibutton {

/// How the 64-bit ROM ID of an iButton is written as text.
enum class IdFormat : uint8_t {
  /// All 8 bytes in the order they come off the bus: family code first, CRC last.
  ID_FORMAT_FAMILY_FIRST,
  /// All 8 bytes as printed on the iButton case: CRC first, family code last.
  ID_FORMAT_CRC_FIRST,
  /// Only the 6-byte serial number, as printed on the iButton case.
  ID_FORMAT_SERIAL_NUMBER,
};

class DallasIbuttonComponent final : public text_sensor::TextSensor, public PollingComponent {
 public:
  DallasIbuttonComponent(one_wire::OneWireBus *bus, uint32_t reset_value_after, IdFormat id_format)
      : bus_(bus), reset_value_after_(reset_value_after), id_format_(id_format) {}

  void setup() override;
  void update() override;
  void dump_config() override;

#ifdef DALLAS_IBUTTON_ON_IBUTTON_COUNT
  void add_on_ibutton_automation(Automation<std::string> *automation) { this->ibutton_automations_.add(automation); }
#endif
#ifdef DALLAS_IBUTTON_ON_IBUTTON_REMOVED_COUNT
  void add_on_ibutton_removed_automation(Automation<std::string> *automation) {
    this->ibutton_removed_automations_.add(automation);
  }
#endif

 protected:
  /// Write the ID of `address` to `buffer` (at least 17 bytes) in the configured format.
  void format_id_(uint64_t address, char *buffer) const;
  void clear_();
  void trigger_removed_(uint64_t address);

  /// ROM ID of the iButton currently on the reader, 0 when there is none.
  uint64_t last_address_{0};
  one_wire::OneWireBus *bus_;
#ifdef DALLAS_IBUTTON_ON_IBUTTON_COUNT
  AutomationList<DALLAS_IBUTTON_ON_IBUTTON_COUNT, std::string> ibutton_automations_;
#endif
#ifdef DALLAS_IBUTTON_ON_IBUTTON_REMOVED_COUNT
  AutomationList<DALLAS_IBUTTON_ON_IBUTTON_REMOVED_COUNT, std::string> ibutton_removed_automations_;
#endif
  uint32_t reset_value_after_;
  IdFormat id_format_;
};

}  // namespace esphome::dallas_ibutton
