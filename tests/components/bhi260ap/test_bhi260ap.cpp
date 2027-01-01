#ifdef USE_HOST

#include <gtest/gtest.h>

#include <cstring>
#include <vector>
#include "esphome/components/bhi260ap/bhi260ap.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::bhi260ap::testing {

// A BHI260AP: collects the firmware, starts it on the boot command, records the sensor commands, and serves its FIFOs
class Bhi260apBus final : public i2c::I2CBus {
 public:
  std::vector<uint8_t> firmware;
  std::vector<std::vector<uint8_t>> commands;
  std::vector<uint8_t> fifo[2];  // Wakeup and non-wakeup
  size_t firmware_size{0};
  uint8_t product_id{BHI260AP_PRODUCT_ID};
  uint8_t verified_status{BHI260AP_BOOT_VERIFY_DONE};
  bool booted{false};
  int reads_until_failure{-1};
  int writes_until_failure{-1};
  size_t resets{0};
  size_t fifo_bytes_read{0};
  std::vector<uint8_t> aborts;

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (size == 0)
      return i2c::ERROR_INVALID_ARGUMENT;
    if (size > 1 && this->writes_until_failure >= 0) {
      this->writes_until_failure--;
      if (this->writes_until_failure < 0)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    if (size > 1 && data[0] == BHI260AP_REG_RESET_REQ)
      this->reset();
    if (size > 1 && data[0] == BHI260AP_REG_CHAN_CMD)
      this->write_channel_(data + 1, size - 1);
    if (size > 1 && data[0] == BHI260AP_REG_HOST_INTERFACE_CTRL)
      this->write_interface_ctrl_(data[1]);
    if (out_size != 0) {
      if (this->reads_until_failure == 0) {
        // The chip has sent some bytes that did not arrive
        this->reads_until_failure = -1;
        this->read_(data[0], out, clamp_at_most(out_size, 2U));
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      }
      if (this->reads_until_failure > 0)
        this->reads_until_failure--;
      this->read_(data[0], out, out_size);
    }
    return i2c::ERROR_OK;
  }

  void reset() {
    this->resets++;
    this->firmware.clear();
    this->firmware_size = 0;
    this->booted = false;
    for (size_t i = 0; i != 2; i++) {
      this->fifo[i].clear();
      this->block_left_[i] = 0;
    }
  }

 protected:
  void write_interface_ctrl_(uint8_t value) {
    this->aborts.push_back(value);
    for (size_t i = 0; i != 2; i++) {
      if (value & (2 << i)) {
        this->fifo[i] = this->block_[i];
        this->block_left_[i] = 0;
      }
    }
  }

  void write_channel_(const uint8_t *data, size_t size) {
    if (this->firmware.size() < this->firmware_size) {
      this->firmware.insert(this->firmware.end(), data, data + size);
      return;
    }
    const uint16_t command = data[0] | data[1] << 8;
    if (command == BHI260AP_CMD_UPLOAD_TO_RAM) {
      this->firmware_size = 4 * (data[2] | data[3] << 8);
      this->firmware.assign(data + 4, data + size);
    } else if (command == BHI260AP_CMD_BOOT_RAM) {
      this->booted = true;
      this->fifo[0] = {248, 16, 0x67, 0x17};  // Initialized
    } else {
      this->commands.emplace_back(data, data + size);
    }
  }

  void read_(uint8_t reg, uint8_t *out, size_t size) {
    std::memset(out, 0, size);
    if (reg == BHI260AP_REG_PRODUCT_ID) {
      out[0] = this->product_id;
    } else if (reg == BHI260AP_REG_BOOT_STATUS) {
      const bool uploaded = this->firmware_size != 0 && this->firmware.size() == this->firmware_size;
      out[0] = BHI260AP_BOOT_INTERFACE_READY | (uploaded ? this->verified_status : 0);
    } else if (reg == BHI260AP_REG_KERNEL_VERSION) {
      out[0] = this->booted ? 0x2E : 0;
    } else if (reg == BHI260AP_REG_CHAN_FIFO_W || reg == BHI260AP_REG_CHAN_FIFO_NW) {
      this->read_fifo_(reg - BHI260AP_REG_CHAN_FIFO_W, out, size);
    }
  }

  void read_fifo_(size_t index, uint8_t *out, size_t size) {
    auto &events = this->fifo[index];
    if (this->block_left_[index] == 0) {
      // The non-wakeup FIFO reads as empty while a wakeup event waits
      const size_t length = index == 1 && !this->fifo[0].empty() ? 0 : events.size();
      ASSERT_EQ(size, 2U);
      out[0] = length & 0xFF;
      out[1] = length >> 8;
      this->block_left_[index] = length;
      this->block_[index] = events;
      return;
    }
    ASSERT_LE(size, this->block_left_[index]);
    std::copy_n(events.begin(), size, out);
    events.erase(events.begin(), events.begin() + size);
    this->block_left_[index] -= size;
    this->fifo_bytes_read += size;
  }

