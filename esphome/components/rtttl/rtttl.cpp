#include "rtttl.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::rtttl {

ESPHOME_LOG_TAG(TAG, "rtttl");

static constexpr uint8_t SONG_NAME_LENGTH_LIMIT = 64;
static constexpr uint8_t SEMITONES_IN_OCTAVE = 12;

static constexpr uint8_t MIN_OCTAVE = 4;
static constexpr uint8_t MAX_OCTAVE = 7;

static constexpr uint8_t DEFAULT_BPM = 63;  // Default beats per minute

// These values can also be found as constants in the Tone library (Tone.h)
static constexpr uint16_t NOTES[] PROGMEM = {
    0,    262,  277,  294,  311,  330,  349,  370,  392,  415,  440,  466,  494,  523,  554,  587,  622,
    659,  698,  740,  784,  831,  880,  932,  988,  1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661,
    1760, 1865, 1976, 2093, 2217, 2349, 2489, 2637, 2794, 2960, 3136, 3322, 3520, 3729, 3951};
static constexpr uint8_t NOTES_COUNT = static_cast<uint8_t>(sizeof(NOTES) / sizeof(NOTES[0]));

static constexpr uint8_t REPEATING_NOTE_GAP_MS = 10;

// Each note fades in and out over 2^5 samples (2 ms at 16 kHz)
static constexpr uint8_t NOTE_FADE_BITS = 5;

// The first quarter of a sine wave at full scale: round(32767 * sin(i * pi / 128))
static constexpr uint8_t QUARTER_SINE_BITS = 6;
static constexpr uint16_t QUARTER_SINE[(1 << QUARTER_SINE_BITS) + 1] PROGMEM = {
    0,     804,   1608,  2410,  3212,  4011,  4808,  5602,  6393,  7179,  7962,  8739,  9512,
    10278, 11039, 11793, 12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868,
    19519, 20159, 20787, 21403, 22005, 22594, 23170, 23731, 24279, 24811, 25329, 25832, 26319,
    26790, 27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956, 30273, 30571, 30852, 31113,
    31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757, 32767};

#ifdef USE_SPEAKER
static constexpr uint16_t SAMPLE_BUFFER_SIZE = 2048;
static constexpr uint16_t SAMPLE_RATE = 16000;
#endif  // USE_SPEAKER

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
// RTTTL state strings indexed by State enum (0-4): STOPPED, INIT, STARTING, RUNNING, STOPPING, plus UNKNOWN fallback
PROGMEM_STRING_TABLE(RtttlStateStrings, "State::STOPPED", "State::INIT", "State::STARTING", "State::RUNNING",
                     "State::STOPPING", "UNKNOWN");

#endif  // ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE

static uint8_t note_index_from_char(char note) {
  switch (note) {
    case 'c':
      return 1;
    // 'c#': 2
    case 'd':
      return 3;
    // 'd#': 4
    case 'e':
      return 5;
    case 'f':
      return 6;
    // 'f#': 7
    case 'g':
      return 8;
    // 'g#': 9
    case 'a':
      return 10;
    // 'a#': 11
    // Support both 'b' (English notation for B natural) and 'h' (German notation for B natural)
    case 'b':
    case 'h':
      return 12;
    case 'p':
    default:
      return 0;
  }
}

void Rtttl::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Rtttl:\n"
                "  Gain: %f",
                this->gain_);
}

