#include "deep_sleep_component.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::deep_sleep {

ESPHOME_LOG_TAG(TAG, "deep_sleep");
// 5 seconds for deep sleep to ensure clean disconnect from Home Assistant
static const uint32_t TEARDOWN_TIMEOUT_DEEP_SLEEP_MS = 5000;

bool global_has_deep_sleep = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void DeepSleepComponent::setup() {
  global_has_deep_sleep = true;
#ifdef USE_BK72XX
  this->setup_wakeup_pins_();
#endif
#ifdef USE_NRF52
  // Early, so that the pull has settled when the pin is read
  this->setup_wakeup_pin_();
#endif
  this->schedule_sleep_();
}

void DeepSleepComponent::schedule_sleep_() {
  this->next_enter_deep_sleep_ = false;
  this->disable_loop();
  const optional<uint32_t> run_duration = get_run_duration_();
  if (run_duration.has_value()) {
    ESP_LOGI(TAG, "Scheduling in %" PRIu32 " ms", *run_duration);
    this->set_timeout(*run_duration, [this]() { this->begin_sleep(); });
  } else {
    ESP_LOGD(TAG, "Not scheduling; no run duration configured");
  }
}

#ifdef USE_TIME
void DeepSleepComponent::set_sleep_until(time::RealTimeClock *clock, uint8_t hour, uint8_t minute, uint8_t second) {
  auto time = clock->now();
  const uint32_t timestamp_now = time.timestamp;

  bool after_time = false;
  if (time.hour > hour) {
    after_time = true;
  } else {
    if (time.hour == hour) {
      if (time.minute > minute) {
        after_time = true;
      } else {
        if (time.minute == minute) {
          if (time.second > second) {
            after_time = true;
          }
        }
      }
    }
  }

  time.hour = hour;
  time.minute = minute;
  time.second = second;
  time.recalc_timestamp_utc();

  time_t timestamp = time.timestamp;  // timestamp in local time zone

  if (after_time)
    timestamp += 60 * 60 * 24;

  int32_t offset = ESPTime::timezone_offset();
  timestamp -= offset;  // Change timestamp to utc
  const uint32_t ms_left = (timestamp - timestamp_now) * 1000;
  this->set_sleep_duration(ms_left);
}
#endif

void DeepSleepComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Deep sleep:");
  if (this->sleep_duration_.has_value()) {
    uint32_t duration = *this->sleep_duration_ / 1000;
    ESP_LOGCONFIG(TAG, "  Sleep Duration: %" PRIu32 " ms", duration);
  }
  if (this->run_duration_.has_value()) {
    ESP_LOGCONFIG(TAG, "  Run Duration: %" PRIu32 " ms", *this->run_duration_);
  }
  this->dump_config_platform_();
}

void DeepSleepComponent::loop() {
  if (this->next_enter_deep_sleep_)
    this->begin_sleep();
}

void DeepSleepComponent::begin_sleep(bool manual) {
  if (this->prevent_ && !manual) {
    this->defer_sleep_();
    return;
  }

  if (!this->prepare_to_sleep_()) {
    return;
  }

  ESP_LOGI(TAG, "Beginning sleep");
  if (this->sleep_duration_.has_value()) {
    ESP_LOGI(TAG, "Sleeping for %" PRId64 "us", *this->sleep_duration_);
  }

  if (this->should_teardown_()) {
    // It's critical to teardown components cleanly for deep sleep to ensure
    // Home Assistant sees a clean disconnect instead of marking the device unavailable
    App.safe_shutdown(TEARDOWN_TIMEOUT_DEEP_SLEEP_MS);
  }

  this->deep_sleep_();
  this->schedule_sleep_();
}

float DeepSleepComponent::get_setup_priority() const { return setup_priority::LATE; }

}  // namespace esphome::deep_sleep
