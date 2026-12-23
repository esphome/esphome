#include "tas58xx.h"

#include <algorithm>
#include <cmath>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::tas58xx {

ESPHOME_LOG_TAG(TAG, "tas58xx");

static constexpr uint8_t TAS58XX_PAGE_SELECT = 0x00;  // Page Select, in every book
static constexpr uint8_t TAS58XX_BOOK_SELECT = 0x7F;  // Book Select, on page 0 of every book
static constexpr uint8_t TAS58XX_BOOK_CONTROL = 0x00;
static constexpr uint8_t TAS58XX_PAGE_0 = 0x00;

/* BOOK 0x00, PAGE 0x00 */
static constexpr uint8_t TAS58XX_RESET_CTRL = 0x01;
static constexpr uint8_t TAS58XX_RESET_CTRL_ALL = 0x11;  // Reset DSP/control port and registers
static constexpr uint8_t TAS58XX_DEVICE_CTRL_1 = 0x02;
static constexpr uint8_t TAS58XX_DEVICE_CTRL_1_PBTL = (1 << 2);
static constexpr uint8_t TAS58XX_DEVICE_CTRL_1_1SPW = 0x01;  // DAMP_MOD = 01
static constexpr uint8_t TAS58XX_DEVICE_CTRL_2 = 0x03;
static constexpr uint8_t TAS58XX_DEVICE_CTRL_2_MUTE = (1 << 3);
static constexpr uint8_t TAS58XX_CTRL_STATE_MASK = 0x03;  // DEVICE_CTRL_2 and POWER_STATE
static constexpr uint8_t TAS58XX_CTRL_STATE_DEEP_SLEEP = 0x00;
static constexpr uint8_t TAS58XX_CTRL_STATE_SLEEP = 0x01;
static constexpr uint8_t TAS58XX_CTRL_STATE_HIZ = 0x02;
static constexpr uint8_t TAS58XX_CTRL_STATE_PLAY = 0x03;
static constexpr uint8_t TAS58XX_CTRL_STATE_UNKNOWN = 0xFF;  // Not a device value, forces the next update to act
static constexpr uint8_t TAS58XX_DIG_VOL = 0x4C;  // 0x00 = +24 dB to 0xFE = -103 dB in 0.5 dB steps, 0xFF = mute
static constexpr uint8_t TAS58XX_DIG_VOL_0DB = 0x30;
static constexpr uint8_t TAS58XX_DIG_VOL_MINUS_103DB = 0xFE;
static constexpr uint8_t TAS58XX_AGAIN = 0x54;  // 0x00 = 0 dB to 0x1F = -15.5 dB in 0.5 dB steps
static constexpr uint8_t TAS58XX_AGAIN_MINUS_15_5DB = 0x1F;
static constexpr uint8_t TAS58XX_BQ_WR_CTRL1 = 0x5C;
static constexpr uint8_t TAS58XX_BQ_WR_FIRST_COEF = 0x01;  // The next coefficient is the first of a biquad
static constexpr uint8_t TAS58XX_GPIO_CTRL = 0x60;         // ADR_PIN_CTRL on TAS5805M: output enable, bit n for pin n
static constexpr uint8_t TAS58XX_GPIO0_SEL = 0x61;         // ADR_PIN_CONFIG on TAS5805M: pin n is selected at 0x61 + n
static constexpr uint8_t TAS58XX_GPIO_SEL_FAULTZ = 0x0B;   // pin function: FAULTZ output
static constexpr uint8_t TAS58XX_FS_MON = 0x37;            // bits 3-0: detected input rate code
static constexpr uint8_t TAS58XX_FS_MON_CODE_MASK = 0x0F;
static constexpr uint8_t TAS58XX_POWER_STATE = 0x68;
static constexpr uint8_t TAS58XX_CHAN_FAULT = 0x70;  // GLOBAL_FAULT1, GLOBAL_FAULT2 and OT_WARNING follow
static constexpr uint8_t TAS58XX_FAULT_REGISTER_COUNT = 4;
static constexpr uint8_t TAS58XX_GLOBAL_FAULT1 = 0x71;
static constexpr uint8_t TAS58XX_BQ_WR_ERROR = 0x40;  // GLOBAL_FAULT1: the last biquad write failed
static constexpr uint8_t TAS58XX_FAULT_CLEAR = 0x78;
static constexpr uint8_t TAS58XX_FAULT_CLEAR_ANALOG = 0x80;

/* Input mixer, four 9.23 fixed point big endian coefficients at a location that differs per model */
static constexpr uint8_t TAS58XX_MIXER_COEFFICIENT_SIZE = 4;
// Only the second byte differs between mute, -6 dB and 0 dB
static constexpr uint8_t TAS58XX_MIXER_MUTE = 0x00;
static constexpr uint8_t TAS58XX_MIXER_MINUS_6DB = 0x40;
static constexpr uint8_t TAS58XX_MIXER_0DB = 0x80;

/* DSP memory pages hold data registers 0x08 to 0x7F; a write past 0x7F continues on the next page */
static constexpr uint8_t TAS58XX_DSP_FIRST_REGISTER = 0x08;
static constexpr uint8_t TAS58XX_DSP_PAGE_END = 0x80;
static constexpr uint8_t TAS58XX_UNKNOWN_BOOK_PAGE = 0xFF;

