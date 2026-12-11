#include "sd_spi.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>
#include <utility>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32
#include <esp_memory_utils.h>
#include <soc/soc_caps.h>
#endif

namespace esphome::sd_spi {

ESPHOME_LOG_TAG(TAG, "sd_spi");

#ifdef USE_ESP32
#if defined(SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE) && SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE
// Internal RAM is cached (ESP32-P4), so a DMA buffer must start on a cache line
static constexpr size_t DMA_ALIGNMENT = CONFIG_CACHE_L1_CACHE_LINE_SIZE;
#else
static constexpr size_t DMA_ALIGNMENT = 4;
#endif
#endif

using storage::StorageError;

static constexpr uint32_t SECTOR_SIZE = 512;
static constexpr uint32_t SLOW_RATE = 400000;  // The card must be started at no more than 400 kHz
static constexpr uint32_t CHECK_INTERVAL_MS = 1000;
static constexpr uint32_t INIT_TIMEOUT_MS = 2000;
// The SD specification allows 100 ms for read data and 500 ms of busy after a write; cards do take longer at times
static constexpr uint32_t READ_TIMEOUT_MS = 300;
static constexpr uint32_t BUSY_TIMEOUT_MS = 1000;
// A transfer that fails is tried this often before the error goes to the file system
static constexpr uint8_t MAX_ATTEMPTS = 3;
static constexpr uint32_t BUSY_SPIN_US = 1000;  // How long a wait polls the card before it starts to sleep
static constexpr uint8_t CMD0_RETRIES = 5;
static constexpr uint8_t RESPONSE_POLLS = 10;
static constexpr uint32_t NO_SECTOR = UINT32_MAX;
// Sectors written again soon after, such as the FAT, are then programmed once
static constexpr uint32_t FLUSH_DELAY_MS = 50;
// Cached data is written once it is this old, even while the same sectors keep being written
static constexpr uint32_t MAX_DIRTY_MS = 1000;
static constexpr uint32_t MAX_LOOP_RUN = 16;  // Sectors written in one loop() pass

static constexpr uint8_t CMD_GO_IDLE = 0;
static constexpr uint8_t CMD_SEND_IF_COND = 8;
static constexpr uint8_t CMD_SEND_CSD = 9;
static constexpr uint8_t CMD_STOP_TRANSMISSION = 12;
static constexpr uint8_t CMD_SEND_STATUS = 13;
static constexpr uint8_t CMD_SET_BLOCKLEN = 16;
static constexpr uint8_t CMD_READ_SINGLE = 17;
static constexpr uint8_t CMD_READ_MULTIPLE = 18;
static constexpr uint8_t CMD_WRITE_SINGLE = 24;
static constexpr uint8_t CMD_WRITE_MULTIPLE = 25;
static constexpr uint8_t ACMD_SEND_OP_COND = 41;
static constexpr uint8_t CMD_APP = 55;
static constexpr uint8_t CMD_READ_OCR = 58;

static constexpr uint8_t R1_READY = 0x00;
static constexpr uint8_t R1_IDLE = 0x01;
static constexpr uint8_t R1_ILLEGAL_COMMAND = 0x04;
static constexpr uint8_t R1_ADDRESS_ERROR = 0x20;
static constexpr uint8_t R1_PARAMETER_ERROR = 0x40;
static constexpr uint8_t R1_NO_RESPONSE = 0xFF;

static constexpr uint8_t TOKEN_START_BLOCK = 0xFE;
static constexpr uint8_t TOKEN_START_MULTI_WRITE = 0xFC;
static constexpr uint8_t TOKEN_STOP_MULTI_WRITE = 0xFD;
static constexpr uint8_t DATA_RESPONSE_MASK = 0x1F;
static constexpr uint8_t DATA_RESPONSE_ACCEPTED = 0x05;

static constexpr uint32_t IF_COND_CHECK = 0x1AA;  // 2.7 to 3.6 V, check pattern 0xAA
static constexpr uint32_t OCR_HIGH_CAPACITY = 1UL << 30;

static const LogString *card_type_to_string(CardType type) {
  switch (type) {
    case CardType::CARD_TYPE_SD1:
      return LOG_STR("SD version 1");
    case CardType::CARD_TYPE_SD2:
      return LOG_STR("SD version 2");
    case CardType::CARD_TYPE_SDHC:
      return LOG_STR("SDHC/SDXC");
    default:
      return LOG_STR("none");
  }
}

void SdSpi::setup() {
  this->geometry_.block_size = SECTOR_SIZE;
  this->geometry_.read_size = SECTOR_SIZE;
  this->geometry_.program_size = SECTOR_SIZE;
  this->geometry_.flags = storage::BLOCK_FLAG_REMOVABLE;
  if (this->card_detect_pin_ != nullptr)
    this->card_detect_pin_->setup();
  this->fast_rate_ = this->data_rate_;
  this->data_rate_ = clamp_at_most(this->fast_rate_, SLOW_RATE);
  if (this->cache_capacity_ != 0) {
    RAMAllocator<uint8_t> data_allocator(RAMAllocator<uint8_t>::ALLOC_INTERNAL);
    RAMAllocator<uint32_t> sector_allocator(RAMAllocator<uint32_t>::ALLOC_INTERNAL);
    this->cache_data_ = data_allocator.allocate(this->cache_capacity_ * SECTOR_SIZE);
    this->cache_sectors_ = sector_allocator.allocate(this->cache_capacity_);
    if (this->cache_data_ == nullptr || this->cache_sectors_ == nullptr) {
      ESP_LOGW(TAG, "No memory for the write cache");
      data_allocator.deallocate(this->cache_data_, this->cache_capacity_ * SECTOR_SIZE);
      sector_allocator.deallocate(this->cache_sectors_, this->cache_capacity_);
      this->cache_data_ = nullptr;
      this->cache_sectors_ = nullptr;
      this->cache_capacity_ = 0;
    }
    for (uint16_t i = 0; i != this->cache_capacity_; i++)
      this->cache_sectors_[i] = NO_SECTOR;
  }
  this->spi_setup();
  this->disable_loop();
  this->check_card_();
  this->set_interval(CHECK_INTERVAL_ID, CHECK_INTERVAL_MS, [this]() { this->check_card_(); });
}

// Write out the cache and wait for the card to finish, so a restart does not cut it off part way through a write.
// Writes after this, such as a filesystem shutting down later, go straight to the card.
void SdSpi::on_shutdown() {
  const std::scoped_lock lock{this->mutex_};
  if (this->state_ == CardState::CARD_STATE_READY)
    this->device_sync();
  this->cache_capacity_ = 0;
  this->cache_used_ = 0;
}

void SdSpi::dump_config() {
  ESP_LOGCONFIG(TAG,
                "SD card (SPI):\n"
                "  Data rate: %" PRIu32 " kHz\n"
                "  Write cache: %" PRIu32 " bytes\n"
                "  Card type: %s",
                this->fast_rate_ / 1000, this->cache_capacity_ * SECTOR_SIZE,
                LOG_STR_ARG(card_type_to_string(this->type_)));
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_PIN("  Card Detect Pin: ", this->card_detect_pin_);
  this->dump_geometry_(TAG);
}

void SdSpi::check_card_() {
  // While another task is using the card it is plainly there; look again on the next check
  const std::unique_lock lock{this->mutex_, std::try_to_lock};
  if (!lock.owns_lock())
    return;
  if (this->card_detect_pin_ != nullptr && !this->card_detect_pin_->digital_read()) {
    if (this->state_ != CardState::CARD_STATE_NONE) {
      ESP_LOGI(TAG, "Card removed");
      this->drop_card_();
    }
    this->init_warned_ = false;
    return;
  }
  if (this->state_ == CardState::CARD_STATE_NONE)
    this->start_init_();
}

void SdSpi::start_init_() {
  this->set_fast_(false);
  this->type_ = CardType::CARD_TYPE_UNKNOWN;
  // At least 74 clocks with CS high put the card in SPI mode
  this->enable();
  this->cs_->digital_write(true);
  for (uint8_t i = 0; i != 10; i++)
    this->xfer_();
  this->disable();

  this->select_();
  uint8_t r1 = R1_NO_RESPONSE;
  for (uint8_t i = 0; i != CMD0_RETRIES && r1 != R1_IDLE; i++)
    r1 = this->command_(CMD_GO_IDLE, 0);
  if (r1 != R1_IDLE) {
    this->deselect_();
    ESP_LOGV(TAG, "No card found");
    this->init_warned_ = false;
    return;
  }
  r1 = this->command_(CMD_SEND_IF_COND, IF_COND_CHECK);
  if (r1 == (R1_IDLE | R1_ILLEGAL_COMMAND)) {
    this->type_ = CardType::CARD_TYPE_SD1;
  } else if (r1 != R1_IDLE) {
    this->deselect_();
    this->init_failed_(LOG_STR("no answer to the voltage check"));
    return;
  } else {
    alignas(4) uint8_t r7[4];
    this->receive_(r7, sizeof(r7));
    if ((r7[2] & 0x0F) != 0x01 || r7[3] != 0xAA) {
      this->deselect_();
      this->init_failed_(LOG_STR("no 3.3 V support"));
      return;
    }
    this->type_ = CardType::CARD_TYPE_SD2;
  }
  this->deselect_();
  this->state_ = CardState::CARD_STATE_INITIALIZING;
  this->init_start_ = millis();
  this->enable_loop();
  // The start-up timeout is shorter than a long loop interval
  this->high_freq_.start();
}

// Runs while the card is starting, and while the write cache holds sectors.
void SdSpi::loop() {
  // The start-up and cache timeouts are shorter than a long loop interval
  this->high_freq_.start();
  // Another task is using the card; try again on the next pass
  const std::unique_lock lock{this->mutex_, std::try_to_lock};
  if (!lock.owns_lock())
    return;
  if (this->warning_pending_) {
    this->warning_pending_ = false;
    this->set_warning_(this->warning_);
  }
  if (this->state_ == CardState::CARD_STATE_INITIALIZING) {
    this->init_step_();
    return;
  }
  if (this->cache_used_ == 0 || this->state_ != CardState::CARD_STATE_READY) {
    this->stop_loop_();
    return;
  }
  // Signed, as a write from another task can be later than the time this loop pass started
  const uint32_t now = App.get_loop_component_start_time();
  if (static_cast<int32_t>(now - this->dirty_since_) >= static_cast<int32_t>(MAX_DIRTY_MS)) {
    // Waits for a busy card, so a card that stays busy times out and is dropped
    this->flush_run_(MAX_LOOP_RUN);
    return;
  }
  if (static_cast<int32_t>(now - this->last_write_) < static_cast<int32_t>(FLUSH_DELAY_MS) &&
      this->cache_used_ <= this->cache_capacity_ / 2)
    return;
  if (this->card_ready_())
    this->flush_run_(MAX_LOOP_RUN);
}

void SdSpi::stop_loop_() {
  this->high_freq_.stop();
  this->disable_loop();
}

// The card can take up to a second to leave the idle state.
void SdSpi::init_step_() {
  this->select_();
  const uint8_t r1 =
      this->app_command_(ACMD_SEND_OP_COND, this->type_ == CardType::CARD_TYPE_SD1 ? 0 : OCR_HIGH_CAPACITY);
  this->deselect_();
  if (r1 == R1_READY) {
    this->stop_loop_();
    this->finish_init_();
    return;
  }
  if (r1 != R1_IDLE || App.get_loop_component_start_time() - this->init_start_ > INIT_TIMEOUT_MS) {
    ESP_LOGV(TAG, "Start response 0x%02X", r1);
    this->stop_loop_();
    this->init_failed_(LOG_STR("did not leave the idle state"));
  }
}

void SdSpi::finish_init_() {
  this->select_();
  bool ok = true;
  if (this->type_ == CardType::CARD_TYPE_SD2) {
    alignas(4) uint8_t ocr[4];
    ok = this->command_(CMD_READ_OCR, 0) == R1_READY;
    if (ok) {
      this->receive_(ocr, sizeof(ocr));
      if (ocr[0] & (OCR_HIGH_CAPACITY >> 24))
        this->type_ = CardType::CARD_TYPE_SDHC;
    }
  }
  if (ok && this->type_ != CardType::CARD_TYPE_SDHC)
    ok = this->command_(CMD_SET_BLOCKLEN, SECTOR_SIZE) == R1_READY;
  const uint32_t block_count = ok ? this->read_block_count_() : 0;
  this->deselect_();
  if (block_count == 0) {
    this->init_failed_(LOG_STR("reading the size failed"));
    return;
  }
  this->init_warned_ = false;
  this->write_error_ = StorageError::STORAGE_ERROR_NONE;
  this->set_warning_(false);
  this->set_fast_(true);
  this->geometry_.block_count = block_count;
  this->state_ = CardState::CARD_STATE_READY;
  this->media_changed_();
  ESP_LOGI(TAG, "%s card ready, %" PRIu32 " MiB", LOG_STR_ARG(card_type_to_string(this->type_)),
           static_cast<uint32_t>(this->get_capacity() >> 20));
}

// The card is tried again on each check; only its first failure is a warning.
void SdSpi::init_failed_(const LogString *reason) {
  this->state_ = CardState::CARD_STATE_NONE;
  if (this->init_warned_) {
    ESP_LOGV(TAG, "Card set up failed: %s", LOG_STR_ARG(reason));
    return;
  }
  this->init_warned_ = true;
  ESP_LOGW(TAG, "Card set up failed: %s", LOG_STR_ARG(reason));
}

// May run on another task, so it leaves loop() to turn itself off.
void SdSpi::drop_card_() {
  if (this->cache_used_ != 0) {
    ESP_LOGW(TAG, "%u cached sectors were not written", this->cache_used_);
    for (uint16_t i = 0; i != this->cache_capacity_; i++)
      this->cache_sectors_[i] = NO_SECTOR;
    this->cache_used_ = 0;
  }
  this->state_ = CardState::CARD_STATE_NONE;
  this->type_ = CardType::CARD_TYPE_UNKNOWN;
  if (this->geometry_.block_count != 0) {
    this->geometry_.block_count = 0;
    this->media_changed_();
  }
}

// Changing the rate makes a new SPI device, so this is skipped when the rate stays the same
void SdSpi::set_fast_(bool fast) {
  const uint32_t rate = fast ? this->fast_rate_ : clamp_at_most(this->fast_rate_, SLOW_RATE);
  if (rate == this->data_rate_)
    return;
  this->spi_teardown();
  this->data_rate_ = rate;
  this->spi_setup();
}

void SdSpi::select_() { this->enable(); }

// The card only lets go of its data line after one more byte is clocked with CS high, which matters on a shared bus.
void SdSpi::deselect_() {
  this->cs_->digital_write(true);
  this->xfer_();
  this->disable();
}

uint8_t SdSpi::command_(uint8_t cmd, uint32_t arg) {
  // A stop command interrupts a transfer, so the card is never idle when it is sent
  if (cmd != CMD_GO_IDLE && cmd != CMD_STOP_TRANSMISSION && !this->wait_ready_(BUSY_TIMEOUT_MS))
    return R1_NO_RESPONSE;
  // CRC is only checked on the first two commands, before the card is in SPI mode
  uint8_t crc = 0x01;
  if (cmd == CMD_GO_IDLE) {
    crc = 0x95;
  } else if (cmd == CMD_SEND_IF_COND) {
    crc = 0x87;
  }
  const uint8_t frame[6] = {static_cast<uint8_t>(0x40 | cmd), static_cast<uint8_t>(arg >> 24),
                            static_cast<uint8_t>(arg >> 16),  static_cast<uint8_t>(arg >> 8),
                            static_cast<uint8_t>(arg),        crc};
  this->write_array(frame, sizeof(frame));
  if (cmd == CMD_STOP_TRANSMISSION)
    this->xfer_();  // stuff byte
  for (uint8_t i = 0; i != RESPONSE_POLLS; i++) {
    const uint8_t r1 = this->xfer_();
    if ((r1 & 0x80) == 0)
      return r1;
  }
  return R1_NO_RESPONSE;
}

uint8_t SdSpi::app_command_(uint8_t cmd, uint32_t arg) {
  const uint8_t r1 = this->command_(CMD_APP, 0);
  if (r1 & ~R1_IDLE)
    return r1;
  return this->command_(cmd, arg);
}

// A card can stay busy for hundreds of milliseconds. The waits below call this between polls, and after a short spin
// it feeds the watchdog on the main loop. On another task it sleeps, so that lower priority tasks still run; a task
// above the main loop's priority that writes steadily would otherwise keep the main loop from running.
void SdSpi::idle_(uint32_t start_us) {
  if (micros() - start_us < BUSY_SPIN_US)
    return;
  if (is_main_loop_thread()) {
    // Not App.feed_wdt(), which runs the status LED; an LED on an expander on this bus would wait for the bus
    arch_feed_wdt();
  } else {
    delay(1);
  }
}

bool SdSpi::wait_ready_(uint32_t timeout_ms) {
  const uint32_t start = millis();
  const uint32_t start_us = micros();
  do {
    if (this->xfer_() == 0xFF)
      return true;
    this->idle_(start_us);
  } while (millis() - start < timeout_ms);
  return false;
}

bool SdSpi::read_data_(uint8_t *buf, uint32_t len) {
  const uint32_t start = millis();
  const uint32_t start_us = micros();
  uint8_t token;
  while ((token = this->xfer_()) == 0xFF) {
    if (millis() - start >= READ_TIMEOUT_MS)
      return false;
    this->idle_(start_us);
  }
  if (token != TOKEN_START_BLOCK)
    return false;
  this->receive_(buf, len);
  this->xfer_();  // CRC, not checked in SPI mode
  this->xfer_();
  return true;
}

// The card is busy programming the block afterwards; whatever comes next waits for that
bool SdSpi::write_data_(uint8_t token, const uint8_t *buf) {
  this->xfer_();  // The card needs at least one byte between its response and the data token
  this->write_byte(token);
  this->send_(buf, SECTOR_SIZE);
  this->xfer_();  // CRC, not checked in SPI mode
  this->xfer_();
  return (this->xfer_() & DATA_RESPONSE_MASK) == DATA_RESPONSE_ACCEPTED;
}

// Without waiting: true when the card has finished programming
bool SdSpi::card_ready_() {
  this->select_();
  const bool ready = this->xfer_() == 0xFF;
  this->deselect_();
  return ready;
}

uint32_t SdSpi::read_block_count_() {
  alignas(4) uint8_t csd[16];
  if (this->command_(CMD_SEND_CSD, 0) != R1_READY || !this->read_data_(csd, sizeof(csd)))
    return 0;
  switch (csd[0] >> 6) {
    case 0: {
      const uint32_t read_bl_len = csd[5] & 0x0F;
      const uint32_t c_size = ((csd[6] & 0x03) << 10) | (csd[7] << 2) | (csd[8] >> 6);
      const uint32_t c_size_mult = ((csd[9] & 0x03) << 1) | (csd[10] >> 7);
      const uint32_t shift = c_size_mult + 2 + read_bl_len;
      if (shift < 9)
        return 0;
      return (c_size + 1) << (shift - 9);
    }
    case 1: {
      const uint32_t c_size = ((csd[7] & 0x3F) << 16) | (csd[8] << 8) | csd[9];
      return (c_size + 1) * 1024;
    }
    default:
      return 0;
  }
}

// Reads clock out 0xFF, as the card may take anything else as the start of a command.
void SdSpi::receive_(uint8_t *buf, uint32_t len) {
#ifdef USE_ESP32
  // ESP-IDF allocates a heap copy of a PSRAM or unaligned buffer on every transfer; stage it on the stack instead
  if (!esp_ptr_dma_capable(buf) || (reinterpret_cast<uintptr_t>(buf) % DMA_ALIGNMENT) != 0) {
    alignas(DMA_ALIGNMENT) uint8_t staged[SECTOR_SIZE];
    memset(staged, 0xFF, len);
    this->transfer_array(staged, len);
    memcpy(buf, staged, len);
    return;
  }
#endif
  memset(buf, 0xFF, len);
  this->transfer_array(buf, len);
}

void SdSpi::send_(const uint8_t *buf, uint32_t len) {
#ifdef USE_ESP32
  if (!esp_ptr_dma_capable(buf) || (reinterpret_cast<uintptr_t>(buf) % DMA_ALIGNMENT) != 0) {
    alignas(DMA_ALIGNMENT) uint8_t staged[SECTOR_SIZE];
    memcpy(staged, buf, len);
    this->write_array(staged, len);
    return;
  }
#endif
  this->write_array(buf, len);
}

void SdSpi::set_warning_(bool warning) {
  // The status flags share a field with the loop state, which only the main loop may change
  if (!is_main_loop_thread()) {
    // Only a change wakes the loop, not every transfer
    if (warning == this->warning_)
      return;
    this->warning_ = warning;
    this->warning_pending_ = true;
    this->enable_loop_soon_any_context();
    return;
  }
  this->warning_ = warning;
  if (warning) {
    this->status_set_warning();
  } else {
    this->status_clear_warning();
  }
}

StorageError SdSpi::fail_(StorageError error) {
  this->set_warning_(true);
  // A card that stops answering, or answers as if just reset, has most likely been removed or lost power; set it up
  // again on the next check
  if (error == StorageError::STORAGE_ERROR_TIMEOUT) {
    ESP_LOGW(TAG, "Card not responding");
    this->drop_card_();
  }
  return error;
}

StorageError SdSpi::read_sectors_(uint32_t address, uint32_t count, bool to_end, uint8_t *dst) {
  this->select_();
  const uint8_t r1 = this->command_(count == 1 ? CMD_READ_SINGLE : CMD_READ_MULTIPLE, address);
  bool ok = r1 == R1_READY;
  for (uint32_t i = 0; ok && i != count; i++)
    ok = this->read_data_(dst + i * SECTOR_SIZE, SECTOR_SIZE);
  if (r1 == R1_READY && count != 1) {
    // A card reads ahead, so after a read that ends at the last sector it can report the address past the end as an
    // error; the data has already arrived
    const uint8_t ignored = to_end ? R1_ADDRESS_ERROR | R1_PARAMETER_ERROR : 0;
    ok = (this->command_(CMD_STOP_TRANSMISSION, 0) & ~ignored) == R1_READY && ok;
    ok = this->wait_ready_(BUSY_TIMEOUT_MS) && ok;
  }
  this->deselect_();
  // No answer sets this bit too
  if (r1 & R1_IDLE)
    return StorageError::STORAGE_ERROR_TIMEOUT;
  return ok ? StorageError::STORAGE_ERROR_NONE : StorageError::STORAGE_ERROR_IO;
}

StorageError SdSpi::device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) {
  const uint32_t sector = block + offset / SECTOR_SIZE;
  const uint32_t count = len / SECTOR_SIZE;
  const uint32_t address = this->type_ == CardType::CARD_TYPE_SDHC ? sector : sector * SECTOR_SIZE;
  auto *dst = static_cast<uint8_t *>(buf);
  if (count == 1 && this->cache_used_ != 0) {
    const int slot = this->find_cached_(sector);
    if (slot >= 0) {
      memcpy(dst, this->cache_data_ + slot * SECTOR_SIZE, SECTOR_SIZE);
      return StorageError::STORAGE_ERROR_NONE;
    }
  }
  StorageError err = StorageError::STORAGE_ERROR_NONE;
  for (uint8_t attempt = 1; attempt <= MAX_ATTEMPTS; attempt++) {
    err = this->read_sectors_(address, count, sector + count == this->geometry_.block_count, dst);
    if (err == StorageError::STORAGE_ERROR_NONE)
      break;
    ESP_LOGW(TAG, "Reading %" PRIu32 " sectors at %" PRIu32 " failed (attempt %u)", count, sector, attempt);
  }
  if (err != StorageError::STORAGE_ERROR_NONE)
    return this->fail_(err);
  // Cached sectors are newer than the card's copies
  for (uint16_t i = 0; this->cache_used_ != 0 && i != this->cache_capacity_; i++) {
    const uint32_t cached = this->cache_sectors_[i];
    if (cached != NO_SECTOR && cached - sector < count)
      memcpy(dst + (cached - sector) * SECTOR_SIZE, this->cache_data_ + i * SECTOR_SIZE, SECTOR_SIZE);
  }
  this->set_warning_(false);
  return StorageError::STORAGE_ERROR_NONE;
}

