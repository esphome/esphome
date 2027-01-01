#include <gtest/gtest.h>
#include "esphome/components/m5stack_8angle/light/virtual_lights.h"
#include "esphome/core/application.h"

namespace esphome::m5stack_8angle::testing {

class InputBus final : public i2c::I2CBus {
 public:
  std::array<uint8_t, 256> data{};
  std::vector<uint8_t> registers;
  int fail_register{-1};
  bool fail_read{false};
  bool pending{false};
  uint8_t selected{0};
  uint32_t selected_at{0};

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    EXPECT_EQ(address, 0x43);
    if (write_count != 0) {
      EXPECT_EQ(write_count, 1);
      EXPECT_EQ(read_count, 0);  // A combined repeated-START read must fail this test.
      EXPECT_FALSE(this->pending);
      this->selected = write_buffer[0];
      this->selected_at = App.get_loop_component_start_time();
      if (this->selected == this->fail_register && !this->fail_read)
        return i2c::ERROR_TIMEOUT;
      this->pending = true;
      return i2c::ERROR_OK;
    }
    EXPECT_TRUE(this->pending);
    EXPECT_EQ(App.get_loop_component_start_time(), this->selected_at);
    EXPECT_EQ(read_count, this->selected == 0x20 ? 1 : 2);
    this->pending = false;
    if (this->selected == this->fail_register && this->fail_read)
      return i2c::ERROR_TIMEOUT;
    this->registers.push_back(this->selected);
    for (size_t i = 0; i < read_count; i++)
      read_buffer[i] = this->data[this->selected + i];
    return i2c::ERROR_OK;
  }
};