#ifdef USE_TAS58XX_DSP_FILTERS
static constexpr uint8_t TAS58XX_DSP_PAGE_BYTES = TAS58XX_DSP_PAGE_END - TAS58XX_DSP_FIRST_REGISTER;
/* EQ biquads: book 0xAA, b0 b1 b2 a1 a2 as 5.27 fixed point big endian words */
static constexpr uint8_t TAS58XX_EQ_BOOK = 0xAA;
static constexpr uint8_t TAS58XX_BIQUAD_BYTES = 20;
static constexpr uint8_t TAS58XX_BIQUADS_PER_WRITE = 5;  // 100 bytes keep a loop() call short on a slow I2C bus
#ifdef USE_TAS58XX_EQ_MODE
// What the TI tuning software writes for All Pass
static constexpr std::array<uint32_t, 5> FLAT_BIQUAD{0x08000000, 0, 0, 0, 0};
// Mute ramp from full volume: 254 steps of one input sample (DIG_VOL_CTRL2 at reset) plus 2 ms; no status when done
static constexpr uint8_t MUTE_RAMP_48K_MS = 10;    // FS_MON code 0x9: 48 and 44.1 kHz
static constexpr uint8_t MUTE_RAMP_96K_MS = 5;     // codes 0xB and 0xD: 88.2 to 192 kHz
static constexpr uint8_t MUTE_RAMP_WORST_MS = 34;  // 8 kHz, other codes, FS error or failed read
#endif
#endif

static constexpr uint32_t PDN_LOW_MS = 1;
static constexpr uint32_t PDN_TO_I2C_MS = 5;  // Minimum time from PDN high to I2C access
static constexpr uint32_t RESET_SETTLE_MS = 5;

static const LogString *power_state_name(uint8_t state) {
  if (state == TAS58XX_CTRL_STATE_DEEP_SLEEP)
    return LOG_STR("Deep sleep");
  if (state == TAS58XX_CTRL_STATE_SLEEP)
    return LOG_STR("Sleep");
  if (state == TAS58XX_CTRL_STATE_HIZ)
    return LOG_STR("Hi-Z");
  return LOG_STR("Play");
}

// DSP coefficients can only be written while I2S clock runs, i.e. in Play (datasheet 7.5.3.1)
static bool dsp_writable(uint8_t power_state) { return power_state == TAS58XX_CTRL_STATE_PLAY; }

#ifdef USE_TAS58XX_DSP_FILTERS
// Channels a raw biquad applies to (left, right or both)
static uint8_t channels_biquad_applies_to(const RawBiquad &biquad) {
  uint8_t channels = 0;
  for (const uint8_t channel : {TAS58XX_CHANNEL_LEFT, TAS58XX_CHANNEL_RIGHT}) {
    if (biquad.bq[channel] != NO_BQ)
      channels |= 1 << channel;
  }
  return channels;
}
#endif

static const LogString *mixer_mode_name(MixerMode mixer_mode) {
  if (mixer_mode == MIXER_MODE_STEREO_INVERSE)
    return LOG_STR("Stereo inverse");
  if (mixer_mode == MIXER_MODE_MONO)
    return LOG_STR("Mono");
  if (mixer_mode == MIXER_MODE_LEFT)
    return LOG_STR("Left");
  if (mixer_mode == MIXER_MODE_RIGHT)
    return LOG_STR("Right");
  return LOG_STR("Stereo");
}

void TAS58xx::setup() {
#ifdef USE_TAS58XX_DSP_FILTERS
  // set_eq_mode() before setup() can start the fast loop; write_dsp_() enables the loop when the EQ has work
  this->stop_eq_loop_();
#endif
  pulse_reset(this->enable_pin_, {.low_ms = PDN_LOW_MS, .high_after_ms = PDN_TO_I2C_MS});
  if (!this->setup_check(this->init_())) {
    if (this->enable_pin_ != nullptr) {
      this->enable_pin_->digital_write(false);
    }
    return;
  }
  this->publish_active_(true);  // init_() leaves the device in play
#ifdef USE_TAS58XX_EQ_MODE
  PUBLISH_STATE(this->eq_mode_switch_, this->eq_on_);
#endif
#ifdef USE_SELECT
  // After init, so an on_value handler acts on a ready amplifier and init does not undo it
  this->publish_mixer_mode_();
#endif
}

bool TAS58xx::select_book_page_(uint8_t book, uint8_t page) {
  // The book can only be changed from page 0
  const bool ok = this->write_byte(TAS58XX_PAGE_SELECT, TAS58XX_PAGE_0) &&
                  this->write_byte(TAS58XX_BOOK_SELECT, book) && this->write_byte(TAS58XX_PAGE_SELECT, page);
  this->selected_book_ = ok ? book : TAS58XX_UNKNOWN_BOOK_PAGE;
  this->selected_page_ = ok ? page : TAS58XX_UNKNOWN_BOOK_PAGE;
  return ok;
}