  size_t block_left_[2]{};
  std::vector<uint8_t> block_[2];
};

class TestImu final : public BHI260APComponent {
 public:
  using BHI260APComponent::last_accel_;
  using BHI260APComponent::last_gyro_;
  using BHI260APComponent::resync_since_;
  using BHI260APComponent::state_;

  bool update_data(motion::MotionData &data) override {
    const bool valid = BHI260APComponent::update_data(data);
    if (valid) {
      this->latest = data;
      this->valid_updates++;
    }
    return valid;
  }

  motion::MotionData latest;
  size_t valid_updates{0};
};

class BHI260APTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->firmware_.resize(1000);
    for (size_t i = 0; i != this->firmware_.size(); i++)
      this->firmware_[i] = i * 7;
    this->imu_.set_i2c_bus(&this->bus_);
    this->imu_.set_i2c_address(0x28);
    this->imu_.set_firmware(this->firmware_.data(), this->firmware_.size());
    this->imu_.set_update_interval(100);
    this->imu_.set_accel_range(8);
    this->imu_.set_gyro_range(500);
  }

  void start_() {
    this->imu_.setup();
    this->run_();
  }

  void run_() {
    const uint32_t start = millis();
    while (!this->imu_.is_failed() && this->imu_.state_ != BHI260AP_STATE_RUNNING && millis() - start < 2000) {
      // Sets the start time of the loop
      LoopBlockingGuard clock{nullptr, nullptr, millis()};
      this->imu_.loop();
      delay(1);
    }
  }

  /// Whether an update publishes data.
  bool update_() {
    const size_t before = this->imu_.valid_updates;
    this->imu_.update();
    return this->imu_.valid_updates != before;
  }

  static void add_sample(std::vector<uint8_t> &fifo, uint8_t sensor, int16_t x, int16_t y, int16_t z) {
    fifo.push_back(sensor);
    for (int16_t value : {x, y, z}) {
      fifo.push_back(value & 0xFF);
      fifo.push_back(static_cast<uint16_t>(value) >> 8);
    }
  }

  std::vector<uint8_t> firmware_;
  Bhi260apBus bus_;
  TestImu imu_;
};

TEST_F(BHI260APTest, UploadsTheFirmwareAndStartsTheSensors) {
  this->start_();
  EXPECT_EQ(this->imu_.state_, BHI260AP_STATE_RUNNING);
  EXPECT_EQ(this->bus_.firmware, this->firmware_);
  // 20 Hz is 0x41A00000 as a float
  const std::vector<std::vector<uint8_t>> expected{
      {0x0E, 0, 4, 0, BHI260AP_SENSOR_ACCEL, 8, 0, 0},
      {0x0D, 0, 8, 0, BHI260AP_SENSOR_ACCEL, 0x00, 0x00, 0xA0, 0x41, 0, 0, 0},
      {0x0E, 0, 4, 0, BHI260AP_SENSOR_GYRO, 0xF4, 0x01, 0},
      {0x0D, 0, 8, 0, BHI260AP_SENSOR_GYRO, 0x00, 0x00, 0xA0, 0x41, 0, 0, 0},
  };
  EXPECT_EQ(this->bus_.commands, expected);
}

TEST_F(BHI260APTest, FailsOnAnotherChip) {
  this->bus_.product_id = 0x12;
  this->start_();
  EXPECT_TRUE(this->imu_.is_failed());
  EXPECT_TRUE(this->bus_.firmware.empty());
}

TEST_F(BHI260APTest, FailsWhenTheChipRejectsTheFirmware) {
  this->bus_.verified_status = BHI260AP_BOOT_VERIFY_ERROR;
  this->start_();
  EXPECT_TRUE(this->imu_.is_failed());
  EXPECT_FALSE(this->bus_.booted);
  EXPECT_EQ(this->bus_.resets, 3U);
}

TEST_F(BHI260APTest, StartsAgainAfterAFailedWrite) {
  // The reset, the first and the last part of the firmware, the boot command and a sensor command
  for (int failing : {0, 1, 8, 9, 11}) {
    this->bus_.reset();
    this->bus_.writes_until_failure = failing;
    this->bus_.resets = 0;
    this->start_();
    EXPECT_EQ(this->bus_.writes_until_failure, -1);
    EXPECT_EQ(this->imu_.state_, BHI260AP_STATE_RUNNING);
    EXPECT_EQ(this->bus_.firmware, this->firmware_);
    EXPECT_EQ(this->bus_.resets, failing == 0 ? 1U : 2U);
  }
}