// block_at(i) returns the data for sector + i. Returns while the card may still be programming the last block.
template<typename F> StorageError SdSpi::write_sectors_(uint32_t sector, uint32_t count, F block_at) {
  StorageError err = StorageError::STORAGE_ERROR_NONE;
  for (uint8_t attempt = 1; attempt <= MAX_ATTEMPTS; attempt++) {
    err = this->write_sectors_once_(sector, count, block_at);
    if (err == StorageError::STORAGE_ERROR_NONE) {
      this->set_warning_(false);
      return err;
    }
    ESP_LOGW(TAG, "Writing %" PRIu32 " sectors at %" PRIu32 " failed (attempt %u)", count, sector, attempt);
  }
  return this->fail_(err);
}

template<typename F> StorageError SdSpi::write_sectors_once_(uint32_t sector, uint32_t count, F block_at) {
  const uint32_t address = this->type_ == CardType::CARD_TYPE_SDHC ? sector : sector * SECTOR_SIZE;
  this->select_();
  bool ok;
  uint8_t r1;
  if (count == 1) {
    r1 = this->command_(CMD_WRITE_SINGLE, address);
    ok = r1 == R1_READY && this->write_data_(TOKEN_START_BLOCK, block_at(0));
  } else {
    r1 = this->command_(CMD_WRITE_MULTIPLE, address);
    ok = r1 == R1_READY;
    for (uint32_t i = 0; ok && i != count; i++)
      ok = (i == 0 || this->wait_ready_(BUSY_TIMEOUT_MS)) && this->write_data_(TOKEN_START_MULTI_WRITE, block_at(i));
    if (r1 == R1_READY && ok) {
      ok = this->wait_ready_(BUSY_TIMEOUT_MS);
      this->write_byte(TOKEN_STOP_MULTI_WRITE);
      this->xfer_();
    } else if (r1 == R1_READY) {
      // After a rejected block the card ignores the stop token and waits for CMD12
      this->command_(CMD_STOP_TRANSMISSION, 0);
      this->wait_ready_(BUSY_TIMEOUT_MS);
    }
  }
  this->deselect_();
  if (r1 & R1_IDLE)
    return StorageError::STORAGE_ERROR_TIMEOUT;
  return ok ? StorageError::STORAGE_ERROR_NONE : StorageError::STORAGE_ERROR_IO;
}

