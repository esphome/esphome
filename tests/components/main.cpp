#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <thread>

#include "esphome/components/logger/logger.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

/*
This special main.cpp replaces the default one.
It will run all the Google Tests found in all compiled cpp files and then exit with the result
See README.md for more information
*/

// Auto generated code by esphome
// ========== AUTO GENERATED INCLUDE BLOCK BEGIN ===========
// ========== AUTO GENERATED INCLUDE BLOCK END ==========="

void original_setup() {
  // This function won't be run.

  // ========== AUTO GENERATED CODE BEGIN ===========
  // =========== AUTO GENERATED CODE END ============
}

#ifdef ESPHOME_FAKE_CLOCK  // Not set when clang-tidy checks this file for a real board
// The real clock plus skipped time. On the main thread delay() skips instead of sleeping, and each read skips a little
// so a loop that spins until a deadline ends soon. Other threads sleep for real.
namespace esphome {

static constexpr uint64_t CLOCK_READ_US = 10;
static std::atomic<uint64_t> skipped_us{0};

static uint64_t now_us() {
  if (is_main_loop_thread())
    skipped_us += CLOCK_READ_US;
  const auto real = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::microseconds>(real).count() + skipped_us;
}

static void skip_us(uint64_t us) {
  if (is_main_loop_thread()) {
    skipped_us += us;
  } else {
    std::this_thread::sleep_for(std::chrono::microseconds(us));
  }
}

uint32_t micros() { return static_cast<uint32_t>(now_us()); }
uint32_t millis() { return static_cast<uint32_t>(now_us() / 1000); }
uint64_t millis_64() { return now_us() / 1000; }
void delay(uint32_t ms) { skip_us(ms * 1000ULL); }
void delayMicroseconds(uint32_t us) { skip_us(us); }

}  // namespace esphome
#endif  // ESPHOME_FAKE_CLOCK

// The loop clock and current component one test moves must not leak into the next, like CORE.reset() in Python
class ResetAppListener : public ::testing::EmptyTestEventListener {
  void OnTestStart(const ::testing::TestInfo &) override {
    esphome::LoopBlockingGuard reset{nullptr, nullptr, 0};
    // Entities of the same kind share preference keys, so a value an earlier test saved would be restored
    if (esphome::global_preferences != nullptr)
      esphome::global_preferences->reset();
    this->high_frequency_at_start_ = esphome::HighFrequencyLoopRequester::is_high_frequency();
  }

  // Fail only the test that left the fast loop on, so a leak points at its culprit
  void OnTestEnd(const ::testing::TestInfo &info) override {
    if (!this->high_frequency_at_start_ && esphome::HighFrequencyLoopRequester::is_high_frequency()) {
      ADD_FAILURE() << info.test_suite_name() << "." << info.name()
                    << " left a HighFrequencyLoopRequester started; stop it before the test ends";
    }
  }

  bool high_frequency_at_start_{false};
};

static std::atomic<bool> all_tests_ran{false};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// App.reboot() ends the program with exit code 0 on the host, which would pass as a complete run
static void fail_early_exit() {
  // An EXPECT_EXIT child leaves early on purpose
  if (all_tests_ran || ::testing::internal::InDeathTestChild())
    return;
  const ::testing::UnitTest *tests = ::testing::UnitTest::GetInstance();
  const ::testing::TestSuite *suite = tests->current_test_suite();
  const ::testing::TestInfo *info = tests->current_test_info();
  fprintf(stderr, "The program ended before all tests ran, in %s.%s\n", suite != nullptr ? suite->name() : "(no suite)",
          info != nullptr ? info->name() : "(no test)");
  fflush(nullptr);
  _Exit(1);
}

void setup() {
  // Construct App once, as generated code does, before the logger, the listener or any test touches it.
  // A fixture that destroys App must construct it again before returning.
  // Placement new needs <new>, which the generated include block already provides
  new (&esphome::App) esphome::Application;

  // Log functions call global_logger->log_vprintf_() without a null check,
  // so we must set up a Logger before any test that triggers logging.
  static esphome::logger::Logger test_logger(0);
  test_logger.set_log_level(ESPHOME_LOG_LEVEL);
  test_logger.pre_setup();
  // As generated code does after the logger: arch init and the MAC suffix in the app name
  esphome::App.pre_setup();

  ::testing::InitGoogleTest();
  ::testing::UnitTest::GetInstance()->listeners().Append(new ResetAppListener);
  std::atexit(fail_early_exit);
  int exit_code = RUN_ALL_TESTS();
  all_tests_ran = true;
  // A test folder that never reached the build would otherwise pass as an empty run
  if (::testing::UnitTest::GetInstance()->total_test_count() == 0) {
    fprintf(stderr, "No tests were linked into this binary\n");
    exit_code = 1;
  }
  exit(exit_code);
}

void loop() {}
