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
  uint8_t scratch_pad_[9] = {0};

  /// Get the number of milliseconds we have to wait for the conversion phase.
  uint16_t millis_to_wait_for_conversion_() const;
  /// The DS18S20 has a fixed resolution and its own temperature format.
  bool is_ds18s20_() const;
  /// Get the resolution from the scratch pad that was read last.
  uint8_t sensor_resolution_() const;
  /// Set the resolution, as soon as the sensor answers and again if it was lost. Returns false to try again.
  /// Uses the blocking calls, also from update(). That is rare: only when the sensor is not configured.
  bool configure_();
  /// Publish NAN for an update that cannot start. The flag is cleared after, so an automation cannot recurse.
  void abort_update_();
  void start_conversion_();
  /// Read the scratch pad with the blocking calls and check its checksum.
  bool read_scratch_pad_();
  bool check_scratch_pad_();
  float get_temp_c_();
  /// Log a warning naming this sensor, the step and the reason, set the status warning and return false
  /// unless the transaction ended with TRANSACTION_STATUS_OK.
  bool check_transaction_status_(one_wire::TransactionStatus status, bool conversion_step);
  /// Set the command and the read length of the next step and submit it. The transaction must not be pending.
  void submit_(const uint8_t *command, uint8_t read_len);
  void handle_transaction_done_(one_wire::TransactionStatus status);
  static void on_transaction_done(void *context, one_wire::TransactionStatus status);

  /// One transaction for both steps of a cycle: Convert T (read_len 0), then Read Scratch Pad.
  /// submit_() sets the address, the command and read_len while the transaction is not pending.
  /// The other fields never change.
  one_wire::Transaction transaction_{
      .read_data = this->scratch_pad_, .on_done = on_transaction_done, .context = this, .write_len = 1};
};

}  // namespace esphome::dallas_temp
