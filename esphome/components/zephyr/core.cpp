#ifdef USE_ZEPHYR

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/defines.h"

namespace esphome {

// HAL functions live in hal.cpp.

Mutex::Mutex() {
  auto *mutex = new k_mutex();
  this->handle_ = mutex;
  k_mutex_init(mutex);
}
Mutex::~Mutex() { delete static_cast<k_mutex *>(this->handle_); }
void Mutex::lock() { k_mutex_lock(static_cast<k_mutex *>(this->handle_), K_FOREVER); }
bool Mutex::try_lock() { return k_mutex_lock(static_cast<k_mutex *>(this->handle_), K_NO_WAIT) == 0; }
void Mutex::unlock() { k_mutex_unlock(static_cast<k_mutex *>(this->handle_)); }

IRAM_ATTR InterruptLock::InterruptLock() {
#ifdef USE_ZEPHYR_DWT_MICROS
  micros();  // Unlocked, so it catches up any sleep before timestamps are taken under the lock
#endif
  state_ = irq_lock();
}
IRAM_ATTR InterruptLock::~InterruptLock() { irq_unlock(state_); }

// Zephyr LwIPLock is defined inline as a no-op in helpers.h

bool random_bytes(uint8_t *data, size_t len) {
  // CSPRNG_ENABLED follows a hardware entropy driver; sys_rand_get() would fall back to the cycle counter
#ifdef CONFIG_CSPRNG_ENABLED
  return sys_csrand_get(data, len) == 0;
#else
  // Links only with CONFIG_TEST_RANDOM_GENERATOR, which a variant must allow and the build warns about
  sys_rand_get(data, len);
  return true;
#endif
}

#ifdef USE_NRF52
void get_mac_address_raw(uint8_t *mac) {  // NOLINT(readability-non-const-parameter)
  // The top two bits of a random static address are set
  put_be16(mac, NRF_FICR->DEVICEADDR[1] | 0xC000);
  put_be32(mac + 2, NRF_FICR->DEVICEADDR[0]);
}
#endif
}  // namespace esphome

void setup();
void loop();

int main() {
  setup();
  while (true) {
    loop();
  }
  return 0;
}

#endif
