#pragma once

#include <array>
#include <span>

#include "esphome/components/audio_dac/audio_dac.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

namespace esphome::tas58xx {

enum DacMode : uint8_t {
  DAC_MODE_BTL = 0,   // Bridge tied load, two speakers
  DAC_MODE_PBTL = 1,  // Parallel bridge tied load, one speaker
};

/// DEVICE_CTRL_1 DAMP_MOD values, the same on all models
enum Modulation : uint8_t {
  MODULATION_BD_MODE = 0,
  MODULATION_1SPW_MODE = 1,
};

enum MixerMode : uint8_t {
  MIXER_MODE_STEREO = 0,
  MIXER_MODE_STEREO_INVERSE,
  MIXER_MODE_MONO,
  MIXER_MODE_LEFT,
  MIXER_MODE_RIGHT,
};

/// Fault binary sensors that map to a single fault bit. Note that ordering is important.
/// The Python FAULT_SENSORS list in binary_sensor.py uses the same names and ordering.
enum FaultSensor : uint8_t {
  // Faults common to TAS5805M and TAS5825M
  FAULT_SENSOR_LEFT_CHANNEL_DC_FAULT,
  FAULT_SENSOR_RIGHT_CHANNEL_DC_FAULT,
  FAULT_SENSOR_LEFT_CHANNEL_OVER_CURRENT,
  FAULT_SENSOR_RIGHT_CHANNEL_OVER_CURRENT,
  FAULT_SENSOR_OTP_CRC_CHECK,
  FAULT_SENSOR_BQ_WRITE_FAILED,
  FAULT_SENSOR_CLOCK_FAULT,
  FAULT_SENSOR_PVDD_OVER_VOLTAGE,
  FAULT_SENSOR_PVDD_UNDER_VOLTAGE,
  FAULT_SENSOR_OVER_TEMP_SHUTDOWN,
  FAULT_SENSOR_OVER_TEMP_WARNING,
  // Faults available for TAS5825M Only
  FAULT_SENSOR_LOAD_EEPROM_ERROR,
  FAULT_SENSOR_RIGHT_CHANNEL_CBC_OVER_CURRENT,
  FAULT_SENSOR_LEFT_CHANNEL_CBC_OVER_CURRENT,
  FAULT_SENSOR_LEFT_CHANNEL_CBC_OVER_CURRENT_WARNING,
  FAULT_SENSOR_RIGHT_CHANNEL_CBC_OVER_CURRENT_WARNING,
  FAULT_SENSOR_OVER_TEMP_146C_WARNING,
  // FAULT_SENSOR_OVER_TEMP_122C_WARNING,
  // FAULT_SENSOR_OVER_TEMP_112C_WARNING,
  FAULT_SENSOR_COUNT,  // keep last
};

// compile time check
static_assert(
    FAULT_SENSOR_COUNT == 17,
    "enum FaultSensor altered: Update FAULT_SENSORS in binary_sensor.py and fault_sensor_bits in each model's cpp");

/// ModelInfo::fault_sensor_bits value for a FaultSensor that the model does not have.
static constexpr uint8_t NO_BIT = 0xFF;
/// fault_output_pin_ value for no fault output
static constexpr uint8_t FAULT_OUTPUT_NONE = 0xFF;

/// Everything that differs between models of the family. One constant instance exists per model, see
/// model_*.cpp, and each TAS58xx instance points to the one for its model.
///
/// Fault bits are packed into a 32 bit word: CHAN_FAULT, GLOBAL_FAULT1, GLOBAL_FAULT2 and OT_WARNING, one byte
/// each, from low to high. A bit index is register * 8 + bit.
struct ModelInfo {
  const LogString *(*name)();
  /// Remainder of the startup sequence, run after the reset, as {register, value} pairs in PROGMEM
  const i2c::I2CRegValue *startup_sequence;
  uint8_t startup_sequence_length;
  /// Location of the four 9.23 fixed point input mixer coefficients: LEFT_TO_LEFT, RIGHT_TO_LEFT, LEFT_TO_RIGHT,
  /// RIGHT_TO_RIGHT
  uint8_t mixer_book;
  uint8_t mixer_page;
  uint8_t mixer_register;
  /// Faults logged as errors and reported by have_fault
  uint32_t fault_error_mask;
  /// Faults logged as warnings
  uint32_t fault_warning_mask;
  /// Faults that keep the output off until cleared by activate()
  uint32_t fault_output_off_mask;
  /// Faults that stay set after the condition is gone and are cleared after each read
  uint32_t fault_latched_mask;
  const LogString *(*fault_name)(uint8_t index);
  /// Bit index for each FaultSensor, NO_BIT used where the model does not have that fault bit
  uint8_t fault_sensor_bits[FAULT_SENSOR_COUNT];
  /// Number of pins that can report FAULTZ: pin n is selected at 0x61 + n and enabled by bit n of 0x60
  uint8_t fault_output_pins;
  /// Name of FAULTZ pin n, for dump_config
  const LogString *(*fault_output_name)(uint8_t pin);
#ifdef USE_TAS58XX_DSP_FILTERS
  /// First EQ biquad (BQ1 left) in book 0xAA; 15 left then 15 right follow, 20 bytes each
  uint8_t biquad_page;
  uint8_t biquad_register;
  /// Location and length of the EQ control
  uint8_t eq_control_book;
  uint8_t eq_control_page;
  uint8_t eq_control_register;
  uint8_t eq_control_length;
  /// EQ on: unique left/right coefficients, EQ not bypassed
  uint8_t eq_control_on[8];
#ifdef USE_TAS58XX_EQ_MODE
  /// The same with the EQ bypassed: the EQ mode switch's off state when no EQ entry is always on
  uint8_t eq_control_bypass[8];
#endif
#endif
};

#ifdef USE_TAS58XX_DSP_FILTERS
/// Biquads per channel in the EQ; same as BIQUADS_PER_CHANNEL in audio_dac.py
static constexpr uint8_t TAS58XX_BIQUADS_PER_CHANNEL = 15;
/// Raw biquad BQ number for a channel the biquad does not apply to; same as NO_BQ in audio_dac.py
static constexpr uint8_t NO_BQ = 0xFF;
/// EQ channels: left biquads come first in DSP memory, then right
static constexpr uint8_t TAS58XX_CHANNEL_LEFT = 0;
static constexpr uint8_t TAS58XX_CHANNEL_RIGHT = 1;

struct RawBiquad {
  std::array<uint32_t, 5> words;
  std::array<uint8_t, 2> bq;  // BQ number per channel, NO_BQ where it does not apply
  uint8_t channels_to_write;  // Bit per channel: 1 << TAS58XX_CHANNEL_LEFT or _RIGHT
  bool always_on;             // false: the EQ mode switch turns it off
};
#endif

#ifdef USE_TAS58XX_TAS5805M
extern const ModelInfo TAS5805M_MODEL;
#endif
#ifdef USE_TAS58XX_TAS5825M
extern const ModelInfo TAS5825M_MODEL;
#endif

class TAS58xx : public audio_dac::AudioDac, public PollingComponent, public i2c::I2CDevice {
 public:
  explicit TAS58xx(const ModelInfo *model) : model_(model) {}

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::IO; }
  void update() override;
#ifdef USE_TAS58XX_DSP_FILTERS
  /// Writes pending EQ items in Play, one per call; disabled while nothing is pending
  void loop() override;
  /// Codegen only: storage for every raw biquad, before add_raw_biquad
  void set_raw_biquad_storage(std::span<RawBiquad> storage) { this->raw_biquads_.init(storage); }
  /// Codegen only: add a raw biquad; left_bq / right_bq 0-14 (BQ1-BQ15), or NO_BQ for a channel it does not apply to.
  /// always_on false: the EQ mode switch turns it off
  void add_raw_biquad(uint8_t left_bq, uint8_t right_bq, const std::array<uint32_t, 5> &words, bool always_on = true);
  /// Codegen only: DSP biquads used on each channel, and how many of them are always on
  void set_raw_biquad_counts(uint8_t left, uint8_t right, [[maybe_unused]] uint8_t always_on) {
    this->raw_biquads_left_ = left;
    this->raw_biquads_right_ = right;
#ifdef USE_TAS58XX_EQ_MODE
    this->raw_biquads_always_on_ = always_on;
#endif
  }
#ifdef USE_TAS58XX_EQ_MODE
  SUB_SWITCH(eq_mode)
  /// The EQ mode switch: off bypasses the EQ, or writes flat biquads in place of the ones not always on. Written in
  /// Play under the mute; false if the mute write failed (nothing changed)
  bool set_eq_mode(bool on);
#endif
#endif

