#ifdef USE_ESP32_VARIANT_ESP32P4

#include "sd_mmc.h"

#include <algorithm>
#include <cinttypes>
#include <mutex>

#include <driver/gpio.h>
#include <driver/sdmmc_default_configs.h>
#include <esp_heap_caps.h>
#include <sd_protocol_defs.h>

#include "esphome/core/gpio_pin.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::sd_mmc {

ESPHOME_LOG_TAG(TAG, "sd_mmc");

using storage::StorageError;

static constexpr uint32_t SECTOR_SIZE = 512;
static constexpr uint32_t CHECK_INTERVAL_MS = 1000;
// The capacitors on the supply of the card drain through the pull-ups of its data lines. That takes longer while the
// controller owns the lines, as they can then only be pulled down.
static constexpr uint32_t BOOT_POWER_OFF_MS = 500;
static constexpr uint32_t POWER_OFF_MS = 1500;
static constexpr uint32_t POWER_UP_MS = 50;
// The driver of ESP-IDF 6.1.1 links the wrong DMA descriptor when it refills its ring of four 4 KiB descriptors
// (espressif/esp-idf#19585), so a transfer never needs more than the ring. It also gives the other slot its turn.
static constexpr uint32_t MAX_TRANSFER_SECTORS = 32;
static constexpr uint32_t BOUNCE_SECTORS = 16;
static constexpr uint32_t COMMAND_TIMEOUT_MS = 1000;
// Below the watchdog timeout of 5 s, which is fed before each command. A card may stay busy for long within one write,
// and a write that is cut off can leave the controller stuck.
static constexpr uint32_t WRITE_TIMEOUT_MS = 3000;
static constexpr uint8_t MAX_ATTEMPTS = 3;
// A card that finished a transfer this recently is still there, so a run of transfers skips the check
static constexpr uint32_t PRESENT_MS = 10;
static constexpr uint32_t ACMD_BUS_WIDTH_4 = 2;
static constexpr int SLOT = SDMMC_HOST_SLOT_0;
static constexpr gpio_num_t CLOCK_PIN = GPIO_NUM_43;
// The command line and data line 0 first, which a card on one data line uses too
static constexpr gpio_num_t DATA_PINS[] = {GPIO_NUM_44, GPIO_NUM_39, GPIO_NUM_40, GPIO_NUM_41, GPIO_NUM_42};
// Errors a card reports in the status of a later command: a bad address or length, write protection, failed error
// correction, and controller or general errors. ESP-IDF does not look at them.
static constexpr uint32_t WRITE_PROTECTED = 1UL << 26;
static constexpr uint32_t WRITE_ERRORS = 0xE4380000;

// Every command goes through here: one can keep the main loop busy for seconds
static esp_err_t run_command(int slot, sdmmc_command_t *cmd) {
  if (is_main_loop_thread())
    arch_feed_wdt();
  return sdmmc_host_do_transaction(slot, cmd);
}

static bool send_command(uint32_t opcode, uint32_t arg, uint32_t flags, uint32_t *response = nullptr) {
  sdmmc_command_t cmd{};
  cmd.opcode = opcode;
  cmd.arg = arg;
  cmd.flags = flags;
  cmd.timeout_ms = COMMAND_TIMEOUT_MS;
  if (run_command(SLOT, &cmd) != ESP_OK || cmd.error != ESP_OK)
    return false;
  if (response != nullptr)
    *response = MMC_R1(cmd.response);
  return true;
}

// What went wrong since a write started: the status bits of the card, or all of them when a command failed, as
// sdmmc_write_sectors() of ESP-IDF 6.1.1 can lose that error (espressif/esp-idf#19524).
static uint32_t write_errors = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static esp_err_t do_transaction(int slot, sdmmc_command_t *cmd) {
  const bool writes = cmd->data != nullptr && (cmd->flags & SCF_CMD_READ) == 0;
  if (writes)
    cmd->timeout_ms = WRITE_TIMEOUT_MS;
  const esp_err_t err = run_command(slot, cmd);
  const bool ok = err == ESP_OK && cmd->error == ESP_OK;
  if (writes && !ok) {
    write_errors |= WRITE_ERRORS & ~WRITE_PROTECTED;
  } else if (ok && (writes || cmd->opcode == MMC_SEND_STATUS)) {
    write_errors |= MMC_R1(cmd->response) & WRITE_ERRORS;
  }
  // The slot cannot go back to one data line while it stays registered (espressif/esp-idf#19586), but a card that
  // starts uses one. So the card is switched to four lines as soon as it is selected, before its first data transfer.
  if (ok && cmd->opcode == MMC_SELECT_CARD && cmd->arg != 0 && sdmmc_host_get_slot_width(slot) == 4 &&
      (!send_command(MMC_APP_CMD, cmd->arg, SCF_CMD_AC | SCF_RSP_R1) ||
       !send_command(SD_APP_SET_BUS_WIDTH, ACMD_BUS_WIDTH_4, SCF_CMD_AC | SCF_RSP_R1)))
    return ESP_ERR_TIMEOUT;
  return err;
}