bool TAS58xx::write_dsp_bytes_(uint8_t book, uint8_t page, uint8_t reg, const uint8_t *data, uint8_t length) {
  while (length > 0) {
    if (book != this->selected_book_) {
      if (!this->select_book_page_(book, page))
        return false;
    } else if (page != this->selected_page_) {
      const bool ok = this->write_byte(TAS58XX_PAGE_SELECT, page);
      this->selected_page_ = ok ? page : TAS58XX_UNKNOWN_BOOK_PAGE;
      if (!ok)
        return false;
    }
    const uint8_t chunk = std::min<uint8_t>(length, TAS58XX_DSP_PAGE_END - reg);
    if (!this->write_bytes(reg, data, chunk))
      return false;
    data += chunk;
    length -= chunk;
    page++;
    reg = TAS58XX_DSP_FIRST_REGISTER;
  }
  return true;
}

bool TAS58xx::return_to_book0_page0_() {
  if (this->selected_book_ == TAS58XX_BOOK_CONTROL && this->selected_page_ == TAS58XX_PAGE_0)
    return true;
  return this->select_book_page_(TAS58XX_BOOK_CONTROL, TAS58XX_PAGE_0);
}

bool TAS58xx::init_() {
  // Header of every TI PurePath Console export: select book 0 in case the MCU restarted without a PDN toggle,
  // silence the output with Hi-Z, reset the DSP and the control registers, then return to Hi-Z
  if (!this->select_book_page_(TAS58XX_BOOK_CONTROL, TAS58XX_PAGE_0) ||
      !this->write_byte(TAS58XX_DEVICE_CTRL_2, TAS58XX_CTRL_STATE_HIZ) ||
      !this->write_byte(TAS58XX_RESET_CTRL, TAS58XX_RESET_CTRL_ALL) ||
      !this->write_byte(TAS58XX_DEVICE_CTRL_2, TAS58XX_CTRL_STATE_HIZ)) {
    ESP_LOGE(TAG, "I2C write failed during reset");
    return false;
  }
  delay(RESET_SETTLE_MS);
#ifdef USE_TAS58XX_DSP_FILTERS
  // The reset cleared the DSP memory; set before the write that leaves Hi-Z, so the chip starts muted
  this->mark_eq_pending_();
#endif

  if (!this->write_registers(this->model_->startup_sequence, this->model_->startup_sequence_length)) {
    ESP_LOGE(TAG, "I2C write failed during init");
    return false;
  }

  // The I2C address is latched at power up, so ADR can now be an output. The pin function is written before the
  // output enable, so the pin never drives another function.
  if (this->fault_output_pin_ != FAULT_OUTPUT_NONE) {
    // The setter is public, so only write this model's pins; YAML only allows the pins of the model
    if (this->fault_output_pin_ >= this->model_->fault_output_pins) {
      ESP_LOGW(TAG, "Invalid fault output index %u", this->fault_output_pin_);
    } else if (!this->write_byte(TAS58XX_GPIO0_SEL + this->fault_output_pin_, TAS58XX_GPIO_SEL_FAULTZ) ||
               !this->write_byte(TAS58XX_GPIO_CTRL, static_cast<uint8_t>(1 << this->fault_output_pin_))) {
      ESP_LOGE(TAG, "I2C write failed during init");
      return false;
    }
  }

  // Setters are public, so keep the values inside the register ranges
  const uint8_t again =
      static_cast<uint8_t>(lroundf(clamp(-this->analog_gain_db_ * 2.0f, 0.0f, float{TAS58XX_AGAIN_MINUS_15_5DB})));
  const uint8_t device_ctrl_1 = (this->dac_mode_ == DAC_MODE_PBTL ? TAS58XX_DEVICE_CTRL_1_PBTL : 0) |
                                (this->modulation_ == MODULATION_1SPW_MODE ? TAS58XX_DEVICE_CTRL_1_1SPW : 0);
  if (!this->write_byte(TAS58XX_DEVICE_CTRL_1, device_ctrl_1) || !this->write_byte(TAS58XX_AGAIN, again) ||
      !this->write_volume_() || !this->write_ctrl_state_(TAS58XX_CTRL_STATE_PLAY, this->is_muted_) ||
      !this->write_byte(TAS58XX_FAULT_CLEAR, TAS58XX_FAULT_CLEAR_ANALOG)) {
    ESP_LOGE(TAG, "I2C write failed during init");
    return false;
  }
  // The mixer is written once the I2S clocks run, see on_audio_started() and update()
  this->power_state_ = TAS58XX_CTRL_STATE_UNKNOWN;
  this->mixer_written_ = false;
  return true;
}

void TAS58xx::activate() {
  if (this->is_failed())
    return;
  ESP_LOGD(TAG, "[0x%02X] Activating", this->address_);
  if (!this->return_to_book0_page0_()) {
    ESP_LOGE(TAG, "Failed to select the control port");
    return;
  }
  // Also the way to restart the output after a DC or over current fault
  if (!this->write_byte(TAS58XX_FAULT_CLEAR, TAS58XX_FAULT_CLEAR_ANALOG)) {
    ESP_LOGW(TAG, "Failed to clear faults");
  }
  const bool muted = this->is_muted_;
  // Leaving deep sleep needs this sequence to reset the internal state machine, see datasheet 7.4.5
  if (this->ctrl_state_ == TAS58XX_CTRL_STATE_DEEP_SLEEP &&
      !(this->write_ctrl_state_(TAS58XX_CTRL_STATE_HIZ, muted) &&
        this->write_ctrl_state_(TAS58XX_CTRL_STATE_DEEP_SLEEP, muted) &&
        this->write_ctrl_state_(TAS58XX_CTRL_STATE_HIZ, muted))) {
    return;
  }
  if (!this->write_ctrl_state_(TAS58XX_CTRL_STATE_PLAY, muted))
    return;
  this->publish_active_(true);
#ifdef USE_TAS58XX_DSP_FILTERS
  this->restart_eq_write_();
#endif
}