  /// Clear faults, leave deep sleep and switch to play; the device waits in Hi-Z until an I2S clock is present.
  /// This is also how the output is restarted after a DC or over current fault.
  void activate();
  /// Switch to deep sleep, the lowest power state that keeps I2C and the DSP running.
  void deactivate();

  bool set_mute_off() override { return this->set_mute_(false); }
  bool set_mute_on() override { return this->set_mute_(true); }
  bool set_volume(float volume) override;

  /// The user's mute; while the EQ is being written the chip stays muted whatever this says
  bool is_muted() override { return this->is_muted_; }
  float volume() override { return this->volume_; }

  void on_audio_started() override;

  void set_enable_pin(GPIOPin *enable_pin) { this->enable_pin_ = enable_pin; }
  void set_analog_gain(float analog_gain_db) { this->analog_gain_db_ = analog_gain_db; }
  void set_dac_mode(DacMode dac_mode) { this->dac_mode_ = dac_mode; }
  /// pin: 0 to 2 for GPIOn on TAS5825M, 0 for ADR on TAS5805M; leave unset for no fault output
  void set_fault_output(uint8_t pin) { this->fault_output_pin_ = pin; }
  void set_mixer_mode(MixerMode mixer_mode) { this->mixer_mode_ = mixer_mode; }
  void set_modulation(Modulation modulation) { this->modulation_ = modulation; }
  void set_volume_min_db(float volume_min_db) { this->volume_min_db_ = volume_min_db; }
  void set_volume_max_db(float volume_max_db) { this->volume_max_db_ = volume_max_db; }

#ifdef USE_SELECT
  SUB_SELECT(mixer_mode)
  /// Change input mixer; except if invalid for dac_mode. Written immediately if playing, otherwise when audio starts
  void apply_mixer_mode(MixerMode mixer_mode);
#endif

#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(have_fault)
  void set_fault_binary_sensor(FaultSensor fault, binary_sensor::BinarySensor *sensor) {
    this->fault_binary_sensors_[fault] = sensor;
  }
#endif
#ifdef USE_SWITCH
  SUB_SWITCH(activate)
  /// The activate switch: on activates the amplifier (play), off puts it into deep sleep
  void set_active(bool active) {
    if (active) {
      this->activate();
    } else {
      this->deactivate();
    }
  }
#endif

