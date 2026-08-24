// RTL8720D: LibreTiny's micros() adds SysTick to the tick count and goes back up to 1 ms after a tick missed while
// interrupts are masked, so micros() reads a free-running 1 MHz hardware timer (TIM4) instead. Its 16-bit count wraps
// every 65.5 ms; the 32.768 kHz system timer tells how many wraps passed between two reads. LibreTiny's
// delayMicroseconds() takes half the requested time up to 100 us, so it counts SysTick cycles instead. The DWT cycle
// counter does not run on this chip. Linked with -Wl,--wrap (TIME_WRAPS in __init__.py).

#ifdef USE_LIBRETINY_VARIANT_RTL8720D

#include <stdint.h>
#include <ameba_soc.h>

#define US_TIMER TIM4
#define US_TIMER_WRAP 0x10000UL
#define SYSTEM_TIMER TIMM00  // 32.768 kHz, started by the ROM

// Interrupt handlers call these, so they live in RAM like IRAM_ATTR (hal.h)
#define RTL8720D_RAM_TEXT __attribute__((noinline, section(".sram.text")))

static uint32_t last_ticks;
static uint32_t now_us;
static uint16_t last_count;

// Before any C++ static constructor that might read micros()
__attribute__((constructor(101))) static void start_us_timer(void) {
  RTIM_TimeBaseInitTypeDef init;
  RCC_PeriphClockCmd(APBPeriph_GTIMER, APBPeriph_GTIMER_CLOCK, ENABLE);
  RTIM_TimeBaseStructInit(&init);
  init.TIM_Idx = 4;
  init.TIM_Prescaler = 40 - 1;  // 40 MHz crystal
  init.TIM_Period = US_TIMER_WRAP - 1;
  RTIM_TimeBaseInit(US_TIMER, &init, TIMER4_IRQ, NULL, 0);
  RTIM_Cmd(US_TIMER, ENABLE);
  last_count = (uint16_t) US_TIMER->CNT;
  last_ticks = SYSTEM_TIMER->CNT;
}

RTL8720D_RAM_TEXT unsigned long __wrap_micros(void) {  // NOLINT(readability-identifier-naming)
  const uint32_t primask = __get_PRIMASK();
  __disable_irq();
  const uint32_t ticks = SYSTEM_TIMER->CNT;
  const uint16_t count = (uint16_t) US_TIMER->CNT;
  uint32_t elapsed = (uint16_t) (count - last_count);
  // 1000000 / 32768 = 15625 / 512
  const uint64_t coarse = ((uint64_t) (uint32_t) (ticks - last_ticks) * 15625) >> 9;
  // Whole wraps, rounded to the nearest: the two timers do not run off the same clock
  if (coarse > elapsed)
    elapsed += (uint32_t) (coarse - elapsed + US_TIMER_WRAP / 2) & ~(US_TIMER_WRAP - 1);
  last_ticks = ticks;
  last_count = count;
  now_us += elapsed;
  const uint32_t us = now_us;
  __set_PRIMASK(primask);
  return us;
}

RTL8720D_RAM_TEXT void __wrap_delayMicroseconds(unsigned int us) {  // NOLINT(readability-identifier-naming)
  // SysTick counts down from its reload value once per 1 ms tick
  const uint32_t period = SysTick->LOAD + 1;
  uint64_t remaining = (uint64_t) us * (period / 1000);
  uint32_t last = SysTick->VAL;
  while (remaining > 0) {
    const uint32_t now = SysTick->VAL;
    const uint32_t elapsed = now <= last ? last - now : last + period - now;
    if (elapsed >= remaining)
      break;
    remaining -= elapsed;
    last = now;
  }
}

#endif  // USE_LIBRETINY_VARIANT_RTL8720D
