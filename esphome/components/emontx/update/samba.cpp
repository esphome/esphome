#ifdef USE_ESP32

#include "samba.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "emontx_update.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::emontx {

ESPHOME_LOG_TAG(TAG, "emontx.update");

static uint32_t read_le32(const uint8_t *buf) { return encode_uint32(buf[3], buf[2], buf[1], buf[0]); }

bool EmonTxUpdate::validate_firmware_() {
  const size_t fw_size = this->staged_size_;
  // At least the stack pointer and reset vector of the vector table
  static constexpr size_t FW_MIN_SIZE = 8u;
  static constexpr uint32_t SRAM_BASE = 0x20000000u;
  static constexpr uint32_t SRAM_TOP = 0x20004000u;  // 16 KB

  if (fw_size < FW_MIN_SIZE) {
    ESP_LOGE(TAG, "Firmware too small (%zu bytes)", fw_size);
    return false;
  }
  if (fw_size > FW_MAX_SIZE) {
    ESP_LOGE(TAG, "Firmware too large (%zu bytes, max %zu)", fw_size, FW_MAX_SIZE);
    return false;
  }

  uint8_t vectors[FW_MIN_SIZE];
  esp_err_t err = esp_partition_read(this->staging_partition_, this->staging_offset_, vectors, sizeof(vectors));
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to read staged firmware: %s", esp_err_to_name(err));
    return false;
  }
  const uint32_t sp = read_le32(vectors);
  const uint32_t reset_vec = read_le32(vectors + 4);
  const uint32_t reset_addr = reset_vec & ~0x1u;

  // The first push writes below SP, so SP must lie above the start of SRAM; the core ignores its low two bits
  if (sp <= SRAM_BASE || sp > SRAM_TOP || (sp & 0x3u) != 0u) {
    ESP_LOGE(TAG,
             "Invalid vector table: SP=0x%08" PRIX32 " is unaligned or outside SRAM (0x%08" PRIX32 "-0x%08" PRIX32 ")",
             sp, SRAM_BASE, SRAM_TOP);
    return false;
  }
  if ((reset_vec & 0x1u) == 0u) {
    ESP_LOGE(TAG, "Invalid vector table: reset vector 0x%08" PRIX32 " has no Thumb bit", reset_vec);
    return false;
  }
  const uint32_t image_end = SAMD21_APP_ADDR + static_cast<uint32_t>(fw_size);
  // The handler lies after the two words read here, with at least one instruction inside the image
  if (reset_addr < SAMD21_APP_ADDR + FW_MIN_SIZE || reset_addr > image_end - 2u) {
    ESP_LOGE(TAG,
             "Invalid vector table: reset vector 0x%08" PRIX32 " outside the image (0x%08" PRIX32 "-0x%08" PRIX32 ")",
             reset_vec, SAMD21_APP_ADDR, image_end);
    return false;
  }

  ESP_LOGI(TAG, "Firmware validated: %zu bytes, SP=0x%08" PRIX32 ", PC=0x%08" PRIX32, fw_size, sp, reset_vec);
  return true;
}

void EmonTxUpdate::enter_bootloader_() {
  // emon32-fw asks to confirm 'e' with 'y', then writes the bootloader key and resets (src/configuration.c).
  // The line feed ends any input left by the hub, and the gap lets a command it just sent finish.
  this->uart_write_("\n", 1);
  delay(COMMAND_GAP_MS);  // NOLINT
  ESP_LOGI(TAG, "Sending bootloader entry step 1 ('e')");
  this->uart_write_("e\r\n", 3);
  delay(500);  // NOLINT
  ESP_LOGI(TAG, "Sending bootloader entry step 2 ('y')");
  this->uart_write_("y\r\n", 3);
  ESP_LOGI(TAG, "Bootloader entry sent - waiting %" PRIu32 " ms for SAM-BA UART monitor to start",
           this->bootloader_timeout_);
  delay(this->bootloader_timeout_);  // NOLINT
}