StorageError SdSpi::device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) {
  const uint32_t sector = block + offset / SECTOR_SIZE;
  const uint32_t count = len / SECTOR_SIZE;
  const auto *src = static_cast<const uint8_t *>(buf);
  const uint32_t now = millis();
  if (count > this->cache_capacity_ / 2) {
    // Too big to cache; the cached copies of these sectors are now out of date
    this->uncache_(sector, count);
    return this->write_sectors_(sector, count, [src](uint32_t i) { return src + i * SECTOR_SIZE; });
  }
  for (uint32_t i = 0; i != count; i++) {
    int slot = this->find_cached_(sector + i);
    if (slot < 0) {
      if (this->cache_used_ == this->cache_capacity_) {
        const StorageError err = this->flush_run_(this->cache_capacity_);
        if (err != StorageError::STORAGE_ERROR_NONE)
          return err;
      }
      if (this->cache_used_ == 0)
        this->dirty_since_ = now;
      slot = this->find_cached_(NO_SECTOR);
      this->cache_sectors_[slot] = sector + i;
      this->cache_used_++;
    }
    memcpy(this->cache_data_ + slot * SECTOR_SIZE, src + i * SECTOR_SIZE, SECTOR_SIZE);
  }
  this->last_write_ = now;
  this->enable_loop_soon_any_context();
  return StorageError::STORAGE_ERROR_NONE;
}

