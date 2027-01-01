#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/motion/motion_component.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::bhi260ap {

static constexpr uint8_t BHI260AP_REG_CHAN_CMD = 0x00;
static constexpr uint8_t BHI260AP_REG_CHAN_FIFO_W = 0x01;   // Wakeup FIFO
static constexpr uint8_t BHI260AP_REG_CHAN_FIFO_NW = 0x02;  // Non-wakeup FIFO
static constexpr uint8_t BHI260AP_REG_HOST_INTERFACE_CTRL = 0x06;
static constexpr uint8_t BHI260AP_REG_HOST_INTERRUPT_CTRL = 0x07;
static constexpr uint8_t BHI260AP_REG_RESET_REQ = 0x14;
static constexpr uint8_t BHI260AP_REG_PRODUCT_ID = 0x1C;
static constexpr uint8_t BHI260AP_REG_KERNEL_VERSION = 0x20;
static constexpr uint8_t BHI260AP_REG_BOOT_STATUS = 0x25;
static constexpr uint8_t BHI260AP_REG_ERROR_VALUE = 0x2E;

// The chip needs some time after a command before its status shows the result
static constexpr uint32_t BHI260AP_POLL_INTERVAL_MS = 50;

static constexpr uint8_t BHI260AP_PRODUCT_ID = 0x89;

static constexpr uint8_t BHI260AP_BOOT_INTERFACE_READY = 0x10;
static constexpr uint8_t BHI260AP_BOOT_VERIFY_DONE = 0x20;
static constexpr uint8_t BHI260AP_BOOT_VERIFY_ERROR = 0x40;

static constexpr uint16_t BHI260AP_CMD_UPLOAD_TO_RAM = 0x0002;
static constexpr uint16_t BHI260AP_CMD_BOOT_RAM = 0x0003;
static constexpr uint16_t BHI260AP_CMD_CONFIG_SENSOR = 0x000D;
static constexpr uint16_t BHI260AP_CMD_CHANGE_RANGE = 0x000E;

// Virtual sensors, with the chip's bias correction
static constexpr uint8_t BHI260AP_SENSOR_ACCEL = 4;
static constexpr uint8_t BHI260AP_SENSOR_GYRO = 13;

static constexpr uint8_t BHI260AP_EVENT_META_WAKEUP = 248;
static constexpr uint8_t BHI260AP_EVENT_META = 254;
static constexpr uint8_t BHI260AP_META_SENSOR_ERROR = 11;
static constexpr uint8_t BHI260AP_META_FIFO_OVERFLOW = 12;

enum BHI260APState : uint8_t {
  BHI260AP_STATE_STARTING,
  BHI260AP_STATE_RESETTING,
  BHI260AP_STATE_UPLOADING,
  BHI260AP_STATE_VERIFYING,
  BHI260AP_STATE_BOOTING,
  BHI260AP_STATE_RUNNING,
};

enum BHI260APFifoResult : uint8_t {
  BHI260AP_FIFO_DONE,
  BHI260AP_FIFO_BUSY,
  BHI260AP_FIFO_FAILED,
};

/// Size of the FIFO event with this ID, including the ID byte, or 0 if it is not known.
uint8_t event_size(uint8_t id);

class BHI260APComponent : public motion::MotionComponent, public i2c::I2CDevice {
 public:
  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;

  void set_accel_range(uint16_t range) { this->accel_range_ = range; }
  void set_gyro_range(uint16_t range) { this->gyro_range_ = range; }
  void set_max_sample_rate(uint16_t rate) { this->max_sample_rate_ = rate; }
  /// `data` is in PROGMEM.
  void set_firmware(const uint8_t *data, size_t size) {
    this->firmware_ = data;
    this->firmware_size_ = size;
  }

 protected:
  /// Gives the latest samples; the FIFOs are read by `update()` and `loop()`.
  bool update_data(motion::MotionData &data) override;

  void enter_state_(BHI260APState state);
  /// Reset the chip and upload its firmware.
  void restart_();
  /// Restart after a failed start, or mark the component failed after the last attempt.
  void start_failed_(const LogString *reason);
  /// Age of the older of the two samples.
  uint32_t sample_age_() const;
  /// Read the next part of the FIFOs, and restart the chip if its samples have stopped.
  BHI260APFifoResult poll_fifos_();
  bool send_firmware_chunk_();
  bool send_command_(uint16_t command, const uint8_t *payload, size_t size);
  bool configure_sensor_(uint8_t sensor, uint16_t range, float rate);
  /// Read the next part of the FIFOs, keeping the latest sample of each sensor. Busy until both are read to their end.
  BHI260APFifoResult read_fifos_();
  BHI260APFifoResult fifo_failed_();
  /// Handle the complete events in `data`; returns the bytes used, or `size` with `skip_block_` set after an unknown
  /// event.
  size_t parse_events_(const uint8_t *data, size_t size);

  const uint8_t *firmware_{nullptr};
  size_t firmware_size_{0};
  size_t firmware_sent_{0};
  uint32_t state_since_{0};
  RateLimiter<BHI260AP_POLL_INTERVAL_MS> poll_;
  uint32_t last_accel_{0};
  uint32_t last_gyro_{0};
  uint32_t resync_since_{0};
  uint16_t accel_range_{4};
  uint16_t gyro_range_{2000};
  uint16_t max_sample_rate_{400};
  uint16_t fifo_remaining_{0};
  int16_t accel_[3]{};
  int16_t gyro_[3]{};
  BHI260APState state_{BHI260AP_STATE_STARTING};
  uint8_t start_attempts_{0};
  uint8_t fifo_reg_{BHI260AP_REG_CHAN_FIFO_W};
  uint8_t fifo_held_{0};
  uint8_t fifo_buffer_[64];
  bool skip_block_{false};
  bool abort_needed_{false};
  bool resyncing_{false};
  bool update_pending_{false};
  bool has_accel_{false};
  bool has_gyro_{false};
  HighFrequencyLoopRequester high_freq_;
};

}  // namespace esphome::bhi260ap
