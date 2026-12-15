#include "hbm.hpp"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/mqtt/mqtt_client.h"
#include <cstdlib>

#ifdef USE_ESP8266
#include <Esp.h>
#endif
#ifdef USE_LIBRETINY
#include <lt_api.h>
#endif
#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif
// Builds whose on_message() takes StringRef (esphome#23444 and later) can be handed a payload directly
#if __has_include("esphome/components/mqtt/mqtt_message_queue.h")
#define HBM_HAS_STRINGREF_ON_MESSAGE
#endif

namespace esphome::hbm {

static const char *const TAG = "hbm";

uint32_t HeapBurstMonitor::free_() const {
#ifdef USE_ESP8266
  return EspClass::getFreeHeap();
#elif defined(USE_LIBRETINY)
  return lt_heap_get_free();
#elif defined(USE_ESP32)
  return heap_caps_get_free_size(MALLOC_CAP_8BIT);
#else
  return 0;
#endif
}

uint32_t HeapBurstMonitor::blk_() const {
#ifdef USE_ESP8266
  return EspClass::getMaxFreeBlockSize();
#elif defined(USE_LIBRETINY)
  return lt_heap_get_max_alloc();
#elif defined(USE_ESP32)
  return heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
#else
  return 0;
#endif
}

void HeapBurstMonitor::setup() {
  ESP_LOGI(TAG, "HBMBOOT free=%u blk=%u", (unsigned) this->free_(), (unsigned) this->blk_());
}

void HeapBurstMonitor::sample() {
  uint32_t f = this->free_();
  if (f < this->min_free_)
    this->min_free_ = f;
  if (f < this->win_min_free_)
    this->win_min_free_ = f;
#ifdef USE_ESP8266
  // getMaxFreeBlockSize walks the heap; only take it near the low-water mark
  if (f > this->win_min_free_ + 512)
    return;
#endif
  uint32_t b = this->blk_();
  if (b < this->min_blk_)
    this->min_blk_ = b;
  if (b < this->win_min_blk_)
    this->win_min_blk_ = b;
}

void HeapBurstMonitor::on_msg(const std::string &p, uint8_t path) {
  if (path < 6)
    this->msgs_[path]++;
  if (path == 0 || path == 3)
    this->pass_n_++;
  if (path == 0 && p.size() >= 9 && p[8] == '|') {
    // Each sender numbers its /b messages from 0 upwards: every one must arrive exactly once, in order
    uint32_t s = strtoul(p.substr(0, 8).c_str(), nullptr, 10);
    if (s == this->seq_next_) {
      this->seq_ok_++;
    } else if (s == 0) {
      this->seq_restart_++;
    } else if (s > this->seq_next_) {
      this->seq_gap_++;
      this->seq_gapn_ += s - this->seq_next_;
      if (this->seq_logged_++ < 40) {
        ESP_LOGW(TAG, "HBMSEQ gap got=%u want=%u", (unsigned) s, (unsigned) this->seq_next_);
      }
    } else {
      this->seq_back_++;
      if (this->seq_logged_++ < 40) {
        ESP_LOGW(TAG, "HBMSEQ back got=%u want=%u", (unsigned) s, (unsigned) this->seq_next_);
      }
    }
    this->seq_next_ = s + 1;
  }
  this->sample();
}

void HeapBurstMonitor::reset_window() {
  this->win_min_free_ = UINT32_MAX;
  this->win_min_blk_ = UINT32_MAX;
  this->win_bmax_ = 0;
  this->win_gap_max_ = 0;
}

void HeapBurstMonitor::report(const char *tag) {
  ESP_LOGI(TAG,
           "HBM %s free=%u blk=%u wmin=%u wminblk=%u min=%u minblk=%u m=%u,%u,%u,%u,%u,%u wbmax=%u bmax=%u sok=%u "
           "sgap=%u sgapn=%u sback=%u srst=%u wgap=%u gapmax=%u",
           tag, (unsigned) this->free_(), (unsigned) this->blk_(), (unsigned) this->win_min_free_,
           (unsigned) this->win_min_blk_, (unsigned) this->min_free_, (unsigned) this->min_blk_,
           (unsigned) this->msgs_[0], (unsigned) this->msgs_[1], (unsigned) this->msgs_[2], (unsigned) this->msgs_[3],
           (unsigned) this->msgs_[4], (unsigned) this->msgs_[5], (unsigned) this->win_bmax_, (unsigned) this->bmax_,
           (unsigned) this->seq_ok_, (unsigned) this->seq_gap_, (unsigned) this->seq_gapn_, (unsigned) this->seq_back_,
           (unsigned) this->seq_restart_, (unsigned) this->win_gap_max_, (unsigned) this->gap_max_);
}

void HeapBurstMonitor::cmd(const std::string &c) {
  ESP_LOGI(TAG, "HBMCMD %s", c.c_str());
  // "op [a [b]]"
  size_t sp = c.find(' ');
  std::string op = c.substr(0, sp);
  char *end = nullptr;
  unsigned a = sp == std::string::npos ? 0 : strtoul(c.c_str() + sp, &end, 10);
  unsigned b = end == nullptr ? 0 : strtoul(end, nullptr, 10);
  if (op == "reboot") {
    App.safe_reboot();
  } else if (op == "inject") {
    // inject N: hand on_message() an N byte payload on <prefix>/big2 directly, as C++ code may
#ifdef HBM_HAS_STRINGREF_ON_MESSAGE
    std::string topic = App.get_name().str() + "/big2";
    std::string payload(a, 'i');
    ESP_LOGI(TAG, "HBMINJ %u free=%u", a, (unsigned) this->free_());
    mqtt::global_mqtt_client->on_message(StringRef(topic), StringRef(payload));
#else
    ESP_LOGI(TAG, "HBMINJ unsupported");
#endif
  } else if (op == "mqdis") {
    // mqdis MS: disconnect MQTT from the main loop (while a burst may still be arriving), enable again after MS
    mqtt::global_mqtt_client->disable();
    this->set_timeout(a != 0 ? a : 1000, []() { mqtt::global_mqtt_client->enable(); });
  } else if (op == "busy") {
    // busy MS SECONDS: every loop() of this component spins MS ms, so messages arrive while the loop is busy
    this->busy_ms_ = a;
    this->busy_until_ = millis() + b * 1000;
  } else if (op == "rep") {
    this->report("REP");
  } else if (op == "win") {
    this->report("WIN");
    this->reset_window();
  }
}

void HeapBurstMonitor::loop() {
  this->sample();
  // Longest time between two passes of this loop(): how long anything else blocked the main loop
  uint32_t t = millis();
  if (this->last_loop_ != 0) {
    uint32_t g = t - this->last_loop_;
    if (g > this->gap_max_)
      this->gap_max_ = g;
    if (g > this->win_gap_max_)
      this->win_gap_max_ = g;
  }
  this->last_loop_ = t;
  // Messages dispatched since the last pass of this loop(): the batch one loop pass handled
  if (this->pass_n_ > this->bmax_)
    this->bmax_ = this->pass_n_;
  if (this->pass_n_ > this->win_bmax_)
    this->win_bmax_ = this->pass_n_;
  this->pass_n_ = 0;
  if (this->busy_until_ != 0) {
    if ((int32_t) (millis() - this->busy_until_) >= 0) {
      this->busy_until_ = 0;
    } else {
      uint32_t t0 = millis();
      while (millis() - t0 < this->busy_ms_) {
      }
    }
  }
  const uint32_t now = App.get_loop_component_start_time();
  if (now - this->last_report_ >= 5000) {
    this->last_report_ = now;
    this->report("T");
  }
}

}  // namespace esphome::hbm