int SdSpi::find_cached_(uint32_t sector) const {
  for (uint16_t i = 0; i != this->cache_capacity_; i++) {
    if (this->cache_sectors_[i] == sector)
      return i;
  }
  return -1;
}

void SdSpi::uncache_(uint32_t sector, uint32_t count) {
  for (uint16_t i = 0; this->cache_used_ != 0 && i != this->cache_capacity_; i++) {
    if (this->cache_sectors_[i] != NO_SECTOR && this->cache_sectors_[i] - sector < count) {
      this->cache_sectors_[i] = NO_SECTOR;
      this->cache_used_--;
    }
  }
}

// Write a cached sector and those that follow it, up to max_sectors, in one command. Each run starts at the lowest
// cached sector after the last run, so a sector that is written again and again does not hold back the others.
StorageError SdSpi::flush_run_(uint32_t max_sectors) {
  uint32_t first = NO_SECTOR;
  uint32_t lowest = NO_SECTOR;
  for (uint16_t i = 0; i != this->cache_capacity_; i++) {
    const uint32_t sector = this->cache_sectors_[i];
    lowest = std::min(lowest, sector);
    if (sector >= this->next_flush_)
      first = std::min(first, sector);
  }
  if (first == NO_SECTOR)
    first = lowest;
  if (first == NO_SECTOR)
    return StorageError::STORAGE_ERROR_NONE;
  uint32_t count = 1;
  while (count != max_sectors && first + count != NO_SECTOR && this->find_cached_(first + count) >= 0)
    count++;
  const StorageError err = this->write_sectors_(first, count, [this, first](uint32_t i) {
    return this->cache_data_ + this->find_cached_(first + i) * SECTOR_SIZE;
  });
  // Data that the card refused is dropped rather than retried for ever; the next sync() reports it
  if (err != StorageError::STORAGE_ERROR_NONE) {
    ESP_LOGE(TAG, "Writing %" PRIu32 " cached sectors at %" PRIu32 " failed", count, first);
    this->write_error_ = err;
  }
  this->uncache_(first, count);
  this->next_flush_ = first + count;
  return err;
}

StorageError SdSpi::device_sync() {
  while (this->cache_used_ != 0 && this->state_ == CardState::CARD_STATE_READY)
    this->flush_run_(this->cache_capacity_);
  const StorageError pending = std::exchange(this->write_error_, StorageError::STORAGE_ERROR_NONE);
  // The status command waits for the last write to finish programming, so it runs even after a failed write.
  // The status reports a block the card failed to program, and a removed card does not answer; both read as ready
  this->select_();
  const uint8_t r1 = this->command_(CMD_SEND_STATUS, 0);
  const uint8_t r2 = this->xfer_();
  this->deselect_();
  if (pending != StorageError::STORAGE_ERROR_NONE)
    return pending;
  if (r1 & R1_IDLE)
    return this->fail_(StorageError::STORAGE_ERROR_TIMEOUT);
  if (r1 != R1_READY || r2 != 0)
    return this->fail_(StorageError::STORAGE_ERROR_IO);
  this->set_warning_(false);
  return StorageError::STORAGE_ERROR_NONE;
}

}  // namespace esphome::sd_spi