FlashResult EmonTxUpdate::do_flash_() {
  const size_t fw_size = this->staged_size_;
  const uint32_t pages_needed = (fw_size + SAMD21_PAGE_SIZE - 1) / SAMD21_PAGE_SIZE;
  ESP_LOGI(TAG, "Flashing %zu bytes -> %" PRIu32 " pages (%" PRIu32 " rows)", fw_size, pages_needed,
           (pages_needed + SAMD21_PAGES_PER_ROW - 1) / SAMD21_PAGES_PER_ROW);

  char ver[64];
  if (!this->samba_init_(ver, sizeof(ver))) {
    ESP_LOGE(TAG, "SAM-BA init failed");
    return FlashResult::FLASH_RESULT_FAILED_UNTOUCHED;
  }
  ESP_LOGI(TAG, "SAM-BA version: %s", ver);
  this->post_flash_event_(FlashEvent::KIND_PROGRESS, 20);

  // Disable the NVM cache and enable manual page write, once for all pages
  uint32_t ctrlb = 0;
  if (!this->samba_read_word_(NVM_BASE + NVM_REG_CTRLB, ctrlb)) {
    ESP_LOGE(TAG, "Failed to read NVM CTRLB");
    this->reset_samd21_();  // the bootloader answered, so the application is stopped
    return FlashResult::FLASH_RESULT_FAILED_UNTOUCHED;
  }
  this->samba_write_word_(NVM_BASE + NVM_REG_CTRLB, ctrlb | NVM_CTRLB_CACHE_BIT | NVM_CTRLB_MANW_BIT);

  this->post_flash_event_(FlashEvent::KIND_PROGRESS, 25);
  // The bootloader starts the application unless its first word is blank. Erase row 0 first and write page 0 last,
  // so that an interrupted flash leaves the emonTx in the bootloader, where the flash can be repeated.
  ESP_LOGD(TAG, "Erasing row 0 (addr 0x%08" PRIX32 ")", SAMD21_APP_ADDR);
  if (!this->nvm_erase_row_(SAMD21_APP_ADDR)) {
    ESP_LOGE(TAG, "Row erase failed at page 0");
    return FlashResult::FLASH_RESULT_FAILED_ERASED;
  }
  // The erase command has no reply either, and everything below relies on this word being blank
  uint32_t first_word;
  if (!this->samba_read_word_(SAMD21_APP_ADDR, first_word) || first_word != 0xFFFFFFFF) {
    ESP_LOGE(TAG, "Row 0 is not blank after its erase");
    return FlashResult::FLASH_RESULT_FAILED_ERASED;
  }
  uint8_t page_data[SAMD21_PAGE_SIZE];
  for (uint32_t done = 0; done < pages_needed; done++) {
    const uint32_t page = (done + 1) % pages_needed;
    if (page >= SAMD21_PAGES_PER_ROW && page % SAMD21_PAGES_PER_ROW == 0) {
      uint32_t row_byte_addr = SAMD21_APP_ADDR + page * SAMD21_PAGE_SIZE;
      ESP_LOGV(TAG, "Erasing row %" PRIu32 " (addr 0x%08" PRIX32 ")", page / SAMD21_PAGES_PER_ROW, row_byte_addr);
      if (!this->nvm_erase_row_(row_byte_addr)) {
        ESP_LOGE(TAG, "Row erase failed at page %" PRIu32, page);
        return FlashResult::FLASH_RESULT_FAILED_ERASED;
      }
    }

    // A word write has no reply, so a lost one goes unnoticed: check all other pages before the page
    // that makes the bootloader start the application
    if (page == 0 && !this->verify_pages_(1, pages_needed - 1)) {
      return FlashResult::FLASH_RESULT_FAILED_ERASED;
    }

    if (!this->read_staged_(static_cast<size_t>(page) * SAMD21_PAGE_SIZE, page_data, SAMD21_PAGE_SIZE)) {
      return FlashResult::FLASH_RESULT_FAILED_ERASED;
    }

    ESP_LOGV(TAG, "Writing page %" PRIu32 " / %" PRIu32 " (row %" PRIu32 ")", page, pages_needed - 1,
             page / SAMD21_PAGES_PER_ROW);
    if (!this->nvm_write_page_(page, page_data)) {
      ESP_LOGE(TAG, "Page write failed at page %" PRIu32, page);
      if (page == 0) {
        this->nvm_erase_row_(SAMD21_APP_ADDR);  // it may have been written all the same
      }
      return FlashResult::FLASH_RESULT_FAILED_ERASED;
    }

    if (done % 64 == 0) {
      this->post_flash_event_(FlashEvent::KIND_PROGRESS, static_cast<uint8_t>(25 + done * 70u / pages_needed));
      ESP_LOGI(TAG, "Progress: %" PRIu32 "/%" PRIu32 " pages", done, pages_needed);
    }
  }

  if (!this->verify_pages_(0, 1)) {
    // Blank again, so that the bootloader does not start this application
    this->nvm_erase_row_(SAMD21_APP_ADDR);
    return FlashResult::FLASH_RESULT_FAILED_ERASED;
  }

  ESP_LOGI(TAG, "All pages written and verified - resetting SAMD21");
  this->post_flash_event_(FlashEvent::KIND_PROGRESS, 95);
  return this->reset_samd21_() ? FlashResult::FLASH_RESULT_SUCCEEDED : FlashResult::FLASH_RESULT_FAILED_ERASED;
}