TEST_F(BHI260APTest, StartsAgainWhenTheChipLosesItsFirmware) {
  auto &fifo = this->bus_.fifo[1];
  this->start_();
  add_sample(fifo, BHI260AP_SENSOR_ACCEL, 0, 0, 4096);
  add_sample(fifo, BHI260AP_SENSOR_GYRO, 0, 0, 0);
  ASSERT_TRUE(this->update_());

  this->bus_.reset();
  this->imu_.last_accel_ -= 10000;
  EXPECT_FALSE(this->update_());
  EXPECT_TRUE(this->imu_.status_has_warning());
  this->run_();
  EXPECT_EQ(this->imu_.state_, BHI260AP_STATE_RUNNING);
  EXPECT_EQ(this->bus_.firmware, this->firmware_);

  // The samples from before the restart are not used
  EXPECT_FALSE(this->update_());
  add_sample(fifo, BHI260AP_SENSOR_ACCEL, 0, 0, 8192);
  add_sample(fifo, BHI260AP_SENSOR_GYRO, 0, 0, 0);
  ASSERT_TRUE(this->update_());
  EXPECT_FLOAT_EQ(this->imu_.latest.acceleration[2], 2.0f);
  EXPECT_FALSE(this->imu_.status_has_warning());
}

TEST_F(BHI260APTest, StartsAgainWhenSamplesStopWithTheFirmwareRunning) {
  this->start_();
  this->bus_.resets = 0;
  this->imu_.last_gyro_ -= 5000;
  EXPECT_FALSE(this->update_());
  EXPECT_TRUE(this->imu_.status_has_warning());
  EXPECT_EQ(this->imu_.state_, BHI260AP_STATE_RUNNING);

  this->imu_.last_gyro_ -= 6000;
  EXPECT_FALSE(this->update_());
  EXPECT_NE(this->imu_.state_, BHI260AP_STATE_RUNNING);
  this->run_();
  EXPECT_EQ(this->imu_.state_, BHI260AP_STATE_RUNNING);
  EXPECT_EQ(this->bus_.resets, 1U);
}

TEST_F(BHI260APTest, LimitsTheSampleRate) {
  this->imu_.set_update_interval(5);
  this->imu_.set_max_sample_rate(20);
  this->start_();
  // 20 Hz is 0x41A00000 as a float
  ASSERT_EQ(this->bus_.commands.size(), 4U);
  EXPECT_EQ(this->bus_.commands[1],
            (std::vector<uint8_t>{0x0D, 0, 8, 0, BHI260AP_SENSOR_ACCEL, 0x00, 0x00, 0xA0, 0x41, 0, 0, 0}));
}

TEST_F(BHI260APTest, HasNoDataBeforeTheFirstSamples) {
  this->imu_.setup();
  EXPECT_FALSE(this->update_());
  this->start_();
  EXPECT_FALSE(this->update_());
  add_sample(this->bus_.fifo[1], BHI260AP_SENSOR_ACCEL, 0, 0, 4096);
  EXPECT_FALSE(this->update_());
}

TEST_F(BHI260APTest, IgnoresTheRestOfABlockAfterAnUnknownEvent) {
  this->start_();
  auto &fifo = this->bus_.fifo[1];
  add_sample(fifo, BHI260AP_SENSOR_ACCEL, 0, 0, 4096);
  add_sample(fifo, BHI260AP_SENSOR_GYRO, 0, 0, 0);
  fifo.push_back(243);
  // Bytes that look like samples when they are read from the wrong place
  fifo.insert(fifo.end(), 200, BHI260AP_SENSOR_ACCEL);
  this->imu_.update();
  while (this->imu_.valid_updates == 0 && !fifo.empty())
    this->imu_.loop();
  ASSERT_EQ(this->imu_.valid_updates, 1U);
  EXPECT_FLOAT_EQ(this->imu_.latest.acceleration[0], 0.0f);
  EXPECT_FLOAT_EQ(this->imu_.latest.acceleration[2], 1.0f);

  add_sample(fifo, BHI260AP_SENSOR_ACCEL, 0, 0, 8192);
  ASSERT_TRUE(this->update_());
  EXPECT_FLOAT_EQ(this->imu_.latest.acceleration[2], 2.0f);
}

TEST_F(BHI260APTest, CalibratesWhileTheFifoIsBusyOrFailed) {
  this->start_();
  auto &fifo = this->bus_.fifo[1];
  EXPECT_FALSE(this->imu_.calibrate_level());
  add_sample(fifo, BHI260AP_SENSOR_ACCEL, 0, 0, 4096);
  add_sample(fifo, BHI260AP_SENSOR_GYRO, 0, 0, 0);
  ASSERT_TRUE(this->update_());

  for (int i = 0; i != 40; i++)
    add_sample(fifo, BHI260AP_SENSOR_ACCEL, 0, 0, 4096);
  EXPECT_FALSE(this->update_());
  EXPECT_FALSE(fifo.empty());
  EXPECT_TRUE(this->imu_.calibrate_level());

  this->bus_.reads_until_failure = 0;
  EXPECT_FALSE(this->update_());
  EXPECT_TRUE(this->imu_.calibrate_level());
}

