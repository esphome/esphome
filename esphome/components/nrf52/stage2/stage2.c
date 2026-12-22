/*
 * Minimal stage2 loader for the no-SoftDevice Adafruit UF2 bootloader.
 *
 * Layout (see const.py and ota_stage2.py):
 *   0x0000-0x1000  MBR (owned by the Adafruit bootloader)
 *   0x1000-0x5000  this loader
 *   0x5000-0x78000 slot0, the running application (linked here)
 *   0x78000-0xEB000 slot1, an OTA image waiting to be copied to slot0
 *   0xEB000-0xEC000 metadata page with the pending image size and CRC32
 *   0xEC000-0xF4000 ESPHome preferences storage
 *   0xF4000-0x100000 Adafruit UF2 bootloader
 *
 * The Adafruit UF2 bootloader ignores the app CRC when the image was written
 * through UF2 (crc = 0), so changing slot0 behind it does not make it reject
 * this loader. A pending update is copied only after slot1 passes its CRC32
 * check, and the metadata is cleared only after the copy verifies. If the
 * device loses power or the copy fails, slot1 and the pending metadata remain
 * intact, so the next boot starts the copy again.
 */

typedef unsigned char uint8_t;
typedef unsigned int uint32_t;

#define FLASH_PAGE_SIZE 0x1000U
#define OTA_STAGE2_START 0x00001000U
#define OTA_SLOT0_START 0x00005000U
#define OTA_SLOT_SIZE 0x00073000U
#define OTA_SLOT1_START 0x00078000U
#define OTA_META_START 0x000EB000U
#define OTA_META_MAGIC 0x3241544FU /* little-endian "OTA2" */

#define RAM_START 0x20000000U
#define RAM_SIZE 0x00040000U

#define NVMC_READY (*(volatile uint32_t *) 0x4001E400U)
#define NVMC_CONFIG (*(volatile uint32_t *) 0x4001E504U)
#define NVMC_ERASEPAGE (*(volatile uint32_t *) 0x4001E508U)
#define NVMC_CONFIG_READ 0U
#define NVMC_CONFIG_WRITE 1U
#define NVMC_CONFIG_ERASE 2U

#define WDT_RUNSTATUS (*(volatile uint32_t *) 0x40010400U)
#define WDT_RR ((volatile uint32_t *) 0x40010600U)
#define WDT_RR_VALUE 0x6E524635U

#define POWER_GPREGRET (*(volatile uint32_t *) 0x4000051CU)
#define DFU_MAGIC_UF2_RESET 0x57U
#define SCB_VTOR (*(volatile uint32_t *) 0xE000ED08U)
#define SCB_AIRCR (*(volatile uint32_t *) 0xE000ED0CU)
#define SYST_CSR (*(volatile uint32_t *) 0xE000E010U)
#define NVIC_ICER ((volatile uint32_t *) 0xE000E180U)
#define NVIC_ICPR ((volatile uint32_t *) 0xE000E280U)
#define AIRCR_SYSRESETREQ 0x05FA0004U

extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;

void Reset_Handler(void);
void Default_Handler(void);
void main(void);
static void enter_recovery(void) __attribute__((noreturn));
static void boot_image(uint32_t base) __attribute__((noreturn));

__attribute__((section(".isr_vector"), used)) const uint32_t g_vector_table[64] = {
    (uint32_t) &_estack,
    (uint32_t) Reset_Handler,
    [2 ... 63] = (uint32_t) Default_Handler,
};

void *memcpy(void *dest, const void *src, unsigned int count) {
  uint8_t *d = (uint8_t *) dest;
  const uint8_t *s = (const uint8_t *) src;
  while (count-- != 0U) {
    *d++ = *s++;
  }
  return dest;
}

void *memset(void *dest, int value, unsigned int count) {
  uint8_t *d = (uint8_t *) dest;
  while (count-- != 0U) {
    *d++ = (uint8_t) value;
  }
  return dest;
}

static void watchdog_feed(void) {
  if ((WDT_RUNSTATUS & 1U) != 0U) {
    for (uint32_t i = 0; i < 8U; i++) {
      WDT_RR[i] = WDT_RR_VALUE;
    }
  }
}