void TAS58xx::deactivate() {
  if (this->is_failed())
    return;
  ESP_LOGD(TAG, "[0x%02X] Deactivating", this->address_);
  // The DSP, and with it the mixer, stays active in deep sleep
  if (this->write_ctrl_state_(TAS58XX_CTRL_STATE_DEEP_SLEEP, this->is_muted_))
    this->publish_active_(false);
}

// The activate switch shows whether the device is active (play) or in deep sleep. The state is published here, not
// by the switch, so it also follows the tas58xx.activate and tas58xx.deactivate actions, and only after the write
// to the device succeeded.
void TAS58xx::publish_active_(bool active) {
#ifdef USE_SWITCH
  PUBLISH_STATE(this->activate_switch_, active);
#endif
}

bool TAS58xx::write_ctrl_state_(uint8_t state, bool muted) {
#ifdef USE_TAS58XX_DSP_FILTERS
  muted = muted || this->eq_force_mute_;
#endif
  if (!this->return_to_book0_page0_() ||
      !this->write_byte(TAS58XX_DEVICE_CTRL_2, state | (muted ? TAS58XX_DEVICE_CTRL_2_MUTE : 0))) {
    ESP_LOGE(TAG, "Failed to write DEVICE_CTRL_2");
    return false;
  }
  this->ctrl_state_ = state;
  return true;
}

// Returns false if the fault registers could not be read
bool TAS58xx::read_faults_() {
  uint8_t fault_registers[TAS58XX_FAULT_REGISTER_COUNT];
  if (!this->return_to_book0_page0_() ||
      !this->read_bytes(TAS58XX_CHAN_FAULT, fault_registers, sizeof(fault_registers)))
    return false;
  uint32_t faults = 0;
  for (uint8_t reg = 0; reg < TAS58XX_FAULT_REGISTER_COUNT; reg++)
    faults |= uint32_t{fault_registers[reg]} << (reg * 8);
  const ModelInfo &model = *this->model_;
  const uint32_t active = faults & (model.fault_error_mask | model.fault_warning_mask);

  // Clearing makes a lasting condition latch again on every poll, so only log changes
  const uint32_t changed = active ^ this->logged_faults_;
  for (uint8_t index = 0; index < 32; index++) {
    const uint32_t mask = uint32_t{1} << index;
    if (!(changed & mask))
      continue;
    const LogString *name = model.fault_name(index);
    if (!(active & mask)) {
      ESP_LOGI(TAG, "[0x%02X] %s cleared", this->address_, LOG_STR_ARG(name));
    } else if (model.fault_error_mask & mask) {
      ESP_LOGE(TAG, "[0x%02X] %s", this->address_, LOG_STR_ARG(name));
    } else {
      ESP_LOGW(TAG, "[0x%02X] %s", this->address_, LOG_STR_ARG(name));
    }
  }
  if (changed & active & model.fault_output_off_mask) {
    ESP_LOGW(TAG, "[0x%02X] Output stays off: fix the cause, then call tas58xx.activate or power cycle the amplifier",
             this->address_);
  }
  this->logged_faults_ = active;

#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->have_fault_binary_sensor_, (active & model.fault_error_mask) != 0);
  for (uint8_t fault = 0; fault < FAULT_SENSOR_COUNT; fault++) {
    const uint8_t bit = model.fault_sensor_bits[fault];
    if (this->fault_binary_sensors_[fault] != nullptr && bit != NO_BIT)
      this->fault_binary_sensors_[fault]->publish_state(faults & (uint32_t{1} << bit));
  }
#endif

  // Latched fault bits stay set after the condition is gone and only report it; clear those so the bits, and the
  // sensors, follow the current state. The clear register resets all faults at once, so hold off while the output
  // is off.
  if ((faults & model.fault_latched_mask) && !(active & model.fault_output_off_mask) &&
      !this->write_byte(TAS58XX_FAULT_CLEAR, TAS58XX_FAULT_CLEAR_ANALOG)) {
    ESP_LOGW(TAG, "Failed to clear faults");
  }
  return true;
}

void TAS58xx::on_audio_started() {
  // Speaker calls this once I2S clock runs, so DSP is writable
  if (this->is_failed())
    return;
#ifdef USE_TAS58XX_DSP_FILTERS
  this->restart_eq_write_();
#endif
  this->write_dsp_();
}

bool TAS58xx::read_power_state_(uint8_t &power_state) {
  if (!this->return_to_book0_page0_() || !this->read_byte(TAS58XX_POWER_STATE, &power_state))
    return false;
  power_state &= TAS58XX_CTRL_STATE_MASK;
  return true;
}

