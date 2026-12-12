#pragma once

#include "esphome/components/spi/spi.h"
#include "esphome/components/storage/block_device.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

namespace esphome::nor_flash {

class NorFlashPartition;

/** A serial NOR flash chip on an SPI bus, driven with single line commands. The size comes from the JEDEC ID.
 * Each block is one 4 KiB sector, the smallest unit the chip erases.
 *
 * A program or erase returns once its last page or sector has started. The next call, or sync(), waits for it to
 * finish and reports a timeout of that write.
 */
class NorFlash : public storage::BlockDevice,
                 public Component,
                 public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW, spi::CLOCK_PHASE_LEADING,
                                       spi::DATA_RATE_8MHZ> {
 public:
  void setup() override;
  void dump_config() override;
  void on_shutdown() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  void set_wp_pin(GPIOPin *pin) { this->wp_pin_ = pin; }
  void set_hold_pin(GPIOPin *pin) { this->hold_pin_ = pin; }
  SLOT_LIST(NorFlashPartition, partitions_, register_partition, NOR_FLASH_PARTITION_COUNT)

 protected:
  storage::StorageError device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) override;
  storage::StorageError device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) override;
  storage::StorageError device_erase(uint32_t block, uint32_t count) override;
  storage::StorageError device_sync() override;

  void command_(uint8_t cmd);
  void command_addr_(uint8_t cmd, uint32_t address);
  uint8_t read_status_();
  void start_write_(uint32_t address, uint32_t timeout_ms);
  storage::StorageError finish_write_();

  GPIOPin *wp_pin_{nullptr};
  GPIOPin *hold_pin_{nullptr};
  uint8_t jedec_id_[3]{};
  uint32_t pending_address_{0};
  uint32_t pending_start_{0};
  uint32_t pending_timeout_ms_{0};
  uint8_t status_{0};
  bool write_pending_{false};
};

/** A range of the chip's sectors, used as a block device of its own. The range is set in the configuration and
 * nothing is stored on the chip. Its transfers go through the chip's own checks and lock.
 */
class NorFlashPartition final : public storage::BlockDevice {
 public:
  /// A block_count of 0 runs to the end of the chip.
  NorFlashPartition(NorFlash *chip, uint32_t first_block, uint32_t block_count)
      : chip_(chip), first_block_(first_block), block_count_(block_count) {}

  /// Called by the chip once its size is known; a partition that does not fit has no media.
  void attach(const storage::BlockGeometry &chip_geometry);
  void dump_config() const;

 protected:
  storage::StorageError device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) override;
  storage::StorageError device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) override;
  storage::StorageError device_erase(uint32_t block, uint32_t count) override;
  storage::StorageError device_sync() override;

  NorFlash *chip_;
  uint32_t first_block_;
  uint32_t block_count_;
};

}  // namespace esphome::nor_flash