 protected:
  /// Publish the activate switch state, if there is one
  void publish_active_(bool active);
  bool select_book_page_(uint8_t book, uint8_t page);
  /// Write bytes at book / page / register, continuing on the next page at 0x08 past 0x7F. Selects the book and page
  /// only when they change and leaves them selected; the control register accesses below select book 0 page 0 first.
  bool write_dsp_bytes_(uint8_t book, uint8_t page, uint8_t reg, const uint8_t *data, uint8_t length);
  /// Select book 0 page 0; no writes if already selected
  bool return_to_book0_page0_();
  bool init_();
  bool write_ctrl_state_(uint8_t state, bool muted);
  bool set_mute_(bool muted);
  bool write_volume_();
  bool write_mixer_();
  bool read_faults_();
  /// Read POWER_STATE, masked to device state; false if select or read failed
  bool read_power_state_(uint8_t &power_state);
  /// Write DSP settings not written since last reset; call only while DSP is writable
  void write_dsp_();
#ifdef USE_SELECT
  /// Show current mixer mode on mixer mode select
  void publish_mixer_mode_();
#endif
#ifdef USE_TAS58XX_DSP_FILTERS
  /// Mark EQ control and every raw biquad pending, after a reset
  void mark_eq_pending_();
  /// Audio restart or deep sleep during EQ write: write all EQ again once loop() sees Play
  void restart_eq_write_();
  bool eq_pending_() const;
  /// The EQ control bytes for the current EQ mode
  const uint8_t *eq_control_bytes_() const;
  /// A raw biquad's words for current EQ mode: its own, or flat when the EQ mode switch has turned it off
  const std::array<uint32_t, 5> &raw_biquad_words_(const RawBiquad &biquad) const;
  /// Write next pending EQ item (the EQ control, or up to 5 raw biquads of one channel); false if the write failed
  bool write_next_eq_item_();
  /// Page and register of a biquad: channel TAS58XX_CHANNEL_LEFT or _RIGHT; BQ 0-14
  void biquad_location_(uint8_t channel, uint8_t bq, uint8_t &page, uint8_t &reg) const;
  /// Write count biquads from first_bq on; false if the write failed or the DSP reports a failed biquad write
  bool write_biquads_(uint8_t channel, uint8_t first_bq, const uint8_t *bytes, uint8_t count);
  /// Release the forced EQ mute after the last EQ write: the DSP now follows the user's mute state
  bool release_eq_force_mute_();
  /// Set the warning status (default: EQ write incomplete) and stop the loop; the output stays muted
  void eq_write_failed_(const LogString *message = nullptr);
  void stop_eq_loop_();
#ifdef USE_TAS58XX_EQ_MODE
  /// Time the mute ramp needs from full volume at the input rate read from FS_MON; worst case if the read fails
  uint8_t mute_ramp_ms_();
#endif

