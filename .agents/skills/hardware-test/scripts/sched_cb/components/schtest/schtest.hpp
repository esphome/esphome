#pragma once
#include "esphome/core/component.h"
#include <memory>
#include <string>

// NOLINTBEGIN: bench-only scheduler test kit

namespace esphome::schtest {

// Single-writer counters; BK72xx (ARMv5) has no atomic read-modify-write
struct Cnt {
  volatile uint32_t v{0};
  uint32_t load() const { return this->v; }
  Cnt &operator++() {
    this->v = this->v + 1;
    return *this;
  }
};
struct Flag {
  volatile bool v{false};
  bool load() const { return this->v; }
  Flag &operator=(bool b) {
    this->v = b;
    return *this;
  }
};

class SchTest final : public Component {
 public:
  void set_params(uint32_t soak_s, uint32_t every, bool bench, uint32_t rx, uint32_t start_ms) {
    this->soak_s_ = soak_s;
    this->every_ = every;
    this->bench_ = bench;
    this->rx_n_ = rx;
    this->start_ms_ = start_ms;
  }
  void setup() override;
  void loop() override;
  void rx_single(char c);
  // body of the worker task (FreeRTOS task, Zephyr thread or std::thread) that defers boxed callbacks
  void task_body();

 protected:
  void cases_();
  void bench_round_();
  void soak_step_();
  void heap_log_(const char *tag);
  void rx_step_(uint32_t now);
  void rx_start_(int c);
  void rx_check_(int c);

  Cnt t_sent_;
  Cnt t_ran_;
  Cnt t_bad_;
  Flag t_run_;
  std::weak_ptr<int> sp_weak_;
  std::shared_ptr<int> dr_sp_;
  uint32_t setup_ms_{0};
  uint32_t start_ms_{15000};
  uint32_t soak_s_{600};
  uint32_t every_{1};
  uint32_t phase_{0};
  uint32_t phase_t_{0};
  uint32_t loops_{0};
  uint32_t bench_round_n_{0};
  uint32_t bench_cnt_{0};
  // cases
  uint32_t i12_n_{0}, i12_last_{0}, i16_n_{0}, i16_last_{0};
  uint32_t case_bad_{0};
  // destructor-reschedules cases (rx)
  uint32_t rx_n_{0}, rx_cycle_{0}, rx_case_{0}, rx_t_{0};
  uint32_t rx_d0_{0}, rx_f0_{0}, rx_v0_{0}, rx_c0_{0}, rx_o0_{0}, rx_ob0_{0}, rx_cb0_{0};
  uint32_t rx_kept_[7]{}, rx_exp_[7]{}, rx_fail_[7]{};
  // soak
  uint32_t rearm_set_{0}, rearm_fired_{0}, rearm_cancel_{0}, rearm_bad_{0};
  uint32_t dr_iter_{0}, dr_fired_{0}, dr_bad_{0}, dr_sp_bad_{0};
  uint32_t last_heap_log_{0};
  uint32_t soak_start_{0};
  uint32_t h0_free_{0}, h0_blk_{0};
  bool bench_{true};
  bool rx_busy_{false}, rx_single_{false};
};

}  // namespace esphome::schtest
// NOLINTEND
