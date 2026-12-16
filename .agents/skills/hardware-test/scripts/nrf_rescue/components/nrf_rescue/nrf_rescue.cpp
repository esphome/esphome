// Test-only rescue for nRF52 boards with the Adafruit UF2 bootloader. See README.md.
//
// Every path that can leave a board without a working USB port ends in the bootloader's serial DFU mode
// (GPREGRET 0x57, which the bootloader keeps waiting in while USB is mounted):
//  - a deadline timer on RTC2 (own interrupt, independent of the main loop and of the kernel timer),
//  - a fatal error, when the logger's k_sys_fatal_error_handler calls nrf_rescue_fatal() (logger-hook.patch),
//  - a watchdog or CPU lockup reset (RESETREAS checked at the EARLY init level, before anything else runs).
// The failing boot leaves its record in .noinit RAM and asks for a plain reset; the same image then boots once
// more, copies the record to a flash page at EARLY init and enters the bootloader. The next image that runs this
// component prints the flash record on its log port every report_every seconds.
#include "nrf_rescue.h"

#include "esphome/core/application.h"
#include "esphome/core/log.h"
// Zephyr only; no platform define in the guard, so the nRF52 clang-tidy grep leaves this kit alone
#if __has_include(<zephyr/init.h>)
#ifdef NRF_RESCUE_LOG_TAIL
#include "esphome/components/logger/logger.h"
#endif

#include <zephyr/init.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/version.h>
#include <nrfx.h>

#if !defined(USE_BOOTLOADER_ADAFRUIT) || !defined(NRF52840_XXAA)
#error "nrf_rescue needs an nRF52840 with the Adafruit UF2 bootloader (its DFU magic and flash layout)"
#endif

#include <cstddef>
#include <cstring>

// NOLINTBEGIN: bench-only rescue hooks with retained RAM, raw registers and Zephyr init entries

namespace esphome::nrf_rescue {

static constexpr uint32_t RAM_MAGIC = 0x52534355;    // "RSCU"
static constexpr uint32_t FLASH_MAGIC = 0x52534346;  // "RSCF"
static constexpr uint8_t DFU_MAGIC_UF2_RESET = 0x57;
static constexpr uint32_t RTC_HZ = 8;
static constexpr int NUM_EVENTS = 32;
static constexpr int NUM_STACKS = 10;
static constexpr int LOG_TAIL = 768;

enum Why : uint32_t {
  WHY_NONE = 0,
  WHY_DEADLINE = 1,
  WHY_FATAL = 2,  // nrf_rescue_fatal() from the patched logger handler
  WHY_DOG = 4,
  WHY_LOCKUP = 5,
  WHY_BOOTS = 6,  // max_boots resets in a row without a power cycle (a crash loop the logger does not report)
};

struct Event {
  uint32_t t_ms;
  uint32_t tid;
  uint32_t arg;
  int32_t sp_free;  // bytes between the stack pointer and the current thread's stack start
  uint16_t code;
  uint16_t isr;
};

struct StackInfo {
  char name[16];
  uint32_t tid;
  uint32_t start;
  uint32_t size;
  uint32_t unused_min;
};

struct Fatal {
  uint32_t valid;
  uint32_t reason;
  uint32_t r0, r1, r2, r3, r12, lr, pc, xpsr;
  uint32_t cfsr, hfsr, mmfar, bfar, psp, msp;
  uint32_t tid, stack_start, stack_size;
  uint32_t t_ms;
  char thread[16];
};

struct Ram {
  uint32_t magic;
  uint32_t boot_count;
  uint32_t config_hash;  // boot_count only carries over within the image that counted it
  uint32_t pending;
  uint32_t boot_rr;
  uint32_t uptime_ms;
  uint32_t ticks;
  uint32_t ev_count;
  uint32_t isr_stack_unused_min;
  uint32_t stacks_full;  // a thread found no free slot in stacks[]
  Fatal fatal;
  Event ev[NUM_EVENTS];
  StackInfo stacks[NUM_STACKS];
  uint32_t log_pos;  // total bytes written to log_tail
  char log_tail[LOG_TAIL];
};

struct FlashHdr {
  uint32_t magic;
  uint32_t seq;
  uint32_t why;
  uint32_t rr;
  uint32_t config_hash;
};
struct FlashRec : FlashHdr {
  Ram ram;
};
static_assert(sizeof(FlashRec) <= 4096, "record must fit one flash page");
static_assert(sizeof(Ram) % 4 == 0 && sizeof(FlashHdr) % 4 == 0, "word writes");

}  // namespace esphome::nrf_rescue

