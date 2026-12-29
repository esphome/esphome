#include <gtest/gtest.h>
#include <vector>

#include "esphome/components/remote_base/remote_base.h"

namespace esphome::remote_base::testing {

namespace {

struct SentFrame {
  RawTimings data;
  uint32_t carrier_frequency;
  bool operator==(const SentFrame &) const = default;
};

// Reports completion later, as the non-blocking backends do: the frame sent last is completed
// by the next send, and its completion may transmit a frame that is completed there too.
class DeferredCompletionTransmitter final : public RemoteTransmitterBase {
 public:
  DeferredCompletionTransmitter() : RemoteTransmitterBase(nullptr) {}

  void send_raw(const RawTimings &data, uint32_t carrier_frequency = 0) {
    auto call = this->transmit();
    call.get_data()->set_data(data);
    call.get_data()->set_carrier_frequency(carrier_frequency);
    this->encoded_buffer = call.get_data()->get_data().data();
    call.perform();
  }

  std::vector<SentFrame> frames;
  // sent from the completion of a frame, one per completion
  std::vector<RawTimings> resends;
  const int32_t *encoded_buffer{nullptr};
  const int32_t *sent_buffer{nullptr};
  uint32_t completions{0};

 protected:
  void send_internal(uint32_t send_times, uint32_t send_wait) override {
    // a frame handed over while another is still being sent would overwrite it
    EXPECT_FALSE(this->pending_);
    this->sent_buffer = this->temp_.get_data().data();
    this->frames.push_back({this->temp_.get_data(), this->temp_.get_carrier_frequency()});
    this->pending_ = true;
  }
  void flush_pending_completion() override {
    while (this->pending_) {
      this->pending_ = false;
      this->completions++;
      if (!this->resends.empty()) {
        RawTimings resend = this->resends.front();
        this->resends.erase(this->resends.begin());
        this->send_raw(resend);
      }
    }
  }

  bool pending_{false};
};

}  // namespace

TEST(TransmitFlushTest, KeepsTheFrameWhenTheCompletionTransmits) {
  DeferredCompletionTransmitter transmitter;
  transmitter.resends = {{700, -1400, 700}, {800, -1600}};

  transmitter.send_raw({1300, -2600, 3900});
  transmitter.send_raw({5200, -1300, 650}, 38000);

  const std::vector<SentFrame> expected = {
      {{1300, -2600, 3900}, 0},
      {{700, -1400, 700}, 0},
      {{800, -1600}, 0},
      {{5200, -1300, 650}, 38000},
  };
  EXPECT_EQ(transmitter.frames, expected);
  // every frame but the last, which is still being sent
  EXPECT_EQ(transmitter.completions, 3u);
}

TEST(TransmitFlushTest, KeepsTheBufferWhenTheCompletionDoesNotTransmit) {
  DeferredCompletionTransmitter transmitter;

  transmitter.send_raw({1300, -2600, 3900});
  transmitter.send_raw({5200, -1300, 650});

  ASSERT_EQ(transmitter.frames.size(), 2u);
  EXPECT_EQ(transmitter.frames[1].data, (RawTimings{5200, -1300, 650}));
  // the same allocation is handed to the platform, so the flush costs no heap use
  EXPECT_EQ(transmitter.sent_buffer, transmitter.encoded_buffer);
}

}  // namespace esphome::remote_base::testing