void Rtttl::loop() {
  if (this->state_ == State::STOPPED) {
    this->disable_loop();
    return;
  }

#ifdef USE_OUTPUT
  if (this->output_ != nullptr && millis() - this->last_note_start_time_ < this->note_duration_) {
    return;
  }
#endif  // USE_OUTPUT

#ifdef USE_SPEAKER
  if (this->speaker_ != nullptr) {
    if (this->state_ == State::STOPPING) {
      if (this->speaker_->is_stopped()) {
        this->set_state_(State::STOPPED);
      } else {
        return;
      }
    } else if (this->state_ == State::INIT) {
      const audio::AudioStreamInfo audio_stream_info(16, 1, SAMPLE_RATE);
      if (this->speaker_->is_played_out()) {
        // A running speaker cannot change its format, so stop it first when the format differs
        if (this->speaker_->get_audio_stream_info() == audio_stream_info) {
          this->speaker_->set_volume(this->gain_);
          this->set_state_(State::RUNNING);
        } else {
          this->speaker_->finish();
        }
      } else if (this->speaker_->is_stopped()) {
        this->speaker_->set_audio_stream_info(audio_stream_info);
        this->speaker_->set_volume(this->gain_);
        this->speaker_->start();
        this->set_state_(State::STARTING);
      }
    } else if (this->state_ == State::STARTING) {
      if (this->speaker_->is_running()) {
        this->set_state_(State::RUNNING);
      }
    } else if (this->state_ == State::RUNNING && this->speaker_->is_stopped()) {
      // Something else stopped the speaker; start it again and go on with the current note
      this->set_state_(State::INIT);
    }
    if (this->state_ != State::RUNNING || !this->speaker_->is_running()) {
      return;
    }
    if (this->samples_sent_ != this->samples_count_) {
      int16_t sample[SAMPLE_BUFFER_SIZE];
      uint16_t sample_index = 0;

      while (sample_index < SAMPLE_BUFFER_SIZE && this->samples_sent_ < this->samples_count_) {
        // Try and send out the remainder of the existing note, one per `loop()`
        if (this->phase_step_ != 0 && this->samples_sent_ >= this->samples_gap_) {  // Play note
          // The multiplication wraps at exactly one full cycle of the phase
          sample[sample_index] =
              fade_sample(sine_sample(this->samples_sent_ * this->phase_step_),
                          this->samples_sent_ - this->samples_gap_, this->samples_count_ - 1 - this->samples_sent_);
        } else {
          sample[sample_index] = 0;
        }
        this->samples_sent_++;
        sample_index++;
      }
      if (sample_index > 0) {
        size_t bytes = sample_index * sizeof(int16_t);
        size_t sent_bytes = this->speaker_->play((uint8_t *) (&sample), bytes);
        size_t samples_sent = sent_bytes / sizeof(int16_t);
        if (samples_sent != sample_index) {
          this->samples_sent_ -= (sample_index - samples_sent);
        }
        return;
      }
    }
  }
#endif  // USE_SPEAKER

  // Align to note: most rtttl's out there does not add any space after the ',' separator but just in case
  while (this->position_ < this->song_len_) {
    char c = this->song_at_(this->position_);
    if (c != ',' && c != ' ')
      break;
    this->position_++;
  }

  if (this->position_ >= this->song_len_) {
    this->finish_();
    return;
  }

  // First, get note duration, if available
  uint8_t note_denominator = this->get_integer_();

  if (note_denominator) {
    this->note_duration_ = this->wholenote_duration_ / note_denominator;
  } else {
    // We will need to check if we are a dotted note after
    this->note_duration_ = this->wholenote_duration_ / this->default_note_denominator_;
  }

  uint8_t note_index_in_octave = note_index_from_char(this->song_at_(this->position_));

  this->position_++;

  // Now, get optional '#' sharp
  if (this->song_at_(this->position_) == '#') {
    note_index_in_octave++;
    this->position_++;
  }

  // Now, get scale
  uint8_t scale = this->get_integer_();
  if (scale == 0) {
    scale = this->default_octave_;
  }

  if (scale < MIN_OCTAVE || scale > MAX_OCTAVE) {
    ESP_LOGE(TAG, "Octave must be between %d and %d (it is %d)", MIN_OCTAVE, MAX_OCTAVE, scale);
    this->finish_();
    return;
  }

  // Now, get optional '.' dotted note
  if (this->song_at_(this->position_) == '.') {
    this->note_duration_ += this->note_duration_ / 2;  // Duration +50%
    this->position_++;
  }

  bool need_note_gap = false;

  // Now play the note
  if (note_index_in_octave == 0) {
    this->output_freq_ = 0;
    ESP_LOGVV(TAG, "Waiting: %dms", this->note_duration_);
  } else {
    uint8_t note_index = (scale - MIN_OCTAVE) * SEMITONES_IN_OCTAVE + note_index_in_octave;
    if (note_index >= NOTES_COUNT) {
      ESP_LOGE(TAG, "Note out of range (note: %d, scale: %d, index: %d, max: %d)", note_index_in_octave, scale,
               note_index, NOTES_COUNT);
      this->finish_();
      return;
    }
    uint16_t freq = progmem_read_uint16(&NOTES[note_index]);
    need_note_gap = freq == this->output_freq_;

    // Add small silence gap between same note
    this->output_freq_ = freq;

    ESP_LOGVV(TAG, "Playing note: %d for %dms", note_index_in_octave, this->note_duration_);
  }

#ifdef USE_OUTPUT
  if (this->output_ != nullptr) {
    if (this->output_freq_ == 0) {
      this->output_->set_level(0.0);
    } else {
      if (need_note_gap && this->note_duration_ > REPEATING_NOTE_GAP_MS) {
        this->output_->set_level(0.0);
        delay(REPEATING_NOTE_GAP_MS);
        this->note_duration_ -= REPEATING_NOTE_GAP_MS;
      }
      this->output_->update_frequency(this->output_freq_);
      this->output_->set_level(this->gain_);
    }
  }
#endif  // USE_OUTPUT

#ifdef USE_SPEAKER
  if (this->speaker_ != nullptr) {
    this->samples_sent_ = 0;
    this->samples_gap_ = 0;
    this->phase_step_ = 0;
    this->samples_count_ = (SAMPLE_RATE * this->note_duration_) / 1000;
    if (need_note_gap) {
      this->samples_gap_ = (SAMPLE_RATE * REPEATING_NOTE_GAP_MS) / 1000;
    }
    if (this->output_freq_ != 0) {
      // Make sure there is enough samples to add a full last sinus.
      uint32_t samples_wish = this->samples_count_;
      const uint32_t samples_per_wave = (SAMPLE_RATE << 10) / this->output_freq_;

      uint16_t division = ((this->samples_count_ << 10) / samples_per_wave) + 1;

      this->samples_count_ = (division * samples_per_wave) >> 10;
      this->phase_step_ = (static_cast<uint64_t>(this->output_freq_) << 32) / SAMPLE_RATE;
      ESP_LOGVV(TAG, "Calc play time: wish: %" PRIu32 " gets: %" PRIu32 " (div: %d spw: %" PRIu32 ")", samples_wish,
                this->samples_count_, division, samples_per_wave);
    }
    // Convert from frequency in Hz to high and low samples in fixed point
  }
#endif  // USE_SPEAKER

  this->last_note_start_time_ = millis();
}

