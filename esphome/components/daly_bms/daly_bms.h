#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/frame_reader.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#include "esphome/components/uart/uart.h"

namespace esphome::daly_bms {

static constexpr uint8_t DALY_FRAME_SIZE = 13;

class DalyBmsComponent final : public PollingComponent, public uart::UARTDevice {
 public:
  DalyBmsComponent() = default;

#ifdef USE_SENSOR
  SUB_SENSORS((voltage, "Voltage"), (current, "Current"), (battery_level, "Battery Level"),
              (max_cell_voltage, "Max Cell Voltage"), (max_cell_voltage_number, "Max Cell Voltage Number"),
              (min_cell_voltage, "Min Cell Voltage"), (min_cell_voltage_number, "Min Cell Voltage Number"),
              (max_temperature, "Max Temperature"), (max_temperature_probe_number, "Max Temperature Probe Number"),
              (min_temperature, "Min Temperature"), (min_temperature_probe_number, "Min Temperature Probe Number"),
              (remaining_capacity, "Remaining Capacity"), (cells_number, "Cells Number"),
              (temperature_1, "Temperature 1"), (temperature_2, "Temperature 2"), (cell_1_voltage, "Cell 1 Voltage"),
              (cell_2_voltage, "Cell 2 Voltage"), (cell_3_voltage, "Cell 3 Voltage"),
              (cell_4_voltage, "Cell 4 Voltage"), (cell_5_voltage, "Cell 5 Voltage"),
              (cell_6_voltage, "Cell 6 Voltage"), (cell_7_voltage, "Cell 7 Voltage"),
              (cell_8_voltage, "Cell 8 Voltage"), (cell_9_voltage, "Cell 9 Voltage"),
              (cell_10_voltage, "Cell 10 Voltage"), (cell_11_voltage, "Cell 11 Voltage"),
              (cell_12_voltage, "Cell 12 Voltage"), (cell_13_voltage, "Cell 13 Voltage"),
              (cell_14_voltage, "Cell 14 Voltage"), (cell_15_voltage, "Cell 15 Voltage"),
              (cell_16_voltage, "Cell 16 Voltage"), (cell_17_voltage, "Cell 17 Voltage"),
              (cell_18_voltage, "Cell 18 Voltage"))
#endif

#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(status)
#endif

#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(charging_mos_enabled)
  SUB_BINARY_SENSOR(discharging_mos_enabled)
#endif

  void dump_config() override;
  void update() override;
  void loop() override;

  void set_address(uint8_t address) { this->addr_ = address; }

 protected:
  void request_data_(uint8_t data_id);
  // all frames of the response to the last request are in
  bool response_complete_() const;
  /// Returns false for a frame that is not a BMS response or fails the checksum
  bool handle_frame_(const uint8_t *frame);

  uint8_t addr_;

  // A5, address, data ID, length 8, 8 data bytes, sum8; every request and response has 8 data bytes
  using Frame = FrameFormat<FrameHeader<0xA5>, FrameFixedLength<DALY_FRAME_SIZE>>;
  LengthFrameReader<DALY_FRAME_SIZE, Frame> reader_;
  uint32_t last_transmission_{0};
  bool trigger_next_{false};
  // update() asked for a request cycle; it starts once no cycle is running. The first one runs at boot.
  bool cycle_requested_{true};
  // a cycle is running until the response to its last request is in or has timed out
  bool cycle_running_{false};
  // valid frames answering the last request
  uint8_t frames_received_{0};
  // frames of a cell voltage response, from the cell count in the status response; 0 until it is known
  uint8_t cell_frames_{0};
  // frames of a temperature response, seven probes per frame
  uint8_t temperature_frames_{1};
  uint8_t last_request_{0};
  // index of the next request of the cycle
  uint8_t next_request_{0};
};

}  // namespace esphome::daly_bms