using namespace esphome::nrf_rescue;  // NOLINT

extern "C" {
__attribute__((section(".noinit"))) Ram nrf_rescue_ram;  // NOLINT
extern char z_interrupt_stacks[];                        // NOLINT
}

static Ram &R = nrf_rescue_ram;     // NOLINT
static k_tid_t main_tid = nullptr;  // NOLINT

static const FlashRec *flash_rec() { return reinterpret_cast<const FlashRec *>(NRF_RESCUE_FLASH_PAGE); }

static void nvmc_wait() {
  while (NRF_NVMC->READY == 0) {
  }
}

static void flash_write(uint32_t offset, const void *data, size_t len) {
  const uint32_t *src = static_cast<const uint32_t *>(data);
  volatile uint32_t *dst = reinterpret_cast<volatile uint32_t *>(NRF_RESCUE_FLASH_PAGE + offset);
  for (size_t i = 0; i < len / 4; i++) {
    dst[i] = src[i];
    nvmc_wait();
  }
}

static void persist(uint32_t why, uint32_t rr) {
  FlashHdr hdr;  // the Ram part is written straight from .noinit
  const FlashRec *old = flash_rec();
  hdr.magic = FLASH_MAGIC;
  hdr.seq = (old->magic == FLASH_MAGIC ? old->seq : 0) + 1;
  hdr.why = why;
  hdr.rr = rr;
  hdr.config_hash = esphome::App.get_config_hash();

  NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
  nvmc_wait();
  NRF_NVMC->ERASEPAGE = NRF_RESCUE_FLASH_PAGE;
  nvmc_wait();
  NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
  nvmc_wait();
  // header (with the magic) last, so an interrupted write leaves no valid record
  flash_write(sizeof(FlashHdr), &R, sizeof(Ram));
  flash_write(0, &hdr, sizeof(FlashHdr));
  NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
  nvmc_wait();
}

[[noreturn]] static void enter_bootloader() {
  NRF_POWER->GPREGRET = DFU_MAGIC_UF2_RESET;
  NVIC_SystemReset();
  while (true) {
  }
}

// EARLY: after .bss/.data init, before the kernel and every driver. .noinit is untouched.
static int rescue_early() {
  const uint32_t rr = NRF_POWER->RESETREAS;
  NRF_POWER->RESETREAS = rr;  // write 1 to clear, or a stale DOG bit would send every later boot to DFU
  uint32_t why = WHY_NONE;
  if (rr & POWER_RESETREAS_DOG_Msk) {
    why = WHY_DOG;
  } else if (rr & POWER_RESETREAS_LOCKUP_Msk) {
    why = WHY_LOCKUP;
  }
  const bool ram_ok = R.magic == RAM_MAGIC && rr != 0;  // RESETREAS 0: power-on, RAM is random
  const uint32_t hash = esphome::App.get_config_hash();
  const bool same_image = ram_ok && R.config_hash == hash;
  if (ram_ok && R.pending != WHY_NONE)
    why = R.pending;
#if NRF_RESCUE_MAX_BOOTS > 0
  if (why == WHY_NONE && same_image && R.boot_count >= NRF_RESCUE_MAX_BOOTS)
    why = WHY_BOOTS;
#endif
  if (why != WHY_NONE) {
    if (!ram_ok)
      memset(&R, 0, sizeof(R));
    persist(why, rr);
    R.magic = 0;
    enter_bootloader();
  }
  const uint32_t boots = same_image ? R.boot_count : 0;
  memset(&R, 0, sizeof(R));
  R.magic = RAM_MAGIC;
  R.config_hash = hash;
  R.boot_count = boots + 1;
  R.boot_rr = rr;
  R.isr_stack_unused_min = UINT32_MAX;
  return 0;
}
SYS_INIT(rescue_early, EARLY, 0);

