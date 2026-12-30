#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/one_wire/one_wire.h"

namespace esphome::dallas_temp {

enum class EepromState : uint8_t {
  EEPROM_STATE_IDLE,     ///< Nothing to store
  EEPROM_STATE_PENDING,  ///< The resolution was written, but not copied to the EEPROM yet
  EEPROM_STATE_BUSY,     ///< Copied; the next conversion waits until the copy is done
  EEPROM_STATE_DONE,     ///< Copied and finished
};

class DallasTemperatureSensor final : public PollingComponent, public sensor::Sensor, public one_wire::OneWireDevice {
 public:
  void setup() override;
  void update() override;
  void dump_config() override;

  /// Set the resolution for this sensor.
  void set_resolution(uint8_t resolution) { this->resolution_ = resolution; }

 protected:
  uint8_t resolution_;
  /// Copying the resolution to the EEPROM, which is done at most once per boot.
  EepromState eeprom_state_{EepromState::EEPROM_STATE_IDLE};
  bool configured_ : 1 {false};
  bool updating_ : 1 {false};  ///< From update() until the conversion is read, also stops an automation from recursing
  bool resolution_refused_ : 1 {false};  ///< A write did not change the resolution, the next time it is given up
  /// -1: not queried yet, 0: external supply, 1: parasite powered
  int8_t parasite_powered_{-1};
  bool retry_scheduled_ : 1 {false};
  bool copy_spu_active_ : 1 {false};  ///< Strong pull-up and bus reservation are held for Copy Scratchpad
  /// After a conversion with the strong pull-up, give waiting sensors time to take the bus before this sensor
  /// reserves it again. Kept as the end time and a flag so the unsigned elapsed time stays correct across wrap.
  uint32_t strong_pullup_ended_ms_{0};
  bool strong_pullup_cooldown_ : 1 {false};
  uint8_t scratch_pad_[9] = {0};

  /// Get the number of milliseconds we have to wait for the conversion phase.
  uint16_t millis_to_wait_for_conversion_() const;
  /// The DS18S20 has a fixed resolution and its own temperature format.
  bool is_ds18s20_() const;
  /// Get the resolution from the scratch pad that was read last.
  uint8_t sensor_resolution_() const;
  /// Set the resolution, as soon as the sensor answers and again if it was lost. Returns false to try again.
  bool configure_();
  /// Ask the sensor whether it is parasite powered (Read Power Supply, 0xB4). Returns false when the bus reset fails.
  bool read_power_supply_(bool &parasite);
  /// Try this update again shortly (the bus was reserved by another conversion or EEPROM copy).
  void schedule_retry_(uint32_t delay_ms);
  /// Publish NAN for an update that cannot start. The flag is cleared after, so an automation cannot recurse.
  void abort_update_();
  void start_conversion_();
  /// Send Copy Scratchpad; a parasite-powered sensor holds the strong pull-up and the bus until the copy is done.
  bool store_resolution_();
  /// Finish the EEPROM copy: switch off the strong pull-up used for it and release the reservation.
  void finish_copy_();
  /// Wait for the EEPROM copy to finish without touching the bus, then run update() again.
  void wait_for_copy_();
  /// Read the scratch pad once the conversion is done; waits while another sensor holds the bus.
  void complete_conversion_(bool need_strong_pullup);
  /// Read the scratch pad and check its checksum.
  bool read_scratch_pad_();
  bool check_scratch_pad_();
  float get_temp_c_();
};

}  // namespace esphome::dallas_temp