  StaticFixedVector<RawBiquad> raw_biquads_;
#ifdef USE_TAS58XX_EQ_MODE
  uint32_t eq_ramp_end_ms_{0};  // EQ writes wait until here for the mute ramp to end
#endif
#endif

  const ModelInfo *model_;
  GPIOPin *enable_pin_{nullptr};
#ifdef USE_BINARY_SENSOR
  std::array<binary_sensor::BinarySensor *, FAULT_SENSOR_COUNT> fault_binary_sensors_{};
#endif
  float volume_{0};
  float analog_gain_db_{-15.5f};
  float volume_min_db_{-103.0f};
  float volume_max_db_{24.0f};
  uint32_t logged_faults_{0};  // Fault bits as last logged, packed like the fault masks
  DacMode dac_mode_{DAC_MODE_BTL};
  uint8_t fault_output_pin_{FAULT_OUTPUT_NONE};  // No fault output: the pin keeps its power on state
  MixerMode mixer_mode_{MIXER_MODE_STEREO};
  Modulation modulation_{MODULATION_BD_MODE};
  uint8_t ctrl_state_{0};
  uint8_t power_state_{0xFF};  // Last POWER_STATE seen by update(), 0xFF until the first read
  uint8_t selected_book_{0};   // Book and page last selected; 0xFF when unknown after a failed write
  uint8_t selected_page_{0};
  bool mixer_written_{false};  // False while mixer write is pending
#ifdef USE_TAS58XX_DSP_FILTERS
  HighFrequencyLoopRequester high_freq_;  // Fast loop while EQ items are pending
  uint8_t raw_biquads_left_{0};           // DSP biquads used per channel, from codegen
  uint8_t raw_biquads_right_{0};
  bool eq_control_written_{false};
  bool eq_force_mute_{false};     // Output muted until every EQ write has succeeded
  bool eq_failed_{false};         // An EQ write failed: its warning stays until the EQ is written
  bool eq_write_running_{false};  // An EQ write run is in progress; the power state was read at its start
#ifdef USE_TAS58XX_EQ_MODE
  bool eq_ramp_wait_{false};          // Mute ramp wait active
  bool eq_on_{true};                  // EQ mode switch state; on at every boot
  uint8_t raw_biquads_always_on_{0};  // 0: EQ off bypasses the EQ instead of writing flat biquads
#endif
#endif
};

}  // namespace esphome::tas58xx