// DSP keeps its coefficients when clock stops, so each setting is written once after reset
void TAS58xx::write_dsp_() {
  if (!this->mixer_written_ && !this->write_mixer_()) {
#ifdef USE_TAS58XX_DSP_FILTERS
    // EQ waits for the mixer, so the warning stays until the EQ is written
    if (this->eq_force_mute_) {
      this->eq_write_failed_(LOG_STR("Mixer write failed: output muted until the EQ is written, retried each update"));
      return;
    }
#endif
    ESP_LOGW(TAG, "Failed to write mixer");
  }
#ifdef USE_TAS58XX_DSP_FILTERS
  // The EQ follows the mixer, written by loop() one item per call at the fast loop rate
  if (this->mixer_written_ && this->eq_force_mute_) {
    this->high_freq_.start();  // until loop() releases the forced mute
    this->enable_loop();
  }
#endif
}

#ifdef USE_TAS58XX_DSP_FILTERS
void TAS58xx::add_raw_biquad(uint8_t left_bq, uint8_t right_bq, const std::array<uint32_t, 5> &words, bool always_on) {
  this->raw_biquads_.push_back(RawBiquad{words, {left_bq, right_bq}, 0, always_on});
}

void TAS58xx::mark_eq_pending_() {
  this->eq_control_written_ = this->raw_biquads_.empty();
  this->eq_force_mute_ = !this->raw_biquads_.empty();
  for (auto &biquad : this->raw_biquads_)
    biquad.channels_to_write = channels_biquad_applies_to(biquad);
}

void TAS58xx::restart_eq_write_() {
  // Until the forced mute is released, an audio restart or activate means rewriting the whole EQ
  if (!this->eq_force_mute_)
    return;
  this->mark_eq_pending_();
  this->eq_write_running_ = false;
}

bool TAS58xx::eq_pending_() const {
  if (!this->eq_control_written_)
    return true;
  for (const auto &biquad : this->raw_biquads_) {
    if (biquad.channels_to_write != 0)
      return true;
  }
  return false;
}

const uint8_t *TAS58xx::eq_control_bytes_() const {
#ifdef USE_TAS58XX_EQ_MODE
  if (!this->eq_on_ && this->raw_biquads_always_on_ == 0)
    return this->model_->eq_control_bypass;
#endif
  return this->model_->eq_control_on;
}

const std::array<uint32_t, 5> &TAS58xx::raw_biquad_words_(const RawBiquad &biquad) const {
#ifdef USE_TAS58XX_EQ_MODE
  // When no entry has always on, use EQ Bypass instead
  if (!this->eq_on_ && !biquad.always_on && this->raw_biquads_always_on_ != 0)
    return FLAT_BIQUAD;
#endif
  return biquad.words;
}

void TAS58xx::biquad_location_(uint8_t channel, uint8_t bq, uint8_t &page, uint8_t &reg) const {
  // Byte offset from the first data register of BQ1 left's page; 15 left biquads, then 15 right
  const uint16_t offset = (this->model_->biquad_register - TAS58XX_DSP_FIRST_REGISTER) +
                          (channel * TAS58XX_BIQUADS_PER_CHANNEL + bq) * TAS58XX_BIQUAD_BYTES;
  page = this->model_->biquad_page + offset / TAS58XX_DSP_PAGE_BYTES;
  reg = TAS58XX_DSP_FIRST_REGISTER + offset % TAS58XX_DSP_PAGE_BYTES;
}

bool TAS58xx::write_biquads_(uint8_t channel, uint8_t first_bq, const uint8_t *bytes, uint8_t count) {
  uint8_t page, reg;
  this->biquad_location_(channel, first_bq, page, reg);
  if (!this->write_dsp_bytes_(TAS58XX_EQ_BOOK, page, reg, bytes, count * TAS58XX_BIQUAD_BYTES))
    return false;
  // The DSP can report a failed biquad write that I2C acknowledged
  uint8_t global_fault1;
  return this->return_to_book0_page0_() && this->read_byte(TAS58XX_GLOBAL_FAULT1, &global_fault1) &&
         !(global_fault1 & TAS58XX_BQ_WR_ERROR);
}

bool TAS58xx::write_next_eq_item_() {
  const ModelInfo &model = *this->model_;
  if (!this->eq_control_written_) {
    // No biquad is written before the EQ control
    if (!this->write_dsp_bytes_(model.eq_control_book, model.eq_control_page, model.eq_control_register,
                                this->eq_control_bytes_(), model.eq_control_length))
      return false;
    // Start at a first coefficient, also after a write that stopped inside a biquad
    if (!this->return_to_book0_page0_() || !this->write_byte(TAS58XX_BQ_WR_CTRL1, TAS58XX_BQ_WR_FIRST_COEF) ||
        !this->write_byte(TAS58XX_BQ_WR_CTRL1, 0))
      return false;
    this->eq_control_written_ = true;
    return true;
  }
  for (const uint8_t channel : {TAS58XX_CHANNEL_LEFT, TAS58XX_CHANNEL_RIGHT}) {
    const uint8_t pending = 1 << channel;
    uint8_t bytes[TAS58XX_BIQUADS_PER_WRITE * TAS58XX_BIQUAD_BYTES];
    uint8_t *out = bytes;
    uint8_t first_bq = 0;
    uint8_t count = 0;
    for (auto &biquad : this->raw_biquads_) {
      if (!(biquad.channels_to_write & pending))
        continue;
      if (count == 0)
        first_bq = biquad.bq[channel];
      // One write holds biquads that follow each other in DSP memory
      if (count == TAS58XX_BIQUADS_PER_WRITE || biquad.bq[channel] != first_bq + count)
        break;
      for (const uint32_t word : this->raw_biquad_words_(biquad))
        out = put_be32(out, word);
      biquad.channels_to_write &= ~pending;  // A failed write marks every item pending again
      count++;
    }
    if (count != 0)
      return this->write_biquads_(channel, first_bq, bytes, count);
  }
  return true;
}