#ifdef NRF_RESCUE_STACK_INFO
static void sample_thread(const struct k_thread *thread, void *) {
  size_t unused = 0;
  if (k_thread_stack_space_get(thread, &unused) != 0)
    return;
  int slot = -1;
  for (int i = 0; i < NUM_STACKS; i++) {
    if (R.stacks[i].tid == reinterpret_cast<uint32_t>(thread)) {
      slot = i;
      break;
    }
    if (R.stacks[i].tid == 0 && slot < 0) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    R.stacks_full = 1;
    return;
  }
  StackInfo &s = R.stacks[slot];
  if (s.tid == 0) {
    s.tid = reinterpret_cast<uint32_t>(thread);
    s.start = thread->stack_info.start;
    s.size = thread->stack_info.size;
    s.unused_min = UINT32_MAX;
    const char *name = k_thread_name_get(const_cast<k_tid_t>(thread));
    strncpy(s.name, name ? name : "?", sizeof(s.name) - 1);
  }
  if (unused < s.unused_min)
    s.unused_min = unused;
}

static void sample_isr_stack() {
  const uint32_t *p = reinterpret_cast<const uint32_t *>(z_interrupt_stacks);
  uint32_t unused = 0;
  while (unused < CONFIG_ISR_STACK_SIZE && p[unused / 4] == 0xAAAAAAAA)
    unused += 4;
  if (unused < R.isr_stack_unused_min)
    R.isr_stack_unused_min = unused;
}
#endif

static void rtc2_isr(const void *) {
  NRF_RTC2->EVENTS_TICK = 0;
  R.ticks++;
  R.uptime_ms = k_uptime_get_32();
#ifdef NRF_RESCUE_STACK_INFO
  k_thread_foreach(sample_thread, nullptr);
  sample_isr_stack();
#endif
#if NRF_RESCUE_DEADLINE_S > 0
  if (R.ticks >= NRF_RESCUE_DEADLINE_S * RTC_HZ) {
#ifdef NRF_RESCUE_KEEP_RECORD
    R.magic = 0;
    enter_bootloader();
#else
    R.pending = WHY_DEADLINE;
    NVIC_SystemReset();
#endif
  }
#endif
}

// POST_KERNEL: the clock driver has started the LF clock that RTC2 counts
static int rescue_timer() {
  NRF_RTC2->TASKS_STOP = 1;
  NRF_RTC2->TASKS_CLEAR = 1;
  NRF_RTC2->PRESCALER = 32768 / RTC_HZ - 1;
  NRF_RTC2->EVENTS_TICK = 0;
  NRF_RTC2->INTENSET = RTC_INTENSET_TICK_Msk;
  IRQ_CONNECT(RTC2_IRQn, 1, rtc2_isr, nullptr, 0);
  irq_enable(RTC2_IRQn);
  NRF_RTC2->TASKS_START = 1;
  return 0;
}
SYS_INIT(rescue_timer, POST_KERNEL, 0);

extern "C" void nrf_rescue_event(uint16_t code, uint32_t arg) {
  if (R.magic != RAM_MAGIC)
    return;
  // codes 5+ are per-log-line probes: only foreign threads and ISRs are interesting
  if (code >= 5 && !k_is_in_isr() && k_current_get() == main_tid)
    return;
  unsigned key = irq_lock();
  Event &e = R.ev[R.ev_count % NUM_EVENTS];
  R.ev_count++;
  irq_unlock(key);
  e.t_ms = k_uptime_get_32();
  e.tid = reinterpret_cast<uint32_t>(k_current_get());
  e.arg = arg;
  k_tid_t cur = k_current_get();
  e.sp_free = k_is_in_isr() ? 0 : static_cast<int32_t>(__get_PSP() - cur->stack_info.start);
  e.code = code;
  e.isr = k_is_in_isr() ? 1 : 0;
}

