#pragma once
// Test-only python-canopen-like SDO download client (see __init__.py). One RES line per download, ACK lines per block.
#include <memory>

#include "esphome/components/canbus/canbus.h"
#include "esphome/core/component.h"

namespace esphome::pycli {

enum Kind : uint8_t { BDL, SDL };
enum Fault : uint8_t { F_NONE, F_WITHHOLD_AFTER_STALL };
struct Step {
  const char *name;
  Kind kind;
  uint16_t index;
  uint32_t size;
  Fault fault;
  uint8_t count;
};

class PyCli final : public Component {
 public:
  PyCli(canbus::Canbus *bus, uint8_t server, int plan, uint32_t start_delay)
      : bus_(bus), server_(server), plan_(plan), start_delay_(start_delay) {}

  void setup() override;

  void loop() override;

 protected:
  static constexpr uint32_t MAX_SIZE = 20000;
  static constexpr uint32_t RESPONSE_TIMEOUT_MS = 2000;
  static constexpr uint32_t STALL_ACK_MS = 500;
  static constexpr uint8_t Q_LEN = 32;
  struct Resp {
    uint8_t d[8];
    uint32_t t;
  };
  enum State : uint8_t { IDLE, BDL_INIT, BDL_ACK, BDL_END, SDL_INIT, SDL_SEG };

  void on_frame_(const canbus::CanFrame &f);

  void clear_queue_() { this->q_n_ = 0; }

  void send_(const uint8_t *d) {
    if (this->bus_->send_data(0x600 + this->server_, false, false, d, 8) != canbus::ERROR_OK)
      this->send_fail_++;
  }
  void send8_(uint8_t b0, uint8_t b1 = 0, uint8_t b2 = 0, uint8_t b3 = 0, uint8_t b4 = 0, uint8_t b5 = 0,
              uint8_t b6 = 0, uint8_t b7 = 0) {
    uint8_t d[8] = {b0, b1, b2, b3, b4, b5, b6, b7};
    this->send_(d);
  }

  void start_();

  // one sub-block, back to back, from pos_; seqno from 1
  void send_block_();

  void handle_(const Resp &r);

  void send_seg_();

  void client_abort_(uint32_t code, const char *why);

  void finish_(bool ok, uint32_t abort, const char *why);

  canbus::Canbus *bus_;
  uint8_t server_;
  int plan_;
  uint32_t start_delay_;
  const Step *steps_{nullptr};
  size_t n_steps_{0};
  size_t step_i_{0};
  uint8_t rep_{0};
  const Step *st_{nullptr};
  State state_{IDLE};
  bool finished_{false};
  uint32_t next_at_{0};
  std::unique_ptr<uint8_t[]> buf_;
  Resp q_[Q_LEN];
  uint8_t q_head_{0}, q_n_{0};
  uint32_t dl_no_{0}, t0_{0}, wait_since_{0}, block_sent_at_{0};
  uint32_t pos_{0}, block_start_{0};
  uint16_t crc16_{0};
  uint32_t crc32_{0};
  uint8_t blksize_{0}, sent_{0}, last_len_{0}, toggle_{0}, seg_n_{0};
  bool end_sent_{false}, withhold_next_{false}, last_ack_slow_{false};
  int32_t withheld_block_{-1};
  uint32_t blocks_{0}, early_{0}, early_after_stall_{0}, resent_{0}, stall_acks_{0}, withheld_{0};
  char rec_[96]{};
  size_t rec_n_{0};
  uint32_t send_fail_{0}, q_overflow_{0};
  uint32_t hb_{0}, hb_last_{0}, hb_max_gap_{0}, hb_long_{0}, hb_short_{0};
  uint32_t pass_{0}, fail_{0};
};

}  // namespace esphome::pycli