bool EmonTxUpdate::reset_samd21_() {
  // The reset has no reply either: a bootloader that still answers has not seen it
  for (uint8_t attempt = 1; attempt <= SAMBA_READ_ATTEMPTS; attempt++) {
    this->samba_write_word_(ARM_AIRCR_ADDR, ARM_AIRCR_RESET);
    delay(100);  // NOLINT
    this->uart_flush_rx_();
    this->uart_write_("V#", 2);
    uint8_t answer;
    // Its version starts with 'v'; anything else comes from the application starting
    if (!this->uart_read_bytes_(&answer, 1, 300) || answer != 'v') {
      return true;
    }
    ESP_LOGW(TAG, "The emonTx is still in its bootloader after the reset (attempt %u of %u)", attempt,
             SAMBA_READ_ATTEMPTS);
  }
  ESP_LOGE(TAG, "The emonTx did not leave its bootloader: reset it by hand");
  return false;
}

bool EmonTxUpdate::read_staged_(size_t offset, uint8_t *buf, size_t len) {
  const size_t staged = offset < this->staged_size_ ? std::min(len, this->staged_size_ - offset) : 0;
  if (staged > 0) {
    esp_err_t err = esp_partition_read(this->staging_partition_, this->staging_offset_ + offset, buf, staged);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to read staged firmware at byte %zu: %s", offset, esp_err_to_name(err));
      return false;
    }
  }
  memset(buf + staged, 0xFF, len - staged);
  return true;
}

bool EmonTxUpdate::verify_pages_(uint32_t first_page, uint32_t page_count) {
  uint8_t buf[VERIFY_CHUNK_SIZE];
  const size_t begin = static_cast<size_t>(first_page) * SAMD21_PAGE_SIZE;
  const size_t end = begin + static_cast<size_t>(page_count) * SAMD21_PAGE_SIZE;
  for (size_t offset = begin; offset < end; offset += sizeof(buf)) {
    const size_t len = std::min(sizeof(buf), end - offset);
    uint16_t flashed = 0;
    if (!this->read_staged_(offset, buf, len) ||
        !this->samba_checksum_(SAMD21_APP_ADDR + static_cast<uint32_t>(offset), static_cast<uint32_t>(len), flashed)) {
      return false;
    }
    if (flashed != crc16be(buf, static_cast<uint16_t>(len), 0, 0x1021, false, false)) {
      ESP_LOGE(TAG, "Verification failed: the %zu bytes at 0x%08" PRIX32 " differ from the image", len,
               SAMD21_APP_ADDR + static_cast<uint32_t>(offset));
      return false;
    }
  }
  return true;
}