static void hold_low(gpio_num_t pin) {
  gpio_reset_pin(pin);
  gpio_pullup_dis(pin);
  gpio_set_level(pin, 0);
  gpio_set_direction(pin, GPIO_MODE_OUTPUT);
}

void SdMmc::setup() {
  this->geometry_.block_size = SECTOR_SIZE;
  this->geometry_.read_size = SECTOR_SIZE;
  this->geometry_.program_size = SECTOR_SIZE;
  this->geometry_.flags = storage::BLOCK_FLAG_REMOVABLE;
  if (this->card_detect_pin_ != nullptr)
    this->card_detect_pin_->setup();
  this->bounce_ = static_cast<uint8_t *>(heap_caps_malloc(BOUNCE_SECTORS * SECTOR_SIZE, MALLOC_CAP_DMA));
  if (this->bounce_ == nullptr) {
    this->mark_failed(LOG_STR("No memory for the transfer buffer"));
    return;
  }
  // Returns the controller that is already there when the co-processor started first
  if (sdmmc_host_init() != ESP_OK) {
    this->mark_failed(LOG_STR("Setting up the SDMMC controller failed"));
    return;
  }
  if (this->power_pin_ == nullptr) {
    this->start_checks_();
    return;
  }
  setup_output_pin(this->power_pin_, false);
  for (uint8_t i = 0; i != this->data_pin_count_(); i++)
    hold_low(DATA_PINS[i]);
  hold_low(CLOCK_PIN);
  this->set_timeout(POWER_TIMEOUT_ID, BOOT_POWER_OFF_MS, [this]() {
    for (uint8_t i = 0; i != this->data_pin_count_(); i++)
      gpio_reset_pin(DATA_PINS[i]);
    gpio_reset_pin(CLOCK_PIN);
    this->power_pin_->digital_write(true);
    this->set_timeout(POWER_TIMEOUT_ID, POWER_UP_MS, [this]() { this->start_checks_(); });
  });
}

void SdMmc::start_checks_() {
  this->check_card_();
  this->set_interval(CHECK_INTERVAL_ID, CHECK_INTERVAL_MS, [this]() { this->check_card_(); });
}

bool SdMmc::start_slot_() {
  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.width = this->bus_width_;
  slot.flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
  if (sdmmc_host_init_slot(SLOT, &slot) != ESP_OK || sdmmc_host_set_bus_width(SLOT, this->bus_width_) != ESP_OK) {
    this->status_set_error(LOG_STR("Setting up the SDMMC slot failed"));
    return false;
  }
  this->status_clear_error();
  return true;
}

void SdMmc::dump_config() {
  ESP_LOGCONFIG(TAG,
                "SD card (SDMMC):\n"
                "  Bus width: %u\n"
                "  Maximum frequency: %" PRIu32 " kHz",
                this->bus_width_, this->max_freq_khz_);
  LOG_PIN("  Card Detect Pin: ", this->card_detect_pin_);
  LOG_PIN("  Power Pin: ", this->power_pin_);
  if (this->has_media()) {
    ESP_LOGCONFIG(TAG,
                  "  Card: %s\n"
                  "  Frequency: %d kHz",
                  this->card_.cid.name, this->card_.real_freq_khz);
  }
  this->dump_geometry_(TAG);
}

void SdMmc::check_card_() {
  // While another task is using the card it is plainly there; look again on the next check
  const std::unique_lock lock{this->mutex_, std::try_to_lock};
  if (!lock.owns_lock())
    return;
  if (!this->slot_ready_) {
    this->slot_ready_ = this->start_slot_();
    if (!this->slot_ready_)
      return;
  }
  if (this->power_pin_ != nullptr && !this->powered_) {
    if (millis() - this->powered_off_at_ >= POWER_OFF_MS)
      this->power_on_();
    return;
  }
  const bool detected = this->card_detect_pin_ == nullptr || this->card_detect_pin_->digital_read();
  if (this->has_media()) {
    if (!detected || !this->card_present_()) {
      ESP_LOGI(TAG, "Card removed");
      this->drop_card_();
      this->power_off_();
    }
  } else if (detected && this->probe_()) {
    this->init_card_();
  } else {
    this->init_warned_ = false;
  }
}