int16_t Rtttl::sine_sample(uint32_t phase) {
  static constexpr uint8_t QUARTER_BITS = 30;
  static constexpr uint32_t QUARTER_MASK = (1UL << QUARTER_BITS) - 1;
  // The second and fourth quarters of the wave read the table backwards
  const uint32_t position = ((phase >> QUARTER_BITS) & 1) != 0 ? ~phase & QUARTER_MASK : phase & QUARTER_MASK;
  const uint8_t index = position >> (QUARTER_BITS - QUARTER_SINE_BITS);
  const int32_t fraction = (position >> (QUARTER_BITS - QUARTER_SINE_BITS - 16)) & 0xFFFF;
  const int32_t low = progmem_read_uint16(&QUARTER_SINE[index]);
  const int32_t high = progmem_read_uint16(&QUARTER_SINE[index + 1]);
  const int32_t value = low + (((high - low) * fraction) >> 16);
  return static_cast<int16_t>((phase >> 31) != 0 ? -value : value);
}

int16_t Rtttl::fade_sample(int16_t value, uint32_t from_start, uint32_t to_end) {
  const uint32_t edge = std::min(from_start, to_end);
  if (edge >= (1U << NOTE_FADE_BITS))
    return value;
  return static_cast<int16_t>((value * static_cast<int32_t>(edge)) >> NOTE_FADE_BITS);
}