bool TAS58xx::release_eq_force_mute_() {
  this->eq_force_mute_ = false;
  if (!this->write_ctrl_state_(this->ctrl_state_, this->is_muted_)) {
    this->eq_force_mute_ = true;
    return false;
  }
  ESP_LOGD(TAG, "[0x%02X] EQ written, forced mute released: %s", this->address_,
           this->is_muted_ ? LOG_STR_LITERAL("user mute kept") : LOG_STR_LITERAL("unmuted"));
  return true;
}

void TAS58xx::stop_eq_loop_() {
  this->eq_write_running_ = false;
#ifdef USE_TAS58XX_EQ_MODE
  // The loop restarts at audio start (output starts muted), at an update() retry, or
  // from set_eq_mode(), which starts a new ramp wait
  this->eq_ramp_wait_ = false;
#endif
  this->high_freq_.stop();
  this->disable_loop();
}

#ifdef USE_TAS58XX_EQ_MODE
bool TAS58xx::set_eq_mode(bool on) {
  if (this->is_failed())
    return false;
  if (on == this->eq_on_)
    return true;
  // Every DSP biquad is always on: nothing to write, so no mute
  if (this->raw_biquads_always_on_ == this->raw_biquads_left_ + this->raw_biquads_right_) {
    this->eq_on_ = on;
    return true;
  }
  // The forced mute holds the DSP until loop() writes the change; the mute bit is written even when already set
  const bool forced = this->eq_force_mute_;
  this->eq_force_mute_ = true;
  if (!this->write_ctrl_state_(this->ctrl_state_, this->is_muted_)) {
    this->eq_force_mute_ = forced;
    ESP_LOGW(TAG, "[0x%02X] EQ mode not changed: mute write failed", this->address_);
    return false;
  }
  this->eq_ramp_end_ms_ = millis() + this->mute_ramp_ms_();
  this->eq_ramp_wait_ = true;
  this->eq_on_ = on;
  this->eq_control_written_ = false;  // Every EQ write starts with the EQ control and the first coefficient step
  if (this->raw_biquads_always_on_ != 0) {
    for (auto &biquad : this->raw_biquads_) {
      if (!biquad.always_on)
        biquad.channels_to_write = channels_biquad_applies_to(biquad);
    }
  }
  ESP_LOGD(TAG, "[0x%02X] EQ %s requested", this->address_, on ? LOG_STR_LITERAL("on") : LOG_STR_LITERAL("off"));
  this->high_freq_.start();
  this->enable_loop();
  return true;
}

uint8_t TAS58xx::mute_ramp_ms_() {
  uint8_t fs_mon;
  if (this->read_byte(TAS58XX_FS_MON, &fs_mon)) {
    switch (fs_mon & TAS58XX_FS_MON_CODE_MASK) {
      case 0x9:
        return MUTE_RAMP_48K_MS;
      case 0xB:
      case 0xD:
        return MUTE_RAMP_96K_MS;
      default:
        break;
    }
  }
  return MUTE_RAMP_WORST_MS;
}
#endif

void TAS58xx::eq_write_failed_(const LogString *message) {
  this->eq_failed_ = true;
  this->status_set_warning(
      message != nullptr ? message
                         : LOG_STR("EQ write incomplete: output muted until the EQ is written, retried each update"));
  this->stop_eq_loop_();
}