extern "C" void nrf_rescue_fatal(unsigned int reason, const void *esf_v) {
  if (R.pending == WHY_FATAL)
    return;  // a fault while sampling below: keep the first record
  Fatal &f = R.fatal;
  f.valid = 1;
  f.reason = reason;
  f.t_ms = k_uptime_get_32();
#if KERNEL_VERSION_NUMBER >= 0x030700  // Zephyr 3.7 renamed z_arch_esf_t to struct arch_esf
  const auto *esf = static_cast<const struct arch_esf *>(esf_v);
#else
  const auto *esf = static_cast<const z_arch_esf_t *>(esf_v);
#endif
  if (esf != nullptr) {
    f.r0 = esf->basic.a1;
    f.r1 = esf->basic.a2;
    f.r2 = esf->basic.a3;
    f.r3 = esf->basic.a4;
    f.r12 = esf->basic.ip;
    f.lr = esf->basic.lr;
    f.pc = esf->basic.pc;
    f.xpsr = esf->basic.xpsr;
  }
  f.cfsr = SCB->CFSR;
  f.hfsr = SCB->HFSR;
  f.mmfar = SCB->MMFAR;
  f.bfar = SCB->BFAR;
  f.psp = __get_PSP();
  f.msp = __get_MSP();
  k_tid_t t = k_current_get();
  f.tid = reinterpret_cast<uint32_t>(t);
  f.stack_start = t->stack_info.start;
  f.stack_size = t->stack_info.size;
  const char *name = k_thread_name_get(t);
  strncpy(f.thread, name ? name : "?", sizeof(f.thread) - 1);
  R.pending = WHY_FATAL;
#ifdef NRF_RESCUE_STACK_INFO
  k_thread_foreach_unlocked(sample_thread, nullptr);
  sample_isr_stack();
#endif
}

