#pragma once
// Heap burst monitor for the scheduler deferred-free test (esphome#23428). Test instrumentation only.
#include "esphome/core/component.h"
#include "esphome/core/application.h"
#include "esphome/core/scheduler.h"
#include <functional>
#include <string>

namespace esphome::hbm {

class HeapBurstMonitor : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  // Called from callbacks (inside Scheduler::call()) and from loop(): updates the low-water marks
  void sample();
  void on_msg(uint8_t path);
  void cmd(const std::string &c);
  void report(const char *tag);
  void reset_window();
  void set_chain_targets(std::function<void(std::string)> &&par, std::function<void(std::string)> &&que) {
    this->exec_par_ = std::move(par);
    this->exec_que_ = std::move(que);
  }
  uint32_t chain_done_{0};

 protected:
  void wave_step_(std::string s, uint32_t gen);
  void alloc_follow_up_(const std::string &s);
  uint32_t free_() const;
  uint32_t blk_() const;
  uint32_t pool_size_() const;
  uint32_t pool_walk_() const;

  uint32_t min_free_{UINT32_MAX}, min_blk_{UINT32_MAX}, win_min_free_{UINT32_MAX}, win_min_blk_{UINT32_MAX};
  uint32_t pool_max_{0}, pend_max_{0}, win_pend_max_{0};
  uint32_t msgs_[4]{};
  // chain mode
  uint32_t chain_until_{0}, chain_par_rate_{0}, chain_que_rate_{0}, chain_last_{0};
  uint32_t chain_par_acc_{0}, chain_que_acc_{0}, chain_started_{0};
  std::function<void(std::string)> exec_par_, exec_que_;
  // wave
  uint32_t wave_gens_{0}, wave_done_{0}, wave_n_{0};
  // cancel
  uint32_t cancel_pending_{0}, cancel_s_{0};
  uint32_t cxs_n_{0}, cxs_s_{0};
  uint32_t last_report_{0};
};

}  // namespace esphome::hbm