// Each call writes the EQ control or one block of biquads
void TAS58xx::loop() {
  // No forced mute to release (EQ written), or mixer not written yet: stop loop(); write_dsp_() re-enables loop()
  if (!this->eq_force_mute_ || !this->mixer_written_) {
    this->stop_eq_loop_();
    return;
  }
#ifdef USE_TAS58XX_EQ_MODE
  // EQ writes start once the DSP mute ramp has ended, so nothing changes while the sound fades
  // Signed: the cached loop time can be earlier than the millis() taken in set_eq_mode()
  if (this->eq_ramp_wait_) {
    if (static_cast<int32_t>(App.get_loop_component_start_time() - this->eq_ramp_end_ms_) < 0)
      return;
    this->eq_ramp_wait_ = false;
  }
#endif
  // The DSP must be in Play; read state once per set of EQ write loop calls
  uint8_t power_state;
  if (!this->eq_write_running_) {
    if (!this->read_power_state_(power_state)) {
      this->eq_write_failed_();
      return;
    }
    if (!dsp_writable(power_state)) {
      this->stop_eq_loop_();
      return;
    }
    this->eq_write_running_ = true;
  }
  // A failed write keeps the output muted
  if (this->eq_pending_()) {
    if (!this->write_next_eq_item_()) {
      this->return_to_book0_page0_();  // Result unused: a failed select leaves the book and page unknown
      this->mark_eq_pending_();        // DSP may not have retained earlier EQ writes
      this->eq_write_failed_();
      return;
    }
    if (this->eq_pending_())
      return;  // Next loop call writes the next item

    // Last item written: check the DSP is still in Play
    if (!this->read_power_state_(power_state)) {
      this->mark_eq_pending_();  // DSP may not have retained the EQ writes
      this->eq_write_failed_();
      return;
    }
    // DSP left Play mode during EQ writes, so prepare to write everything again
    if (!dsp_writable(power_state)) {
      ESP_LOGD(TAG, "[0x%02X] DSP left Play: EQ written again when it returns", this->address_);
      this->mark_eq_pending_();
      this->stop_eq_loop_();
      return;
    }
#ifdef USE_TAS58XX_EQ_MODE
    const char *eq_state = this->eq_on_ ? LOG_STR_LITERAL("on ") : LOG_STR_LITERAL("off ");
#else
    const char *eq_state = LOG_STR_LITERAL("");
#endif
    ESP_LOGD(TAG, "[0x%02X] EQ %swritten: %u left, %u right biquads", this->address_, eq_state, this->raw_biquads_left_,
             this->raw_biquads_right_);
  }
  if (!this->release_eq_force_mute_()) {
    this->eq_write_failed_(LOG_STR("EQ written, forced mute release failed: output muted, retried each update"));
    return;
  }
  if (this->eq_failed_) {
    this->eq_failed_ = false;
    this->status_clear_warning();
  }
  this->stop_eq_loop_();
}

#endif

void TAS58xx::update() {
  uint8_t power_state{0};
  const bool read_ok = this->read_faults_() && this->read_power_state_(power_state);
  bool eq_failed = false;
#ifdef USE_TAS58XX_DSP_FILTERS
  eq_failed = this->eq_failed_;  // After a failed EQ write, only the forced mute release clears the warning
#endif
  if (!(eq_failed ? this->status_comm_check(read_ok)
                  : this->status_comm_result(read_ok, LOG_STR("Failed to read status"))))
    return;

  if (power_state != this->power_state_) {
    ESP_LOGD(TAG, "[0x%02X] Power state: %s", this->address_, LOG_STR_ARG(power_state_name(power_state)));
    this->power_state_ = power_state;
  }
  // Fallback for speakers that do not call on_audio_started()
  if (dsp_writable(power_state))
    this->write_dsp_();
}

void TAS58xx::dump_config() {
  const LogString *fault_output;
  if (this->fault_output_pin_ == FAULT_OUTPUT_NONE) {
    fault_output = LOG_STR("None");
  } else if (this->fault_output_pin_ >= this->model_->fault_output_pins) {
    fault_output = LOG_STR("Invalid");
  } else {
    fault_output = this->model_->fault_output_name(this->fault_output_pin_);
  }
  ESP_LOGCONFIG(TAG,
                "Audio Amplifier:\n"
                "  Model: %s",
                LOG_STR_ARG(this->model_->name()));
  LOG_I2C_DEVICE(this);
  LOG_PIN("  Enable Pin: ", this->enable_pin_);
  LOG_UPDATE_INTERVAL(this);
  ESP_LOGCONFIG(TAG,
                "  Analog Gain: %.1f dB\n"
                "  DAC Mode: %s\n"
                "  Modulation: %s\n"
                "  Mixer Mode: %s\n"
                "  Volume Range: %.1f dB to %.1f dB\n"
                "  Fault Output: %s",
                this->analog_gain_db_,
                this->dac_mode_ == DAC_MODE_PBTL ? LOG_STR_LITERAL("PBTL") : LOG_STR_LITERAL("BTL"),
                this->modulation_ == MODULATION_1SPW_MODE ? LOG_STR_LITERAL("1SPW") : LOG_STR_LITERAL("BD"),
                LOG_STR_ARG(mixer_mode_name(this->mixer_mode_)), this->volume_min_db_, this->volume_max_db_,
                LOG_STR_ARG(fault_output));
#ifdef USE_TAS58XX_DSP_FILTERS
  if (!this->raw_biquads_.empty()) {
    ESP_LOGCONFIG(TAG, "  Raw Biquads: %u left, %u right", this->raw_biquads_left_, this->raw_biquads_right_);
#ifdef USE_TAS58XX_EQ_MODE
    if (this->eq_mode_switch_ != nullptr) {
      ESP_LOGCONFIG(TAG, "    Always On: %u", this->raw_biquads_always_on_);
    }
#endif
  }
#endif
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Any Fault", this->have_fault_binary_sensor_);
  for (auto *sensor : this->fault_binary_sensors_) {
    LOG_BINARY_SENSOR("  ", "Fault", sensor);
  }
#endif
#ifdef USE_SWITCH
  LOG_SWITCH("  ", "Activate", this->activate_switch_);
#endif
#ifdef USE_TAS58XX_EQ_MODE
  LOG_SWITCH("  ", "EQ Mode", this->eq_mode_switch_);
#endif
#ifdef USE_SELECT
  LOG_SELECT("  ", "Mixer Mode", this->mixer_mode_select_);
#endif
}