// Every SD card answers CMD55 after a reset. sdmmc_card_init() logs errors when there is no card.
bool SdMmc::probe_() {
  // The slot still has the speed of the last card. A new slot starts at the probing speed by itself, and ESP-IDF 6.1.1
  // aborts when a speed is set before the first command (espressif/esp-idf#19587).
  if (this->card_.max_freq_khz != 0 && sdmmc_host_set_card_clk(SLOT, SDMMC_FREQ_PROBING) != ESP_OK)
    return false;
  if (!send_command(MMC_GO_IDLE_STATE, 0, SCF_CMD_BC | SCF_RSP_R0))
    return false;
  // A version 2 card only starts after this command, and an older one does not answer it
  send_command(SD_SEND_IF_COND, 0x1AA, SCF_CMD_BCR | SCF_RSP_R7);
  return send_command(MMC_APP_CMD, 0, SCF_CMD_AC | SCF_RSP_R1);
}

bool SdMmc::card_present_() {
  const uint32_t rca = static_cast<uint32_t>(this->card_.rca) << 16;
  uint32_t status;
  // One bad answer is not a removed card
  bool answered = false;
  for (uint8_t attempt = 0; attempt != MAX_ATTEMPTS && !answered; attempt++)
    answered = send_command(MMC_SEND_STATUS, rca, SCF_CMD_AC | SCF_RSP_R1, &status);
  if (!answered)
    return false;
  // A transfer that was cut off leaves the card waiting for the rest of it
  if (MMC_R1_CURRENT_STATE_STATUS(status) != MMC_R1_CURRENT_STATE_TRAN)
    send_command(MMC_STOP_TRANSMISSION, 0, SCF_CMD_AC | SCF_RSP_R1B);
  return true;
}

void SdMmc::init_card_() {
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.slot = SLOT;
  host.max_freq_khz = this->max_freq_khz_;
  host.dma_aligned_buffer = this->bounce_;
  host.unaligned_multi_block_rw_max_chunk_size = BOUNCE_SECTORS;
  host.flags = this->bus_width_ == 4 ? SDMMC_HOST_FLAG_4BIT : SDMMC_HOST_FLAG_1BIT;
  host.do_transaction = do_transaction;
  const uint32_t start = millis();
  const esp_err_t err = sdmmc_card_init(&host, &this->card_);
  if (err != ESP_OK || this->card_.csd.sector_size != SECTOR_SIZE) {
    // The card is tried again on each check; only its first failure is a warning
    if (!this->init_warned_) {
      ESP_LOGW(TAG, "Card set up failed: %s", esp_err_to_name(err));
    }
    this->init_warned_ = true;
    this->power_off_();
    return;
  }
  this->init_warned_ = false;
  this->set_warning_(false);
  this->geometry_.block_count = this->card_.csd.capacity;
  this->media_changed_();
  ESP_LOGI(TAG, "Card ready in %" PRIu32 " ms: %s, %" PRIu32 " MiB, %d kHz, %d data lines", millis() - start,
           this->card_.cid.name, static_cast<uint32_t>(this->get_capacity() >> 20), this->card_.real_freq_khz,
           1 << this->card_.log_bus_width);
}

void SdMmc::drop_card_() {
  if (this->geometry_.block_count == 0)
    return;
  this->geometry_.block_count = 0;
  this->media_changed_();
}

void SdMmc::power_off_() {
  if (this->power_pin_ == nullptr)
    return;
  this->powered_ = false;
  this->powered_off_at_ = millis();
  // The pin can be on an I/O expander, which only the main loop may use
  if (!is_main_loop_thread()) {
    this->defer([this]() { this->switch_power_off_(); });
    return;
  }
  this->switch_power_off_();
}

// The pull-ups would keep feeding the card through its data lines
void SdMmc::switch_power_off_() {
  for (uint8_t i = 0; i != this->data_pin_count_(); i++)
    gpio_set_pull_mode(DATA_PINS[i], GPIO_PULLDOWN_ONLY);
  this->power_pin_->digital_write(false);
}