namespace esphome::nrf_rescue {

ESPHOME_LOG_TAG(TAG, "rescue");

#ifdef NRF_RESCUE_LOG_TAIL
static void log_tail_cb(void *, uint8_t, const char *tag, const char *msg, size_t len) {
  if (tag != nullptr && strcmp(tag, "rescue") == 0)  // its own reports would crowd out the new run's lines
    return;
  for (size_t i = 0; i < len; i++) {
    char c = msg[i];
    if (c == '\033') {  // drop color codes: skip to the 'm'
      while (i < len && msg[i] != 'm')
        i++;
      continue;
    }
    R.log_tail[R.log_pos % LOG_TAIL] = c;
    R.log_pos++;
  }
  R.log_tail[R.log_pos % LOG_TAIL] = '\n';
  R.log_pos++;
}
#endif

void NrfRescue::setup() {
  main_tid = k_current_get();
#ifdef NRF_RESCUE_LOG_TAIL
  logger::global_logger->add_log_callback(nullptr, log_tail_cb);
#endif
}

static const char *why_str(uint32_t why) {
  switch (why) {
    case WHY_DEADLINE:
      return "deadline";
    case WHY_FATAL:
      return "fatal";
    case WHY_DOG:
      return "watchdog";
    case WHY_LOCKUP:
      return "lockup";
    case WHY_BOOTS:
      return "max_boots";
    default:
      return "?";
  }
}

// One short line per call, so a burst never overflows the 1 KB CDC ring
bool NrfRescue::print_line_(int line) {
  const FlashRec *rec = flash_rec();
  if (line == 0) {
    ESP_LOGI(TAG, "RESCUE live up=%u ms boot=%u boot_rr=0x%x deadline=%u s ev=%u isr_unused_min=%u", R.uptime_ms,
             R.boot_count, R.boot_rr, (unsigned) NRF_RESCUE_DEADLINE_S, R.ev_count, R.isr_stack_unused_min);
    return true;
  }
  if (rec->magic != FLASH_MAGIC) {
    if (line == 1) {
      ESP_LOGI(TAG, "RESCUE no record at 0x%x", (unsigned) NRF_RESCUE_FLASH_PAGE);
    }
    return line < 1;
  }
  const Ram &r = rec->ram;
  int n = line - 1;
  if (n == 0) {
    ESP_LOGI(TAG, "RESCUE rec seq=%u why=%s rr=0x%x hash=0x%08x up=%u ms boot=%u boot_rr=0x%x ticks=%u ev=%u", rec->seq,
             why_str(rec->why), rec->rr, rec->config_hash, r.uptime_ms, r.boot_count, r.boot_rr, r.ticks, r.ev_count);
    return true;
  }
  const Fatal &f = r.fatal;
  if (n == 1) {
    ESP_LOGI(TAG, "RESCUE fatal valid=%u reason=%u t=%u pc=0x%08x lr=0x%08x xpsr=0x%08x thread=%s tid=0x%x", f.valid,
             f.reason, f.t_ms, f.pc, f.lr, f.xpsr, f.thread, f.tid);
    return true;
  }
  if (n == 2) {
    ESP_LOGI(TAG, "RESCUE fatal cfsr=0x%08x hfsr=0x%08x mmfar=0x%08x bfar=0x%08x psp=0x%08x msp=0x%08x stack=0x%x+%u",
             f.cfsr, f.hfsr, f.mmfar, f.bfar, f.psp, f.msp, f.stack_start, f.stack_size);
    return true;
  }
  if (n == 3) {
    ESP_LOGI(TAG, "RESCUE fatal r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x r12=0x%08x isr_unused_min=%u", f.r0, f.r1, f.r2,
             f.r3, f.r12, r.isr_stack_unused_min);
    return true;
  }
  n -= 4;
  if (n < NUM_STACKS) {
    const StackInfo &s = r.stacks[n];
    if (s.tid != 0) {
      ESP_LOGI(TAG, "RESCUE stack %s tid=0x%x start=0x%x size=%u unused_min=%u", s.name, s.tid, s.start, s.size,
               s.unused_min);
    }
    if (n == NUM_STACKS - 1 && r.stacks_full) {
      ESP_LOGI(TAG, "RESCUE stack slots full: threads beyond %d not sampled", NUM_STACKS);
    }
    return true;
  }
  n -= NUM_STACKS;
  if (n < NUM_EVENTS) {
    uint32_t count = r.ev_count < NUM_EVENTS ? r.ev_count : NUM_EVENTS;
    if ((uint32_t) n < count) {
      const Event &e = r.ev[(r.ev_count - count + n) % NUM_EVENTS];
      ESP_LOGI(TAG, "RESCUE ev t=%u code=%u arg=0x%x tid=0x%x isr=%u sp_free=%d", e.t_ms, e.code, e.arg, e.tid, e.isr,
               (int) e.sp_free);
    }
    return true;
  }
  n -= NUM_EVENTS;
  // log tail in 96-byte chunks, oldest first
  static constexpr int CHUNK = 96;
  uint32_t have = r.log_pos < LOG_TAIL ? r.log_pos : LOG_TAIL;
  uint32_t first = r.log_pos - have;
  if ((uint32_t) n * CHUNK >= have)
    return false;
  char buf[CHUNK + 1];
  uint32_t len = 0;
  for (uint32_t i = n * CHUNK; i < have && len < CHUNK; i++) {
    char c = r.log_tail[(first + i) % LOG_TAIL];
    buf[len++] = (c == '\n') ? '|' : (c < 32 ? '.' : c);
  }
  buf[len] = 0;
  ESP_LOGI(TAG, "RESCUE tail %02d %s", n, buf);
  return true;
}

void NrfRescue::loop() {
  const uint32_t now = App.get_loop_component_start_time();
#if defined(NRF_RESCUE_SELF_TEST_FAULT) || defined(NRF_RESCUE_SELF_TEST_HANG)
  if (now > 10000) {
    ESP_LOGW(TAG, "RESCUE self test now");
    delay(200);  // NOLINT: let the warning reach the port before the self test
#ifdef NRF_RESCUE_SELF_TEST_FAULT
    volatile uint32_t *bad = reinterpret_cast<volatile uint32_t *>(0xFFFFFFF0);
    *bad = 1;
#else
    irq_lock();
    while (true) {
    }
#endif
  }
#endif
  if (this->report_line_ < 0) {
    if (now - this->last_report_ < NRF_RESCUE_REPORT_EVERY_S * 1000U)
      return;
    this->last_report_ = now;
    this->report_line_ = 0;
  }
  // one line every 50 ms
  if (now - this->last_line_ < 50)
    return;
  this->last_line_ = now;
  if (!this->print_line_(this->report_line_)) {
    ESP_LOGI(TAG, "RESCUE end");
    this->report_line_ = -1;
    return;
  }
  this->report_line_++;
}

}  // namespace esphome::nrf_rescue
// NOLINTEND
#endif