bool EmonTxUpdate::samba_init_(char *ver_out, size_t ver_size) {
  this->uart_flush_rx_();

  // Auto-baud: two 0x80 bytes let the monitor lock onto the baud rate, then '#' gets "\n\r" back.
  // The replies are read only to drop them.
  uint8_t discard[3];
  this->emontx_->write_byte(0x80);
  this->uart_read_bytes_(discard, 1, 200);
  this->emontx_->write_byte(0x80);
  this->uart_read_bytes_(discard, 1, 200);
  this->emontx_->write_byte('#');
  this->uart_read_bytes_(discard, 3, 300);

  // Binary mode
  this->uart_write_("N#", 2);
  this->uart_read_bytes_(discard, 2, 300);

  if (!this->samba_version_(ver_out, ver_size)) {
    ESP_LOGE(TAG, "SAM-BA version query failed - device not in bootloader mode?");
    return false;
  }
  return true;
}

bool EmonTxUpdate::samba_version_(char *ver_out, size_t ver_size) {
  this->uart_write_("V#", 2);

  // Read until a 50 ms gap. Non-printable bytes are read too, so they can't confuse later replies.
  size_t len = 0;
  uint8_t b;
  while (this->uart_read_bytes_(&b, 1, 50)) {
    if (b >= 0x20 && b <= 0x7E && len + 1 < ver_size)
      ver_out[len++] = static_cast<char>(b);
  }
  ver_out[len] = '\0';
  // The bootloader's version starts with 'v'; anything else comes from the application
  return ver_out[0] == 'v';
}

void EmonTxUpdate::samba_write_word_(uint32_t addr, uint32_t value) {
  char cmd[20];
  int len = snprintf(cmd, sizeof(cmd), "W%08" PRIX32 ",%08" PRIX32 "#", addr, value);
  this->uart_write_(cmd, len);
}

bool EmonTxUpdate::samba_read_word_(uint32_t addr, uint32_t &value_out) {
  char cmd[13];
  int len = snprintf(cmd, sizeof(cmd), "w%08" PRIX32 ",4#", addr);

  // Reading a register changes nothing, so an unanswered read is simply asked again
  for (uint8_t attempt = 1; attempt <= SAMBA_READ_ATTEMPTS; attempt++) {
    this->uart_write_(cmd, len);
    uint8_t buf[4];
    if (this->uart_read_bytes_(buf, sizeof(buf), 500)) {
      value_out = read_le32(buf);
      return true;
    }
    ESP_LOGW(TAG, "samba_read_word_ timeout (addr=0x%08" PRIX32 ", attempt %u of %u)", addr, attempt,
             SAMBA_READ_ATTEMPTS);
    this->uart_flush_rx_();
  }
  ESP_LOGE(TAG, "samba_read_word_ got no answer (addr=0x%08" PRIX32 ")", addr);
  return false;
}

bool EmonTxUpdate::samba_checksum_(uint32_t addr, uint32_t len, uint16_t &crc_out) {
  char cmd[20];
  int cmd_len = snprintf(cmd, sizeof(cmd), "Z%08" PRIX32 ",%08" PRIX32 "#", addr, len);

  // The reply is 'Z', the CRC as 8 hexadecimal digits, then "#\n\r". Asking again changes nothing.
  for (uint8_t attempt = 1; attempt <= SAMBA_READ_ATTEMPTS; attempt++) {
    this->uart_write_(cmd, cmd_len);
    char reply[13] = {};
    if (this->uart_read_bytes_(reinterpret_cast<uint8_t *>(reply), 12, 1000) && reply[0] == 'Z' && reply[9] == '#') {
      auto crc = parse_hex<uint32_t>(reply + 1, 8);
      if (crc.has_value()) {
        crc_out = static_cast<uint16_t>(*crc);
        return true;
      }
    }
    ESP_LOGW(TAG, "samba_checksum_ got no valid answer (addr=0x%08" PRIX32 ", attempt %u of %u)", addr, attempt,
             SAMBA_READ_ATTEMPTS);
    this->uart_flush_rx_();
  }
  ESP_LOGE(TAG, "samba_checksum_ failed (addr=0x%08" PRIX32 ")", addr);
  return false;
}

bool EmonTxUpdate::nvm_wait_ready_(uint32_t timeout_ms) {
  const uint32_t start = millis();
  while (millis() - start < timeout_ms) {
    uint32_t intflag = 0;
    if (!this->samba_read_word_(NVM_BASE + NVM_REG_INTFLAG, intflag))
      return false;
    if (intflag & NVM_INTFLAG_READY)
      return true;
  }
  ESP_LOGE(TAG, "NVM not ready (timeout %" PRIu32 " ms)", timeout_ms);
  return false;
}

