#include <gtest/gtest.h>
#include <vector>

#include "esphome/components/daikin_arc/daikin_arc.h"
#include "esphome/components/remote_base/remote_base.h"
#include "esphome/core/preferences.h"

namespace esphome::daikin_arc::testing {

class CapturingTransmitter : public remote_base::RemoteTransmitterBase {
 public:
  CapturingTransmitter() : RemoteTransmitterBase(nullptr) {}
  std::vector<remote_base::RawTimings> frames;

 protected:
  void send_internal(uint32_t send_times, uint32_t send_wait) override {
    this->frames.push_back(this->temp_.get_data());
  }
};

struct Fixture {
  CapturingTransmitter transmitter;
  DaikinArcClimate climate;

  Fixture() {
    if (global_preferences != nullptr)
      global_preferences->reset();
    this->climate.set_transmitter(&this->transmitter);
    static_cast<Component &>(this->climate).setup();
  }

  void command(climate::ClimateMode mode) {
    auto call = this->climate.make_call();
    call.set_mode(mode);
    call.set_target_temperature(24.0f);
    call.perform();
  }

  /// The state frame of the last transmission, as the receiver delivers it after the gap
  remote_base::RawTimings last_state_frame() const {
    const remote_base::RawTimings &raw = this->transmitter.frames.back();
    // Pre mark/space, then the header frame; the state frame starts at the second header mark
    size_t start = 0;
    int headers = 0;
    for (size_t i = 0; i < raw.size(); i++) {
      if (raw[i] == static_cast<int32_t>(DAIKIN_HEADER_MARK) && ++headers == 2) {
        start = i;
        break;
      }
    }
    EXPECT_EQ(headers, 2);
    return remote_base::RawTimings(raw.begin() + start, raw.end());
  }

  bool receive(const remote_base::RawTimings &raw) {
    remote_base::RemoteReceiveData data(raw, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);
    return static_cast<remote_base::RemoteReceiverListener &>(this->climate).on_receive(data);
  }
};

TEST(DaikinArc, ReceivedFrameRoundTripsEveryMode) {
  const climate::ClimateMode modes[] = {
      climate::CLIMATE_MODE_OFF,  climate::CLIMATE_MODE_COOL,      climate::CLIMATE_MODE_DRY,
      climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_HEAT_COOL, climate::CLIMATE_MODE_FAN_ONLY,
  };
  Fixture f;
  for (climate::ClimateMode mode : modes) {
    SCOPED_TRACE(static_cast<int>(mode));
    f.command(mode);
    const remote_base::RawTimings frame = f.last_state_frame();
    // A different mode first, so a frame that is dropped cannot pass by leaving the mode as it was
    f.climate.mode = mode == climate::CLIMATE_MODE_HEAT ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT;
    EXPECT_TRUE(f.receive(frame));
    EXPECT_EQ(f.climate.mode, mode);
  }
}

}  // namespace esphome::daikin_arc::testing