void Rtttl::play(std::string rtttl) {
  if (this->is_busy_()) {
    return;
  }
  this->owned_song_ = std::move(rtttl);
  this->set_song_(this->owned_song_.data(), this->owned_song_.size());
  this->start_();
}

void Rtttl::play(StaticSong song) {
  if (this->is_busy_()) {
    return;
  }
  // Release a previously owned song; the static one needs no storage.
  std::string().swap(this->owned_song_);
  const char *data = reinterpret_cast<const char *>(song.rtttl);
  this->set_song_(data, ESPHOME_strlen_P(data));
  this->start_();
}

void Rtttl::set_song_(const char *song, size_t len) {
  this->song_ = song;
  // Anything past what the 16 bit length holds is dropped; the validator keeps configured songs shorter.
  this->song_len_ = static_cast<uint16_t>(std::min<size_t>(len, std::numeric_limits<uint16_t>::max()));
}

bool Rtttl::is_busy_() const {
  if (this->state_ == State::STOPPED || this->state_ == State::STOPPING) {
    return false;
  }
  char name[SONG_NAME_LENGTH_LIMIT + 1];
  this->song_name_(name, sizeof(name), this->song_find_(':', 0, this->song_len_));
  ESP_LOGW(TAG, "Already playing: %s", name);
  return true;
}

size_t Rtttl::song_find_(char c, size_t from, size_t end) const {
  for (size_t pos = from; pos < end; pos++) {
    if (this->song_at_(pos) == c)
      return pos;
  }
  return end;
}

size_t Rtttl::song_find_control_(char key, size_t from, size_t end) const {
  size_t pos = from;
  while ((pos = this->song_find_(key, pos, end)) < end) {
    if (this->song_at_(pos + 1) == '=')
      return pos;
    pos++;
  }
  return end;
}

void Rtttl::song_name_(char *buf, size_t size, size_t name_len) const {
  size_t len = std::min(name_len, size - 1);
  for (size_t pos = 0; pos < len; pos++) {
    buf[pos] = this->song_at_(pos);
  }
  buf[len] = '\0';
}

void Rtttl::start_() {
  this->default_note_denominator_ = DEFAULT_NOTE_DENOMINATOR;
  this->default_octave_ = DEFAULT_OCTAVE;
  this->note_duration_ = 0;

  uint16_t bpm = DEFAULT_BPM;
  uint16_t num;  // Used for: default note-denominator, default octave, BPM

  // Get name
  this->position_ = this->song_find_(':', 0, this->song_len_);

  if (this->position_ == this->song_len_) {
    ESP_LOGE(TAG, "Unable to determine name; missing ':'");
    return;
  }
  if (this->position_ >= SONG_NAME_LENGTH_LIMIT) {
    ESP_LOGE(TAG, "Name is too long: length=%u, limit=%u", static_cast<unsigned>(this->position_),
             static_cast<unsigned>(SONG_NAME_LENGTH_LIMIT));
    return;
  }
  char name[SONG_NAME_LENGTH_LIMIT + 1];
  this->song_name_(name, sizeof(name), this->position_);
  ESP_LOGD(TAG, "Playing song %s", name);

  size_t name_end_position = this->position_;
  size_t control_end = this->song_find_(':', name_end_position + 1, this->song_len_);
  if (control_end == this->song_len_) {
    ESP_LOGE(TAG, "Missing second ':'");
    return;
  }

  // Get default duration
  size_t pos = this->song_find_control_('d', name_end_position, control_end);
  if (pos == control_end) {
    ESP_LOGW(TAG, "Missing 'd='; use default duration %d", this->default_note_denominator_);
  } else {
    this->position_ = pos + 2;
    num = this->get_integer_();
    if (num == 1 || num == 2 || num == 4 || num == 8 || num == 16 || num == 32) {
      this->default_note_denominator_ = num;
    } else {
      ESP_LOGE(TAG, "Invalid default duration: %d", num);
      return;
    }
  }

  // Get default octave
  pos = this->song_find_control_('o', name_end_position, control_end);
  if (pos == control_end) {
    ESP_LOGW(TAG, "Missing 'o='; use default octave %d", this->default_octave_);
  } else {
    this->position_ = pos + 2;
    num = this->get_integer_();
    if (num >= MIN_OCTAVE && num <= MAX_OCTAVE) {
      this->default_octave_ = num;
    } else {
      ESP_LOGE(TAG, "Invalid default octave: %d", num);
      return;
    }
  }

  // Get BPM
  pos = this->song_find_control_('b', name_end_position, control_end);
  if (pos == control_end) {
    ESP_LOGW(TAG, "Missing 'b='; use default BPM %d", bpm);
  } else {
    this->position_ = pos + 2;
    num = this->get_integer_();
    if (num >= 4) {  // Below 4 is not realistic and would cause a integer overflow
      bpm = num;
    } else {
      ESP_LOGE(TAG, "Invalid BPM: %d", num);
      return;
    }
  }

  this->position_ = control_end + 1;

  // BPM usually expresses the number of quarter notes per minute
  this->wholenote_duration_ = 60 * 1000L * 4 / bpm;  // This is the time for whole note (in milliseconds)

  this->output_freq_ = 0;
  this->last_note_start_time_ = millis();
  this->note_duration_ = 1;

#ifdef USE_OUTPUT
  if (this->output_ != nullptr) {
    this->set_state_(State::RUNNING);
  }
#endif  // USE_OUTPUT

#ifdef USE_SPEAKER
  if (this->speaker_ != nullptr) {
    this->set_state_(State::INIT);
    this->samples_sent_ = 0;
    this->samples_count_ = 0;
  }
#endif  // USE_SPEAKER
}

