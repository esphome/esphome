#include "nor_flash.h"

#include <algorithm>
#include <cinttypes>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::nor_flash {

ESPHOME_LOG_TAG(TAG, "nor_flash");

static constexpr uint8_t CMD_WRITE_ENABLE = 0x06;
static constexpr uint8_t CMD_READ_STATUS = 0x05;
static constexpr uint8_t CMD_FAST_READ = 0x0B;
static constexpr uint8_t CMD_PAGE_PROGRAM = 0x02;
static constexpr uint8_t CMD_SECTOR_ERASE = 0x20;
static constexpr uint8_t CMD_READ_JEDEC_ID = 0x9F;
static constexpr uint8_t CMD_POWER_DOWN = 0xB9;
static constexpr uint8_t CMD_RELEASE_POWER_DOWN = 0xAB;

static constexpr uint8_t STATUS_BUSY = 0x01;
// The block protect bits of most chips
static constexpr uint8_t STATUS_PROTECT_MASK = 0x3C;

static constexpr uint32_t ERASE_SECTOR_SIZE = 4096;
static constexpr uint32_t PROGRAM_PAGE_SIZE = 256;
// Three address bytes reach 16 MiB
static constexpr uint8_t MAX_CAPACITY_CODE = 24;
static constexpr uint8_t MIN_CAPACITY_CODE = 16;
// The longest wait after leaving deep power down, across common chips
static constexpr uint32_t RELEASE_POWER_DOWN_US = 50;
static constexpr uint32_t PROGRAM_TIMEOUT_MS = 20;
static constexpr uint32_t ERASE_TIMEOUT_MS = 2000;
// The most read in one transfer, so the watchdog is fed at slow clock rates
static constexpr uint32_t READ_CHUNK = 4096;

void NorFlash::setup() {
  if (this->wp_pin_ != nullptr) {
    this->wp_pin_->setup();
    this->wp_pin_->digital_write(true);
  }
  if (this->hold_pin_ != nullptr) {
    this->hold_pin_->setup();
    this->hold_pin_->digital_write(true);
  }
  this->spi_setup();
  this->command_(CMD_RELEASE_POWER_DOWN);
  delayMicroseconds(RELEASE_POWER_DOWN_US);
  // A chip still erasing after the MCU restarted ignores the ID command; no chip reads as 0xFF
  const uint32_t start = millis();
  for (uint8_t status = this->read_status_(); (status & STATUS_BUSY) && status != 0xFF; status = this->read_status_()) {
    if (millis() - start > ERASE_TIMEOUT_MS)
      break;
    App.feed_wdt_if_watched();
  }

  this->enable();
  this->write_byte(CMD_READ_JEDEC_ID);
  this->read_array(this->jedec_id_, sizeof(this->jedec_id_));
  this->disable();

  const uint8_t maker = this->jedec_id_[0];
  uint8_t code = this->jedec_id_[2];
  if (maker == 0x00 || maker == 0xFF || code < MIN_CAPACITY_CODE || code > 0x20) {
    ESP_LOGE(TAG, "JEDEC ID %02X %02X %02X", this->jedec_id_[0], this->jedec_id_[1], code);
    this->mark_failed(maker == 0x00 || maker == 0xFF ? LOG_STR("No flash chip found")
                                                     : LOG_STR("Unsupported capacity code"));
    return;
  }
  if (code > MAX_CAPACITY_CODE) {
    ESP_LOGW(TAG, "Only the first 16 MiB is used");
    code = MAX_CAPACITY_CODE;
  }
  this->status_ = this->read_status_();
  this->geometry_.block_size = ERASE_SECTOR_SIZE;
  this->geometry_.block_count = (1UL << code) / ERASE_SECTOR_SIZE;
  this->geometry_.flags = storage::BLOCK_FLAG_NEEDS_ERASE;
  // The chip ignores writes to protected blocks, which would otherwise look successful
  if (this->status_ & STATUS_PROTECT_MASK)
    this->geometry_.flags |= storage::BLOCK_FLAG_READ_ONLY;
  this->media_changed_();
  for (auto *partition : this->partitions_)
    partition->attach(this->geometry_);
}

void NorFlash::dump_config() {
  ESP_LOGCONFIG(TAG,
                "NOR flash:\n"
                "  JEDEC ID: %02X %02X %02X\n"
                "  Status: 0x%02X",
                this->jedec_id_[0], this->jedec_id_[1], this->jedec_id_[2], this->status_);
  LOG_SPI_DEVICE(this);
  LOG_PIN("  WP Pin: ", this->wp_pin_);
  LOG_PIN("  HOLD Pin: ", this->hold_pin_);
  this->dump_geometry_(TAG);
  if (this->status_ & STATUS_PROTECT_MASK) {
    ESP_LOGW(TAG, "  Block protection is on, so the chip is read-only");
  }
  for (auto *partition : this->partitions_)
    partition->dump_config();
}

void NorFlash::on_shutdown() {
  const std::scoped_lock lock{this->mutex_};
  if (this->has_media() && this->finish_write_() == storage::StorageError::STORAGE_ERROR_NONE)
    this->command_(CMD_POWER_DOWN);
}

void NorFlash::command_(uint8_t cmd) {
  this->enable();
  this->write_byte(cmd);
  this->disable();
}

void NorFlash::command_addr_(uint8_t cmd, uint32_t address) {
  const uint8_t bytes[4] = {cmd, static_cast<uint8_t>(address >> 16), static_cast<uint8_t>(address >> 8),
                            static_cast<uint8_t>(address)};
  this->write_array(bytes, sizeof(bytes));
}