TEST_F(BHI260APTest, KeepsTheLatestSampleOfALongBlock) {
  this->start_();
  auto &fifo = this->bus_.fifo[1];
  // Longer than the read buffer, so events are split between reads
  for (int16_t i = 0; i != 40; i++) {
    fifo.insert(fifo.end(), {252, 0x08, 0x0A});
    add_sample(fifo, BHI260AP_SENSOR_ACCEL, i, i, i);
    add_sample(fifo, BHI260AP_SENSOR_GYRO, i, i, i);
  }
  fifo.insert(fifo.end(), {253, 1, 2, 3, 4, 5, 254, 6, 4, 0, 251, 9});
  add_sample(fifo, BHI260AP_SENSOR_ACCEL, 4096, -4096, 8192);
  add_sample(fifo, BHI260AP_SENSOR_GYRO, 16384, -16384, 0);
  fifo.push_back(0);

  this->imu_.update();
  for (int i = 0; i != 20 && this->imu_.valid_updates == 0; i++) {
    const size_t before = this->bus_.fifo_bytes_read;
    this->imu_.loop();
    EXPECT_LE(this->bus_.fifo_bytes_read - before, 128U);
  }
  ASSERT_EQ(this->imu_.valid_updates, 1U);
  const motion::MotionData &data = this->imu_.latest;
  EXPECT_FLOAT_EQ(data.acceleration[0], 1.0f);
  EXPECT_FLOAT_EQ(data.acceleration[1], -1.0f);
  EXPECT_FLOAT_EQ(data.acceleration[2], 2.0f);
  EXPECT_FLOAT_EQ(data.angular_rate[0], 250.0f);
  EXPECT_FLOAT_EQ(data.angular_rate[1], -250.0f);
  EXPECT_FLOAT_EQ(data.angular_rate[2], 0.0f);
  EXPECT_TRUE(fifo.empty());

  // Between two samples the last one is still current
  ASSERT_TRUE(this->update_());
  EXPECT_FLOAT_EQ(this->imu_.latest.acceleration[2], 2.0f);
}

TEST_F(BHI260APTest, HasNoDataWhenOneSensorStops) {
  this->start_();
  auto &fifo = this->bus_.fifo[1];
  for (uint8_t running : {BHI260AP_SENSOR_ACCEL, BHI260AP_SENSOR_GYRO}) {
    add_sample(fifo, BHI260AP_SENSOR_ACCEL, 0, 0, 4096);
    add_sample(fifo, BHI260AP_SENSOR_GYRO, 0, 0, 0);
    ASSERT_TRUE(this->update_());
    EXPECT_FALSE(this->imu_.status_has_warning());

    (running == BHI260AP_SENSOR_ACCEL ? this->imu_.last_gyro_ : this->imu_.last_accel_) -= 5000;
    add_sample(fifo, running, 0, 0, 4096);
    EXPECT_FALSE(this->update_());
    EXPECT_TRUE(this->imu_.status_has_warning());
  }
}

TEST_F(BHI260APTest, ReadsTheBlockAgainAfterAFailedRead) {
  this->start_();
  this->update_();
  // Fails on the wakeup FIFO, then on the length, the first part and the second part of the non-wakeup FIFO
  for (int failing : {0, 1, 2, 3}) {
    auto &fifo = this->bus_.fifo[1];
    for (int16_t i = 0; i != 6; i++) {
      add_sample(fifo, BHI260AP_SENSOR_ACCEL, 0, 0, 4096 + failing);
      add_sample(fifo, BHI260AP_SENSOR_GYRO, 0, 0, 0);
    }
    this->bus_.aborts.clear();
    this->bus_.reads_until_failure = failing;
    EXPECT_FALSE(this->update_());
    EXPECT_TRUE(this->imu_.status_has_warning());

    EXPECT_FALSE(this->update_());
    EXPECT_EQ(this->bus_.aborts, (std::vector<uint8_t>{static_cast<uint8_t>(failing == 0 ? 0x02 : 0x04), 0}));
    const size_t before = this->bus_.fifo_bytes_read;
    EXPECT_FALSE(this->update_());
    EXPECT_EQ(this->bus_.fifo_bytes_read, before);

    this->imu_.resync_since_ -= 1000;
    ASSERT_TRUE(this->update_());
    EXPECT_FLOAT_EQ(this->imu_.latest.acceleration[2], (4096 + failing) / 4096.0f);
    EXPECT_FALSE(this->imu_.status_has_warning());
    EXPECT_TRUE(fifo.empty());
  }
}

}  // namespace esphome::bhi260ap::testing

#endif
