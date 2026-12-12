#pragma once
// Test-only raw-frame SDO client (block and segmented; expedited only for the upload size write) for the esphome#23502
// bench test.
#include "esphome/core/component.h"
#include "esphome/components/canbus/canbus.h"

namespace esphome::blkcli {

inline uint8_t dl_pat(uint32_t i) { return static_cast<uint8_t>((i * 13u) ^ (i >> 8) ^ 0x5Au); }
inline uint8_t ul_pat(uint32_t i) { return static_cast<uint8_t>((i * 7u + 3u) ^ (i >> 8)); }

enum Kind : uint8_t { BDL, BUL, SDL, SUL };
enum Fault : uint8_t {
  F_NONE,
  F_DROP,      // download: skip segment (fa block, fb seq)
  F_WITHHOLD,  // download: skip the last segment of block fa
  F_BADCRC,    // download: wrong CRC in the end frame
  F_ABORT,     // client abort after block fa was acknowledged / received
  F_IGNORE,    // upload: treat segment (fa, fb) as lost
  F_NOEND,     // download: never send the end frame (server timeout)
  F_PAUSE,     // download: pause pause_ms before seq fb+1 of block fa; upload: delay the ack of block fa
};

struct Step {
  const char *name;
  Kind kind;
  uint32_t size;
  uint8_t blk;  // upload: client block size; others unused
  bool crc;
  Fault fault;
  int16_t fa, fb;
  uint32_t expect_abort;  // 0 = must succeed
  uint16_t pause_ms;
};

class BlkCli : public Component {
 public:
  BlkCli(canbus::Canbus *bus, uint8_t server, int plan, uint32_t start_delay, uint32_t repeat, bool stim)
      : bus_(bus), server_(server), plan_(plan), start_delay_(start_delay), repeat_(repeat), stim_(stim) {}
  void setup() override;
  void loop() override;

 protected:
  enum State : uint8_t {
    IDLE,
    SIZE_WAIT,
    BDL_INIT,
    BDL_ACK,
    BDL_END,
    BUL_INIT,
    BUL_RECV,
    BUL_END,
    SDL_INIT,
    SDL_SEG,
    SUL_INIT,
    SUL_SEG,
    ABORT_SETTLE,
    BDL_PAUSE,
    BUL_PAUSE,
  };
  void on_frame_(const canbus::CanFrame &f);
  void start_step_();
  void begin_transfer_();
  void finish_(bool ok, uint32_t abort, const char *why);
  bool send_(const uint8_t *d);
  bool send8_(uint8_t b0, uint8_t b1 = 0, uint8_t b2 = 0, uint8_t b3 = 0, uint8_t b4 = 0, uint8_t b5 = 0,
              uint8_t b6 = 0, uint8_t b7 = 0) {
    uint8_t d[8] = {b0, b1, b2, b3, b4, b5, b6, b7};
    return this->send_(d);
  }
  void send_dl_block_(uint8_t from_seq = 1);
  void stim_tick_();
  void dl_ack_(const uint8_t *d);
  void send_sdl_seg_();
  void ul_ack_(const char *why);
  void ul_accept_(const uint8_t *d, bool last);
  void server_abort_(const uint8_t *d);

  canbus::Canbus *bus_;
  uint8_t server_;
  int plan_;
  uint32_t start_delay_;
  uint32_t repeat_;
  bool stim_;
  uint32_t stim_count_{0}, stim_fail_{0}, stim_hb_ms_{0};
  uint8_t resume_seq_{0};
  uint32_t round_{0};
  const Step *steps_{nullptr};
  size_t n_steps_{0};
  size_t step_i_{0};
  const Step *st_{nullptr};
  State state_{IDLE};
  bool started_{false};
  uint32_t t_start_us_{0};
  uint32_t last_rx_ms_{0};
  uint32_t settle_until_{0};
  // transfer
  uint32_t pos_{0}, block_start_{0};
  uint16_t crc_{0};
  uint8_t blksize_{0}, sent_in_block_{0}, last_len_{0};
  uint8_t blk_min_{255}, blk_max_{0}, blk_first_{0};
  int block_no_{0};
  uint32_t blocks_{0}, short_acks_{0}, resent_{0}, send_fail_{0}, timeouts_{0}, ooo_{0}, frames_tx_{0};
  bool srv_crc_{false};
  uint32_t ul_size_{0};
  uint8_t ul_got_{0};
  bool ul_have_last_{false};
  uint8_t ul_last_[7]{};
  uint32_t bad_{0};
  int32_t first_bad_{-1};
  uint8_t toggle_{0};
  bool fault_hit_{false};  // the step's fault was injected
  uint32_t ack_wait_ms_{0}, ack_wait_max_{0};
  char seqlog_[120]{};
  size_t seqlog_n_{0};
  uint32_t pass_{0}, fail_{0};
};

}  // namespace esphome::blkcli