bool EmonTxUpdate::nvm_command_(uint8_t cmd) {
  if (!this->nvm_wait_ready_())
    return false;
  this->samba_write_word_(NVM_BASE + NVM_REG_CTRLA, NVM_CMDEX_KEY | cmd);
  if (!this->nvm_wait_ready_())
    return false;

  uint32_t intflag = 0;
  if (!this->samba_read_word_(NVM_BASE + NVM_REG_INTFLAG, intflag))
    return false;
  if (intflag & NVM_INTFLAG_ERROR) {
    ESP_LOGE(TAG, "NVM command 0x%02X produced an error (INTFLAG=0x%08" PRIX32 ")", cmd, intflag);
    this->samba_write_word_(NVM_BASE + NVM_REG_INTFLAG, NVM_INTFLAG_ERROR);
    return false;
  }
  return true;
}

bool EmonTxUpdate::nvm_erase_row_(uint32_t row_byte_addr) {
  if (!this->nvm_wait_ready_())
    return false;
  this->samba_write_word_(NVM_BASE + NVM_REG_STATUS, NVM_STATUS_ERR_MASK);
  // ADDR takes a 16-bit word address
  this->samba_write_word_(NVM_BASE + NVM_REG_ADDR, row_byte_addr / 2u);
  if (!this->nvm_command_(NVM_CMD_ER)) {
    ESP_LOGE(TAG, "nvm_erase_row_ failed at 0x%08" PRIX32, row_byte_addr);
    return false;
  }
  return true;
}

bool EmonTxUpdate::nvm_write_page_(uint32_t page_idx, const uint8_t *data) {
  const uint32_t page_byte_addr = SAMD21_APP_ADDR + page_idx * SAMD21_PAGE_SIZE;

  if (!this->nvm_command_(NVM_CMD_PBC)) {
    ESP_LOGE(TAG, "nvm_write_page_ PBC failed at page %" PRIu32, page_idx);
    return false;
  }

  // With MANW=1 these writes only fill the page buffer; WP below programs it (datasheet section 22.8.7)
  ESP_LOGV(TAG, "  page %" PRIu32 " addr=0x%08" PRIX32 ": filling page buffer", page_idx, page_byte_addr);
  for (size_t i = 0; i < SAMD21_PAGE_SIZE; i += 4)
    this->samba_write_word_(page_byte_addr + i, read_le32(data + i));

  if (!this->nvm_wait_ready_()) {
    ESP_LOGE(TAG, "nvm_write_page_ wait-ready (pre-WP) timeout at page %" PRIu32, page_idx);
    return false;
  }
  // The last word write already set ADDR; set it again as BOSSA does
  this->samba_write_word_(NVM_BASE + NVM_REG_ADDR, page_byte_addr / 2u);
  if (!this->nvm_command_(NVM_CMD_WP)) {
    ESP_LOGE(TAG, "nvm_write_page_ WP failed at page %" PRIu32 " (addr 0x%08" PRIX32 ")", page_idx, page_byte_addr);
    return false;
  }
  ESP_LOGV(TAG, "  page %" PRIu32 " written OK", page_idx);
  return true;
}

void EmonTxUpdate::uart_flush_rx_() {
  uint8_t b;
  while (this->emontx_->available() > 0)
    this->emontx_->read_byte(&b);
}

void EmonTxUpdate::uart_write_(const char *data, size_t len) {
  this->emontx_->write_array(reinterpret_cast<const uint8_t *>(data), len);
}

// Runs on the flash task only, so it can block
bool EmonTxUpdate::uart_read_bytes_(uint8_t *buf, size_t len, uint32_t timeout_ms) {
  const uint32_t start = millis();
  size_t read = 0;
  while (read < len && millis() - start < timeout_ms) {
    if (this->emontx_->available() > 0 && this->emontx_->read_byte(&buf[read])) {
      read++;
    } else {
      delay(1);  // NOLINT
    }
  }
  return read == len;
}

}  // namespace esphome::emontx

#endif