uint8_t NorFlash::read_status_() {
  this->enable();
  this->write_byte(CMD_READ_STATUS);
  const uint8_t status = this->read_byte();
  this->disable();
  return status;
}

void NorFlash::start_write_(uint32_t address, uint32_t timeout_ms) {
  this->pending_address_ = address;
  this->pending_start_ = millis();
  this->pending_timeout_ms_ = timeout_ms;
  this->write_pending_ = true;
}

storage::StorageError NorFlash::finish_write_() {
  if (!this->write_pending_)
    return storage::StorageError::STORAGE_ERROR_NONE;
  while (this->read_status_() & STATUS_BUSY) {
    if (millis() - this->pending_start_ > this->pending_timeout_ms_) {
      // Stays pending, so each later call reports the stuck chip without sending it a command
      ESP_LOGE(TAG, "Write timed out at 0x%06" PRIX32, this->pending_address_);
      return storage::StorageError::STORAGE_ERROR_TIMEOUT;
    }
    App.feed_wdt_if_watched();
  }
  this->write_pending_ = false;
  return storage::StorageError::STORAGE_ERROR_NONE;
}

storage::StorageError NorFlash::device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) {
  if (auto err = this->finish_write_(); err != storage::StorageError::STORAGE_ERROR_NONE)
    return err;
  uint32_t address = block * ERASE_SECTOR_SIZE + offset;
  auto *dst = static_cast<uint8_t *>(buf);
  while (len != 0) {
    const uint32_t chunk = std::min(len, READ_CHUNK);
    this->enable();
    this->command_addr_(CMD_FAST_READ, address);
    this->write_byte(0);  // Dummy byte
    this->read_array(dst, chunk);
    this->disable();
    App.feed_wdt_if_watched();
    address += chunk;
    dst += chunk;
    len -= chunk;
  }
  return storage::StorageError::STORAGE_ERROR_NONE;
}

storage::StorageError NorFlash::device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) {
  uint32_t address = block * ERASE_SECTOR_SIZE + offset;
  const auto *src = static_cast<const uint8_t *>(buf);
  while (len != 0) {
    if (auto err = this->finish_write_(); err != storage::StorageError::STORAGE_ERROR_NONE)
      return err;
    // A page program wraps at the end of its page
    const uint32_t chunk = std::min(len, PROGRAM_PAGE_SIZE - address % PROGRAM_PAGE_SIZE);
    this->command_(CMD_WRITE_ENABLE);
    this->enable();
    this->command_addr_(CMD_PAGE_PROGRAM, address);
    this->write_array(src, chunk);
    this->disable();
    this->start_write_(address, PROGRAM_TIMEOUT_MS);
    address += chunk;
    src += chunk;
    len -= chunk;
  }
  return storage::StorageError::STORAGE_ERROR_NONE;
}

storage::StorageError NorFlash::device_erase(uint32_t block, uint32_t count) {
  for (uint32_t i = 0; i != count; i++) {
    if (auto err = this->finish_write_(); err != storage::StorageError::STORAGE_ERROR_NONE)
      return err;
    const uint32_t address = (block + i) * ERASE_SECTOR_SIZE;
    this->command_(CMD_WRITE_ENABLE);
    this->enable();
    this->command_addr_(CMD_SECTOR_ERASE, address);
    this->disable();
    this->start_write_(address, ERASE_TIMEOUT_MS);
  }
  return storage::StorageError::STORAGE_ERROR_NONE;
}

storage::StorageError NorFlash::device_sync() { return this->finish_write_(); }

void NorFlashPartition::attach(const storage::BlockGeometry &chip_geometry) {
  const uint32_t chip_blocks = chip_geometry.block_count;
  uint32_t count = this->block_count_;
  if (count == 0 && this->first_block_ < chip_blocks)
    count = chip_blocks - this->first_block_;
  if (count == 0 || this->first_block_ > chip_blocks || count > chip_blocks - this->first_block_) {
    ESP_LOGE(TAG, "Partition at 0x%06" PRIX32 " does not fit in the %" PRIu32 " KiB chip",
             this->first_block_ * ERASE_SECTOR_SIZE, chip_blocks * (ERASE_SECTOR_SIZE / 1024));
    return;
  }
  this->geometry_ = chip_geometry;
  this->geometry_.block_count = count;
  this->media_changed_();
}

void NorFlashPartition::dump_config() const {
  if (!this->has_media()) {
    ESP_LOGCONFIG(TAG, "  Partition: offset 0x%06" PRIX32 ", not usable", this->first_block_ * ERASE_SECTOR_SIZE);
    return;
  }
  ESP_LOGCONFIG(TAG, "  Partition: offset 0x%06" PRIX32 ", %" PRIu32 " KiB", this->first_block_ * ERASE_SECTOR_SIZE,
                this->geometry_.block_count * (ERASE_SECTOR_SIZE / 1024));
}

storage::StorageError NorFlashPartition::device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) {
  return this->chip_->read(this->first_block_ + block, offset, buf, len);
}

storage::StorageError NorFlashPartition::device_program(uint32_t block, uint32_t offset, const void *buf,
                                                        uint32_t len) {
  return this->chip_->program(this->first_block_ + block, offset, buf, len);
}

storage::StorageError NorFlashPartition::device_erase(uint32_t block, uint32_t count) {
  return this->chip_->erase(this->first_block_ + block, count);
}

storage::StorageError NorFlashPartition::device_sync() { return this->chip_->sync(); }

}  // namespace esphome::nor_flash
