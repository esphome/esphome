#pragma once
// MQTT receive path monitor for the rx_queue kit (esphome#23444). Test instrumentation only.
#include "esphome/core/component.h"
#include <string>

namespace esphome::hbm {

class HeapBurstMonitor : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  // Called from callbacks and from loop(): updates the heap low-water marks
  void sample();
  // path: 0 <tp>/b, 1 and 2 later steps of the same automation, 3 <tp>/ret/#, 4 <tp>/cut, 5 <tp>/big
  void on_msg(const std::string &p, uint8_t path);
  void cmd(const std::string &c);
  void report(const char *tag);
  void reset_window();

 protected:
  uint32_t free_() const;
  uint32_t blk_() const;

  uint32_t min_free_{UINT32_MAX}, min_blk_{UINT32_MAX}, win_min_free_{UINT32_MAX}, win_min_blk_{UINT32_MAX};
  uint32_t msgs_[6]{};
  uint32_t pass_n_{0}, bmax_{0}, win_bmax_{0};
  uint32_t busy_ms_{0}, busy_until_{0};
  uint32_t last_loop_{0}, gap_max_{0}, win_gap_max_{0};
  uint32_t seq_next_{0}, seq_ok_{0}, seq_gap_{0}, seq_gapn_{0}, seq_back_{0}, seq_restart_{0}, seq_logged_{0};
  uint32_t last_report_{0};
};

}  // namespace esphome::hbm