static uint32_t crc32_update(uint32_t crc, const volatile uint8_t *data, uint32_t len) {
  for (uint32_t i = 0; i < len; i++) {
    if ((i & 0xFFFU) == 0U) {
      watchdog_feed();
    }
    crc ^= (uint32_t) data[i];
    for (uint32_t bit = 0; bit < 8U; bit++) {
      crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
  }
  return crc;
}

static uint32_t crc32_flash(uint32_t address, uint32_t len) {
  return crc32_update(0xFFFFFFFFU, (const volatile uint8_t *) address, len) ^ 0xFFFFFFFFU;
}

static void flash_wait_ready(void) {
  while ((NVMC_READY & 1U) == 0U) {
  }
}

static void flash_erase_page(uint32_t address) {
  watchdog_feed();
  flash_wait_ready();
  NVMC_CONFIG = NVMC_CONFIG_ERASE;
  flash_wait_ready();
  NVMC_ERASEPAGE = address;
  flash_wait_ready();
  NVMC_CONFIG = NVMC_CONFIG_READ;
  __asm__ volatile("dsb" ::: "memory");
  watchdog_feed();
}

static void flash_write_words(uint32_t address, const uint32_t *words, uint32_t count) {
  flash_wait_ready();
  NVMC_CONFIG = NVMC_CONFIG_WRITE;
  for (uint32_t i = 0; i < count; i++) {
    flash_wait_ready();
    *(volatile uint32_t *) (address + (i << 2)) = words[i];
    __asm__ volatile("dmb" ::: "memory");
  }
  flash_wait_ready();
  NVMC_CONFIG = NVMC_CONFIG_READ;
  __asm__ volatile("dsb" ::: "memory");
  watchdog_feed();
}

static uint8_t page_buffer[FLASH_PAGE_SIZE] __attribute__((aligned(4)));

static int image_valid(uint32_t base, uint32_t size, uint32_t link_base) {
  uint32_t sp = *(volatile uint32_t *) base;
  uint32_t reset = *(volatile uint32_t *) (base + 4U);
  if (sp < RAM_START || sp > RAM_START + RAM_SIZE || (sp & 3U) != 0U) {
    return 0;
  }
  if ((reset & 1U) == 0U) {
    return 0;
  }
  uint32_t entry = reset & ~1U;
  return entry >= link_base && entry < link_base + size;
}

static void clear_metadata(void) { flash_erase_page(OTA_META_START); }

static int copy_image(uint32_t size, uint32_t expected_crc) {
  uint32_t pages = (size + FLASH_PAGE_SIZE - 1U) >> 12;
  for (uint32_t page = 0; page < pages; page++) {
    flash_erase_page(OTA_SLOT0_START + (page << 12));
  }

  uint32_t offset = 0U;
  while (offset < size) {
    uint32_t chunk = size - offset;
    if (chunk > FLASH_PAGE_SIZE) {
      chunk = FLASH_PAGE_SIZE;
    }
    const volatile uint8_t *src = (const volatile uint8_t *) (OTA_SLOT1_START + offset);
    for (uint32_t i = 0; i < chunk; i++) {
      page_buffer[i] = src[i];
    }
    flash_write_words(OTA_SLOT0_START + offset, (const uint32_t *) page_buffer, chunk >> 2);
    offset += chunk;
  }

  return crc32_flash(OTA_SLOT0_START, size) == expected_crc;
}

static void boot_jump(uint32_t base) __attribute__((noinline, noreturn));
static void boot_jump(uint32_t base) {
  register uint32_t base_reg __asm__("r0") = base;
  __asm__ volatile("ldr r1, [%0]\n\t"
                   "ldr r2, [%0, #4]\n\t"
                   "movs r3, #0\n\t"
                   "msr control, r3\n\t"
                   "msr basepri, r3\n\t"
                   "msr faultmask, r3\n\t"
                   "msr msp, r1\n\t"
                   "movs r3, #0xff\n\t"
                   "sxtb r3, r3\n\t"
                   "mov lr, r3\n\t"
                   "movs r3, #0\n\t"
                   "msr primask, r3\n\t"
                   "bx r2\n\t"
                   :
                   : "r"(base_reg)
                   : "r1", "r2", "r3", "memory");
  __builtin_unreachable();
}

static void boot_image(uint32_t base) {
  __asm__ volatile("cpsid i" ::: "memory");
  for (uint32_t i = 0; i < 8U; i++) {
    NVIC_ICER[i] = 0xFFFFFFFFU;
    NVIC_ICPR[i] = 0xFFFFFFFFU;
  }
  SYST_CSR = 0U;
  SCB_VTOR = base;
  __asm__ volatile("dsb\n\tisb" ::: "memory");
  boot_jump(base);
}

static void enter_recovery(void) {
  POWER_GPREGRET = DFU_MAGIC_UF2_RESET;
  __asm__ volatile("dsb" ::: "memory");
  SCB_AIRCR = AIRCR_SYSRESETREQ;
  __asm__ volatile("dsb" ::: "memory");
  for (;;) {
  }
}

void Default_Handler(void) { enter_recovery(); }

void Reset_Handler(void) {
  __asm__ volatile("cpsid i" ::: "memory");
  // The Adafruit bootloader does not point VTOR at the app it starts. Use this
  // loader's vector table until boot_image() switches to slot0.
  SCB_VTOR = OTA_STAGE2_START;
  __asm__ volatile("dsb\n\tisb" ::: "memory");
  uint32_t *src = &_sidata;
  uint32_t *dst = &_sdata;
  while (dst < &_edata) {
    *dst++ = *src++;
  }
  dst = &_sbss;
  while (dst < &_ebss) {
    *dst++ = 0U;
  }
  main();
  for (;;) {
  }
}

void main(void) {
  watchdog_feed();
  volatile uint32_t *meta = (volatile uint32_t *) OTA_META_START;
  uint32_t magic = meta[3];
  if (magic == OTA_META_MAGIC) {
    uint32_t size = meta[0];
    uint32_t crc = meta[1];
    if (size != 0U && size <= OTA_SLOT_SIZE && (size & 3U) == 0U &&
        image_valid(OTA_SLOT1_START, size, OTA_SLOT0_START) && crc32_flash(OTA_SLOT1_START, size) == crc) {
      int copied = copy_image(size, crc);
      if (copied && image_valid(OTA_SLOT0_START, size, OTA_SLOT0_START)) {
        clear_metadata();
        boot_image(OTA_SLOT0_START);
      }
      enter_recovery();
    }
    clear_metadata();
  }

  if (image_valid(OTA_SLOT0_START, OTA_SLOT_SIZE, OTA_SLOT0_START)) {
    boot_image(OTA_SLOT0_START);
  }
  enter_recovery();
}
