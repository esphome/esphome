#pragma once

#include "esphome/core/component.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/hal.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::apc1 {

static constexpr uint8_t APC1_HEADER_1 = 0x42;
static constexpr uint8_t APC1_HEADER_2 = 0x4D;
static constexpr uint8_t APC1_FRAME_HEADER_SIZE = 4;  // 2 start bytes (0x42, 0x4D) + 2 frame length bytes
static constexpr uint8_t APC1_FRAME_SIZE_MEASUREMENT = 64;
static constexpr uint8_t APC1_FRAME_SIZE_DEVICE_INFO = 23;
static constexpr uint8_t APC1_FRAME_SIZE_COMMAND_RESPONSE = 8;
static constexpr uint8_t APC1_COMMAND_FRAME_SIZE = 7;

enum class APC1Command : uint8_t {
  APC1_COMMAND_MEASUREMENT_MODE = 0xE1,
  APC1_COMMAND_REQUEST_MEASUREMENT = 0xE2,
  APC1_COMMAND_OPERATION_MODE = 0xE4,
  APC1_COMMAND_READ_SENSOR_VERSION = 0xE9,
};

static constexpr uint16_t APC1_MEASUREMENT_MODE_PASSIVE = 0x0000;
static constexpr uint16_t APC1_MEASUREMENT_MODE_ACTIVE = 0x0001;

static constexpr uint16_t APC1_OPERATING_MODE_IDLE = 0x0000;
static constexpr uint16_t APC1_OPERATING_MODE_STANDARD = 0x0001;

class APC1Component final : public uart::UARTDevice, public Component {
  SUB_SENSORS((pm_1_0, "PM1.0"),                     //
              (pm_2_5, "PM2.5"),                     //
              (pm_10_0, "PM10.0"),                   //
              (pm_1_0_std, "PM1.0 Standard"),        //
              (pm_2_5_std, "PM2.5 Standard"),        //
              (pm_10_0_std, "PM10.0 Standard"),      //
              (pm_0_3um, "PM >0.3um"),               //
              (pm_0_5um, "PM >0.5um"),               //
              (pm_1_0um, "PM >1.0um"),               //
              (pm_2_5um, "PM >2.5um"),               //
              (pm_5_0um, "PM >5.0um"),               //
              (pm_10_0um, "PM >10.0um"),             //
              (tvoc, "TVOC"),                        //
              (eco2, "eCO2"),                        //
              (aqi, "AQI"),                          //
              (temperature, "Temperature"),          //
              (humidity, "Humidity"),                //
              (raw_temperature, "Raw Temperature"),  //
              (raw_humidity, "Raw Humidity"),        //
              (rs0, "RS0"),                          //
              (rs2, "RS2"),                          //
              (rs3, "RS3"),                          //
              (error_code, "Error Code"))

 public:
  void setup() override;
  void dump_config() override;
  void loop() override;

  void set_active_mode();
  void set_passive_mode();
  void request_measurement();
  void set_idle_mode();
  void set_measurement_mode();

  void set_set_pin(GPIOPin *set_pin) { this->set_pin_ = set_pin; }
  void set_reset_pin(GPIOPin *reset_pin) { this->reset_pin_ = reset_pin; }

 protected:
  void send_command_(APC1Command cmd, uint16_t data);
  void initialize_device_();
  /// Restarts the no-data watchdog so a mode change gets the same grace period as a cold boot
  void arm_watchdog_();
  /// Returns false for a frame that fails the checksum
  bool parse_frame_(const uint8_t *frame, uint8_t total_len);
  void parse_measurement_frame_(const uint8_t *frame);
  void parse_device_info_frame_(const uint8_t *frame);

  GPIOPin *set_pin_{nullptr};
  GPIOPin *reset_pin_{nullptr};
  uint32_t last_transmission_{0};
  uint32_t last_valid_frame_{0};
  uint32_t last_init_attempt_{0};
  // 42 4D, payload length (2, BE), payload ending in its checksum (2)
  using PayloadLength = PayloadLengthU16BE<LengthField{.offset = 2}>;
  using Frame =
      FrameFormat<FrameHeader<APC1_HEADER_1, APC1_HEADER_2>, PayloadLength, FrameMinLength<APC1_FRAME_HEADER_SIZE + 2>>;
  LengthFrameReader<APC1_FRAME_SIZE_MEASUREMENT, Frame> reader_;
  uint8_t last_error_code_{0xFF};
  bool active_mode_{true};
  bool idle_{false};
  bool gas_warming_up_{false};
};

}  // namespace esphome::apc1