void Rtttl::stop() {
  // Before the state change: a song started from on_finished_playback must keep its position.
  this->position_ = this->song_len_;
  this->note_duration_ = 0;

#ifdef USE_OUTPUT
  if (this->output_ != nullptr) {
    this->output_->set_level(0.0);
    this->set_state_(State::STOPPED);
  }
#endif  // USE_OUTPUT

#ifdef USE_SPEAKER
  if (this->speaker_ != nullptr) {
    if (this->speaker_->is_running()) {
      this->speaker_->stop();
    }
    this->set_state_(State::STOPPING);
  }
#endif  // USE_SPEAKER
}

void Rtttl::finish_() {
  ESP_LOGV(TAG, "Rtttl::finish_()");
  // Ensure no more notes are played in case finish_() is called for an error. Before the state change, so a song
  // started from on_finished_playback keeps its position.
  this->position_ = this->song_len_;
  this->note_duration_ = 0;

#ifdef USE_OUTPUT
  if (this->output_ != nullptr) {
    this->output_->set_level(0.0);
    this->set_state_(State::STOPPED);
  }
#endif  // USE_OUTPUT

#ifdef USE_SPEAKER
  if (this->speaker_ != nullptr) {
    int16_t sample[2] = {0, 0};
    this->speaker_->play((uint8_t *) (&sample), sizeof(sample));
    this->speaker_->finish();
    this->set_state_(State::STOPPING);
  }
#endif  // USE_SPEAKER
}

void Rtttl::set_state_(State state) {
  State old_state = this->state_;
  this->state_ = state;
  ESP_LOGV(TAG, "State changed from %s to %s", LOG_STR_ARG(RtttlStateStrings::get_log_str(old_state)),
           LOG_STR_ARG(RtttlStateStrings::get_log_str(state)));

  // Clear loop_done when transitioning from `State::STOPPED` to any other state
  if (state == State::STOPPED) {
    this->disable_loop();
    ESP_LOGD(TAG, "Playback finished");
#ifdef USE_RTTTL_FINISHED_PLAYBACK_CALLBACK
    this->on_finished_playback_callback_.call();
#endif
  } else if (old_state == State::STOPPED) {
    this->enable_loop();
  }
}

}  // namespace esphome::rtttl