TEST(VirtualLights, TransactionsSwitchPriorityAndRecovery) {
  InputBus bus;
  M5Stack8AngleComponent device;
  device.set_i2c_bus(&bus);
  device.set_i2c_address(0x43);
  VirtualLights controller(&device);
  std::array<AngleLight, 8> outputs{AngleLight(&controller), AngleLight(&controller), AngleLight(&controller),
                                    AngleLight(&controller), AngleLight(&controller), AngleLight(&controller),
                                    AngleLight(&controller), AngleLight(&controller)};
  std::array<VirtualLightState, 8> states{VirtualLightState(&outputs[0]), VirtualLightState(&outputs[1]),
                                          VirtualLightState(&outputs[2]), VirtualLightState(&outputs[3]),
                                          VirtualLightState(&outputs[4]), VirtualLightState(&outputs[5]),
                                          VirtualLightState(&outputs[6]), VirtualLightState(&outputs[7])};
  for (size_t i = 0; i < states.size(); i++) {
    outputs[i].setup_state(&states[i]);
    states[i].set_default_transition_length(0);
    controller.set_channel(i, &outputs[i]);
  }
  controller.set_update_interval(16);
  controller.setup();
  uint32_t now = millis();
  auto tick = [&]() {
    now += 16;
    LoopBlockingGuard guard{nullptr, nullptr, now};
    controller.loop();
  };
  auto run = [&]() {
    for (int i = 0; i < 400; i++)
      tick();
  };
  auto raw = [&](uint8_t channel, uint16_t value) {
    bus.data[channel * 2] = value;
    bus.data[channel * 2 + 1] = value >> 8;
  };
  tick();
  EXPECT_TRUE(bus.registers.empty());
  run();
  EXPECT_FALSE(controller.enabled());
  bus.data[0x20] = 1;
  run();
  for (auto &state : states) {
    EXPECT_TRUE(state.remote_values.is_on());
    EXPECT_FLOAT_EQ(state.remote_values.get_brightness(), 1.0f);
  }
  uint8_t expected_percent = 0;
  for (int adc : {4095, 3071, 2048, 1024, 0}) {
    raw(3, adc);
    run();
    EXPECT_NEAR(states[3].remote_values.get_brightness(), expected_percent / 100.0f, 0.001f);
    EXPECT_EQ(states[3].remote_values.is_on(), expected_percent != 0);
    expected_percent += 25;
  }
  // A remote brightness survives unchanged physical input.
  auto call = states[3].make_call();
  call.set_brightness(0.37f);
  call.set_transition_length(0);
  call.set_save(false);
  call.perform();
  run();
  EXPECT_FLOAT_EQ(states[3].remote_values.get_brightness(), 0.37f);
  bus.data[0x20] = 0;
  run();
  for (auto &state : states)
    EXPECT_FALSE(state.remote_values.is_on());
  bool published_on = false;
  bool target_callback_saw_on = false;
  states[0].add_remote_values_callback([&]() { published_on |= states[0].remote_values.is_on(); });
  states[0].add_target_state_reached_callback([&]() { target_callback_saw_on |= states[0].remote_values.is_on(); });
  for (uint32_t transition : {0, 1000}) {
    auto on = states[0].turn_on();
    on.set_transition_length(transition);
    on.set_save(false);
    on.perform();
    // No manual write_state()/loop(): rejected calls must never notify an on state.
    EXPECT_FALSE(states[0].remote_values.is_on());
    EXPECT_FALSE(states[0].current_values.is_on());
    EXPECT_FALSE(published_on);
    EXPECT_FALSE(target_callback_saw_on);
    EXPECT_FALSE(states[0].is_transitioning());
  }
  auto flash = states[0].turn_on();
  flash.set_flash_length(1000);
  flash.set_save(false);
  flash.perform();
  EXPECT_FALSE(states[0].remote_values.is_on());
  EXPECT_FALSE(published_on);
  EXPECT_FALSE(target_callback_saw_on);
  raw(0, 2048);
  run();
  EXPECT_FALSE(states[0].remote_values.is_on());
  bus.data[0x20] = 1;
  run();
  EXPECT_FLOAT_EQ(states[0].remote_values.get_brightness(), 0.5f);
  for (bool read_error : {false, true}) {
    for (int reg : {0x20, 0}) {
      bus.fail_read = read_error;
      bus.fail_register = reg;
      run();
      EXPECT_TRUE(controller.status_has_warning());
      EXPECT_FALSE(controller.enabled());
      for (auto &state : states)
        EXPECT_FALSE(state.remote_values.is_on());
      bus.fail_register = -1;
      run();
      EXPECT_FALSE(controller.status_has_warning());
      EXPECT_TRUE(controller.enabled());
    }
  }
  bus.data[0x20] = 2;
  run();
  EXPECT_TRUE(controller.status_has_warning());
  bus.data[0x20] = 1;
  raw(7, 4096);
  run();
  EXPECT_TRUE(controller.status_has_warning());
  raw(7, 4095);
  run();
  EXPECT_FALSE(controller.status_has_warning());
  EXPECT_TRUE(controller.enabled());
  // Turn off after the first switch read but before the final switch check.
  while (bus.registers.back() != 0x20)
    tick();
  bus.data[0x20] = 0;
  for (int i = 0; i < 10; i++)
    tick();
  EXPECT_FALSE(controller.enabled());
  for (auto &state : states)
    EXPECT_FALSE(state.remote_values.is_on());
}

TEST(VirtualLights, EnforcesOffDuringFade) {
  InputBus bus;
  M5Stack8AngleComponent device;
  device.set_i2c_bus(&bus);
  device.set_i2c_address(0x43);
  VirtualLights controller(&device);
  AngleLight output(&controller);
  VirtualLightState state(&output);
  output.setup_state(&state);
  state.set_default_transition_length(0);
  controller.set_channel(0, &output);
  controller.set_update_interval(16);
  controller.setup();

  uint32_t now = millis();
  auto tick = [&]() {
    now += 16;
    LoopBlockingGuard guard{nullptr, nullptr, now};
    controller.loop();
  };
  auto run = [&]() {
    for (int i = 0; i < 400; i++)
      tick();
  };

  bus.data[0x20] = 1;
  run();
  ASSERT_TRUE(state.remote_values.is_on());
  ASSERT_TRUE(state.current_values.is_on());

  auto call = state.turn_off();
  call.set_transition_length(1000);
  call.set_save(false);
  call.perform();
  ASSERT_FALSE(state.remote_values.is_on());
  ASSERT_TRUE(state.current_values.is_on());
  ASSERT_TRUE(state.is_transitioning());

  // Disabling the controller must stop an in-progress turn-off fade immediately.
  bus.data[0x20] = 0;
  run();
  EXPECT_FALSE(controller.enabled());
  EXPECT_FALSE(state.current_values.is_on());
  EXPECT_FALSE(state.is_transitioning());
}

}  // namespace esphome::m5stack_8angle::testing