bool TAS58xx::set_mute_(bool muted) {
  if (this->is_failed())
    return false;
#ifdef USE_TAS58XX_DSP_FILTERS
  // The DSP stays muted until the EQ is written; once written the user's mute state is applied
  if (this->eq_force_mute_) {
    // Only log on a change: a media player calls this once per pipeline speaker
    if (!muted && this->is_muted_) {
      ESP_LOGD(TAG, "[0x%02X] Mute forced until all EQ is written", this->address_);
    }
    this->is_muted_ = muted;
    return true;
  }
#endif
  if (!this->write_ctrl_state_(this->ctrl_state_, muted))
    return false;
  this->is_muted_ = muted;
  return true;
}

bool TAS58xx::set_volume(float volume) {
  if (this->is_failed())
    return false;
  float previous = this->volume_;
  this->volume_ = clamp(volume, 0.0f, 1.0f);
  if (!this->write_volume_()) {
    this->volume_ = previous;
    return false;
  }
  return true;
}

bool TAS58xx::write_volume_() {
  // volume 0.0 maps to volume_min_db_, which is only close to silence at -103 dB
  const float volume_db = std::lerp(this->volume_min_db_, this->volume_max_db_, this->volume_);
  const uint8_t dig_vol = static_cast<uint8_t>(
      lroundf(clamp(TAS58XX_DIG_VOL_0DB - volume_db * 2.0f, 0.0f, float{TAS58XX_DIG_VOL_MINUS_103DB})));
  ESP_LOGV(TAG, "Setting volume to 0x%02X", dig_vol);
  return this->return_to_book0_page0_() && this->write_byte(TAS58XX_DIG_VOL, dig_vol);
}

#ifdef USE_SELECT
void TAS58xx::publish_mixer_mode_() {
  if (this->mixer_mode_select_ != nullptr) {
    // Select options start at mono for PBTL
    const uint8_t first_mode = this->dac_mode_ == DAC_MODE_PBTL ? MIXER_MODE_MONO : MIXER_MODE_STEREO;
    this->mixer_mode_select_->publish_state(this->mixer_mode_ - first_mode);
  }
}

void TAS58xx::apply_mixer_mode(MixerMode mixer_mode) {
  if (this->is_failed())
    return;
  // Stereo modes are invalid for PBTL
  if (this->dac_mode_ == DAC_MODE_PBTL && mixer_mode < MIXER_MODE_MONO) {
    ESP_LOGW(TAG, "[0x%02X] Mixer mode %s is not valid for PBTL", this->address_,
             LOG_STR_ARG(mixer_mode_name(mixer_mode)));
    return;
  }
  this->mixer_mode_ = mixer_mode;
  this->mixer_written_ = false;
  this->publish_mixer_mode_();
  uint8_t power_state;
  if (this->read_power_state_(power_state) && dsp_writable(power_state))
    this->write_dsp_();
}
#endif

bool TAS58xx::write_mixer_() {
  uint8_t left_to_left = TAS58XX_MIXER_0DB;
  uint8_t right_to_left = TAS58XX_MIXER_MUTE;
  uint8_t left_to_right = TAS58XX_MIXER_MUTE;
  uint8_t right_to_right = TAS58XX_MIXER_0DB;
  if (this->mixer_mode_ == MIXER_MODE_STEREO_INVERSE) {
    left_to_left = TAS58XX_MIXER_MUTE;
    right_to_left = TAS58XX_MIXER_0DB;
    left_to_right = TAS58XX_MIXER_0DB;
    right_to_right = TAS58XX_MIXER_MUTE;
  } else if (this->mixer_mode_ == MIXER_MODE_MONO) {
    left_to_left = TAS58XX_MIXER_MINUS_6DB;
    right_to_left = TAS58XX_MIXER_MINUS_6DB;
    left_to_right = TAS58XX_MIXER_MINUS_6DB;
    right_to_right = TAS58XX_MIXER_MINUS_6DB;
  } else if (this->mixer_mode_ == MIXER_MODE_LEFT) {
    left_to_right = TAS58XX_MIXER_0DB;
    right_to_right = TAS58XX_MIXER_MUTE;
  } else if (this->mixer_mode_ == MIXER_MODE_RIGHT) {
    left_to_left = TAS58XX_MIXER_MUTE;
    right_to_left = TAS58XX_MIXER_0DB;
  }
  const uint8_t coefficients[4 * TAS58XX_MIXER_COEFFICIENT_SIZE] = {0, left_to_left,  0, 0, 0, right_to_left,  0, 0,
                                                                    0, left_to_right, 0, 0, 0, right_to_right, 0, 0};
  bool ok = this->write_dsp_bytes_(this->model_->mixer_book, this->model_->mixer_page, this->model_->mixer_register,
                                   coefficients, sizeof(coefficients));
  // Always return to book 0 page 0, even after a failed write
  ok = this->return_to_book0_page0_() && ok;
  this->mixer_written_ = ok;
  if (ok) {
    ESP_LOGD(TAG, "[0x%02X] Mixer mode written: %s", this->address_, LOG_STR_ARG(mixer_mode_name(this->mixer_mode_)));
  }
  return ok;
}

}  // namespace esphome::tas58xx