void SdMmc::power_on_() {
  for (uint8_t i = 0; i != this->data_pin_count_(); i++)
    gpio_set_pull_mode(DATA_PINS[i], GPIO_PULLUP_ONLY);
  this->power_pin_->digital_write(true);
  this->powered_ = true;
  this->set_timeout(POWER_TIMEOUT_ID, POWER_UP_MS, [this]() { this->check_card_(); });
}

void SdMmc::set_warning_(bool warning) {
  if (warning == this->warning_)
    return;
  this->warning_ = warning;
  // The status flags share a field with the loop state, which only the main loop may change
  if (is_main_loop_thread()) {
    this->apply_warning_();
  } else {
    this->defer([this]() { this->apply_warning_(); });
  }
}

void SdMmc::apply_warning_() {
  if (this->warning_) {
    this->status_set_warning();
  } else {
    this->status_clear_warning();
  }
}

StorageError SdMmc::fail_(StorageError error) {
  this->set_warning_(true);
  if (error == StorageError::STORAGE_ERROR_TIMEOUT) {
    ESP_LOGW(TAG, "Card not responding");
    this->drop_card_();
    this->power_off_();
  }
  return error;
}

// f(sector, offset in sectors, count) moves one part.
template<typename F> StorageError SdMmc::transfer_(uint32_t sector, uint32_t count, const char *what, F f) {
  for (uint32_t done = 0; done != count;) {
    const uint32_t part = std::min(count - done, MAX_TRANSFER_SECTORS);
    esp_err_t err = ESP_OK;
    for (uint8_t attempt = 1; attempt <= MAX_ATTEMPTS; attempt++) {
      // A data command without a card can leave the controller, and with it the other slot, stuck
      // (espressif/esp-idf#19553); a command without data cannot
      if ((attempt != 1 || millis() - this->last_transfer_ > PRESENT_MS) && !this->card_present_())
        return this->fail_(StorageError::STORAGE_ERROR_TIMEOUT);
      err = f(sector + done, done, part);
      if (err == ESP_OK) {
        this->last_transfer_ = millis();
        break;
      }
      ESP_LOGW(TAG, "%s %" PRIu32 " sectors at %" PRIu32 " failed (attempt %u): %s", what, part, sector + done, attempt,
               esp_err_to_name(err));
      if (err == ESP_ERR_NOT_ALLOWED)
        break;
    }
    if (err == ESP_ERR_NOT_ALLOWED)
      return this->fail_(StorageError::STORAGE_ERROR_READ_ONLY);
    // A card that still answers has a bad sector, and is not dropped
    if (err != ESP_OK)
      return this->fail_(this->card_present_() ? StorageError::STORAGE_ERROR_IO : StorageError::STORAGE_ERROR_TIMEOUT);
    done += part;
  }
  this->set_warning_(false);
  return StorageError::STORAGE_ERROR_NONE;
}

StorageError SdMmc::device_read(uint32_t block, uint32_t offset, void *buf, uint32_t len) {
  auto *dst = static_cast<uint8_t *>(buf);
  return this->transfer_(block + offset / SECTOR_SIZE, len / SECTOR_SIZE, "Reading",
                         [this, dst](uint32_t start_sector, uint32_t at, uint32_t sector_count) {
                           return sdmmc_read_sectors(&this->card_, dst + at * SECTOR_SIZE, start_sector, sector_count);
                         });
}

StorageError SdMmc::device_program(uint32_t block, uint32_t offset, const void *buf, uint32_t len) {
  const auto *src = static_cast<const uint8_t *>(buf);
  return this->transfer_(block + offset / SECTOR_SIZE, len / SECTOR_SIZE, "Writing",
                         [this, src](uint32_t start_sector, uint32_t at, uint32_t sector_count) {
                           write_errors = 0;
                           const esp_err_t err =
                               sdmmc_write_sectors(&this->card_, src + at * SECTOR_SIZE, start_sector, sector_count);
                           if (write_errors & WRITE_PROTECTED)
                             return ESP_ERR_NOT_ALLOWED;
                           return err == ESP_OK && write_errors != 0 ? ESP_FAIL : err;
                         });
}

// Each write already waits until the card has stored the data, and reports its errors
StorageError SdMmc::device_sync() {
  return this->card_present_() ? StorageError::STORAGE_ERROR_NONE : this->fail_(StorageError::STORAGE_ERROR_TIMEOUT);
}

}  // namespace esphome::sd_mmc

#endif  // USE_ESP32_VARIANT_ESP32P4
