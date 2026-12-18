#pragma once

#ifdef USE_ESP32

#include <cstddef>
#include <cstdint>

namespace esphome::emontx {

// ATSAMD21J17 flash layout (BOSSA Device.cpp: ATSAMD21x17)
static constexpr uint32_t SAMD21_APP_ADDR = 0x00002000u;  // after the 8 KB bootloader
static constexpr uint32_t SAMD21_PAGE_SIZE = 64u;
static constexpr uint32_t SAMD21_PAGES_PER_ROW = 4u;                // pages per erase row
static constexpr size_t VERIFY_CHUNK_SIZE = 16 * SAMD21_PAGE_SIZE;  // flash checked per SAM-BA checksum command
static constexpr uint8_t SAMBA_READ_ATTEMPTS = 3;
// Answers of the main loop to the flash task asking for the UART
static constexpr uint32_t UART_GRANTED = 1;
static constexpr uint32_t UART_REFUSED = 2;          // times a register read is asked before giving up
static constexpr size_t FW_MAX_SIZE = 120u * 1024u;  // 128 KB flash minus the bootloader

// NVM controller registers, offsets from NVM_BASE (SAMD21 datasheet section 22)
static constexpr uint32_t NVM_BASE = 0x41004000u;
static constexpr uint8_t NVM_REG_CTRLA = 0x00u;
static constexpr uint8_t NVM_REG_CTRLB = 0x04u;
static constexpr uint8_t NVM_REG_INTFLAG = 0x14u;
static constexpr uint8_t NVM_REG_STATUS = 0x18u;
static constexpr uint8_t NVM_REG_ADDR = 0x1Cu;  // word address for the next command

static constexpr uint32_t NVM_CMDEX_KEY = 0xA500u;
static constexpr uint8_t NVM_CMD_ER = 0x02u;   // Erase Row
static constexpr uint8_t NVM_CMD_WP = 0x04u;   // Write Page
static constexpr uint8_t NVM_CMD_PBC = 0x44u;  // Page Buffer Clear
static constexpr uint32_t NVM_INTFLAG_READY = 1u << 0;
static constexpr uint32_t NVM_INTFLAG_ERROR = 1u << 1;
static constexpr uint32_t NVM_STATUS_ERR_MASK = 0x001Cu;   // PROGE | LOCKE | NVME, write 1 to clear
static constexpr uint32_t NVM_CTRLB_MANW_BIT = 1u << 7;    // manual page write
static constexpr uint32_t NVM_CTRLB_CACHE_BIT = 1u << 18;  // cache disable

// ARM Cortex-M software reset
static constexpr uint32_t ARM_AIRCR_ADDR = 0xE000ED0Cu;
static constexpr uint32_t ARM_AIRCR_RESET = 0x05FA0004u;

}  // namespace esphome::emontx

#endif
