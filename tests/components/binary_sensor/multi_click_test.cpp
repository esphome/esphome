#include <gtest/gtest.h>

#include "esphome/components/binary_sensor/automation.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/application.h"

namespace esphome::binary_sensor::testing {

static constexpr MultiClickTriggerEvent PRESS_TIMING[] = {{1, 50, 350}};

class TestMultiClick final : public MultiClickBase {
 public:
  using MultiClickBase::MultiClickBase;
  ~TestMultiClick() {
    for (uint32_t id = 0; id < 4; id++)
      App.scheduler.cancel_timeout(this, id);
  }
  uint8_t at_index() const { return this->at_index_; }
  bool last_state() const { return this->last_state_; }

 protected:
  void fire() override {}
};

TEST(MultiClickTest, StateBeforeSetupIsIgnored) {
  BinarySensor sensor;
  TestMultiClick multi_click(&sensor, PRESS_TIMING, 1);
  // The listener block is live before setup(); the state machine must not start
  multi_click.on_state(true);
  EXPECT_EQ(multi_click.at_index(), 0);
  EXPECT_FALSE(multi_click.last_state());

  multi_click.call();  // Runs setup()
  ASSERT_TRUE(multi_click.is_ready());
  multi_click.on_state(true);
  EXPECT_EQ(multi_click.at_index(), 1);
  EXPECT_TRUE(multi_click.last_state());
}

}  // namespace esphome::binary_sensor::testing
