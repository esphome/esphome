#pragma once

#ifdef USE_ESP32_VARIANT_ESP32P4

#include <driver/sdmmc_host.h>
#include <sdmmc_cmd.h>

#include "esphome/components/storage/block_device.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

namespace esphome::sd_mmc {

/** An SD card on the SDMMC controller, with one or four data lines.
 *
 * The controller has two slots and runs one transfer at a time. The other slot can hold a Wi-Fi co-processor
 * (esp32_hosted), so the slot of the card stays registered once it is set up, also without a card, and the controller
 * is never shut down.
 */
class SdMmc final : public storage::BlockDevice, public Component {
 public:
  SdMmc(uint8_t bus_width, uint32_t max_freq_khz) : max_freq_khz_(max_freq_khz), bus_width_(bus_width) {}

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  void set_card_detect_pin(GPIOPin *pin) { this->card_detect_pin_ = pin; }
  /// Set the pin that switches the supply of the card. The card is then powered off and on again after a boot and after
  /// an error, which gets it out of any state, such as the SPI mode another firmware left it in.
  void set_power_pin(GPIOPin *pin) { this->power_pin_ = pin; }

 protected:
  static constexpr uint32_t CHECK_INTERVAL_ID = 0;
  static constexpr uint32_t POWER_TIMEOUT_ID = 1;

  storage::StorageError device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) override;
  storage::StorageError device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) override;
  storage::StorageError device_sync() override;

  void start_checks_();
  bool start_slot_();
  void check_card_();
  void init_card_();
  void drop_card_();
  void power_off_();
  void switch_power_off_();
  void power_on_();
  bool probe_();
  bool card_present_();
  template<typename F> storage::StorageError transfer_(uint32_t sector, uint32_t count, const char *what, F f);
  storage::StorageError fail_(storage::StorageError error);
  void set_warning_(bool warning);
  void apply_warning_();
  uint8_t data_pin_count_() const { return this->bus_width_ == 4 ? 5 : 2; }

  sdmmc_card_t card_{};
  GPIOPin *card_detect_pin_{nullptr};
  GPIOPin *power_pin_{nullptr};
  uint8_t *bounce_{nullptr};  // For buffers the controller cannot reach or that are not aligned to a cache line
  uint32_t max_freq_khz_;
  uint32_t powered_off_at_{0};
  uint32_t last_transfer_{0};
  uint8_t bus_width_;
  bool init_warned_{false};
  bool powered_{true};
  bool slot_ready_{false};
  bool warning_{false};
};

}  // namespace esphome::sd_mmc

#endif  // USE_ESP32_VARIANT_ESP32P4
