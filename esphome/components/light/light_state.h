#pragma once

#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/optional.h"
#include "esphome/core/preferences.h"
#include "esphome/core/string_ref.h"
#include "light_call.h"
#include "light_caller_id.h"
#include "esp_color_correction.h"
#include "light_color_values.h"
#include "light_effect.h"
#include "light_traits.h"
#include "light_transformer.h"

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/progmem.h"
#include <concepts>
#include <strings.h>
#include <vector>

namespace esphome::light {

class LightOutput;
class LightState;

/// How a cold/warm white light spreads its brightness over the two channels. The constant light below holds for
/// a settled color temperature: a color temperature transition interpolates the stored channels, which dims the
/// light midway in every mode. The relative brightnesses of current_values_as_cwww() weigh unequal channels in every
/// mode.
enum class ConstantBrightness : uint8_t {
  /// Each channel follows its own color temperature share; full brightness drives both fully at mid-range.
  /// With relative brightnesses, the light follows the share: the stronger-needed channel is at the brightness.
  CONSTANT_BRIGHTNESS_DISABLED = 0,
  /// The cold+warm light stays the same across color temperatures, at most what the weaker channel gives alone.
  CONSTANT_BRIGHTNESS_ENABLED,
#ifdef USE_LIGHT_COLOR_TEMPERATURE_PRIORITY
  /// Constant light up to half brightness with equal channels (less with unequal ones), then both channels up to
  /// full where the color temperature allows.
  /// Codegen compiles it in only when a light uses it.
  CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY,
#endif
};

/// Why the light publishes, for a remote values listener that mirrors the light somewhere else.
enum class LightPublishReason : uint8_t {
  /// A call (even one that changes nothing) or a state mirrored from elsewhere. A brightness move that ends at 0%
  /// turns the light off with a call, so it ends with this reason, not TRANSITION_END.
  LIGHT_PUBLISH_REASON_CALL,
  /// An intermediate state of a transition that publishes on an interval
  LIGHT_PUBLISH_REASON_TRANSITION_STEP,
  /// The end of a transition that published on an interval
  LIGHT_PUBLISH_REASON_TRANSITION_END,
  /// The end of a flash, which brings back the values from before it
  LIGHT_PUBLISH_REASON_FLASH_END,
};

/** Listener interface for light remote value changes.
 *
 * Components can implement this interface to receive notifications
 * when the light's remote values change (state, brightness, color, etc.)
 * without the overhead of std::function callbacks.
 */
class LightRemoteValuesListener {
 public:
  virtual void on_light_remote_values_update() = 0;
};

/** Listener interface for light target state reached.
 *
 * Components can implement this interface to receive notifications
 * when the light finishes a transition and reaches its target state
 * without the overhead of std::function callbacks.
 */
class LightTargetStateReachedListener {
 public:
  virtual void on_light_target_state_reached() = 0;
};

struct LightStateRTCState {
  // User-provided so GCC stores the defaults instead of copying a constant, which is RAM on ESP8266
  LightStateRTCState() {}  // NOLINT(modernize-use-equals-default)
  // Group 4-byte aligned members first
  float brightness{1.0f};
  float color_brightness{1.0f};
  float red{1.0f};
  float green{1.0f};
  float blue{1.0f};
  float white{1.0f};
  float color_temp{1.0f};
  float cold_white{1.0f};
  float warm_white{1.0f};
  uint32_t effect{0};
  // Group smaller members at the end
  ColorMode color_mode{ColorMode::UNKNOWN};
  bool state{false};
  // Zeroed so a saved copy has no unset padding bytes
  uint8_t reserved_[2]{};
};
static_assert(sizeof(LightStateRTCState) == 44, "the saved layout must not change");

/** This class represents the communication layer between the front-end MQTT layer and the
 * hardware output layer.
 */
class LightState : public EntityBase, public Component {
 public:
  LightState(LightOutput *output);

  LightTraits get_traits();

  /// Make a light state call
  LightCall turn_on();
  LightCall turn_off();
  LightCall toggle();

  /// The values reported to the frontend: current_values while a light publishes intermediate
  /// states on an interval, otherwise remote_values. Each interval sample is a publish_state(),
  /// so on_state automations run on every sample as well.
  const LightColorValues &get_reported_values() const {
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
    if (this->transition_publish_enabled_) {
      return this->current_values;
    }
#endif
    return this->remote_values;
  }

  /// True from the call that starts a transition or flash until it reaches its target.
  bool is_transitioning() const { return this->is_transformer_running_(); }

  /// True once a call is performed after clear_called(), so an output can tell whether a call came
  /// after something it noted. Every call that changes the light reaches update_state() within a loop pass.
  bool called_since_clear() const { return this->called_; }
  void clear_called() { this->called_ = false; }
#ifdef USE_LIGHT_PUBLISH_REASON
  /// Why the light publishes; valid in a remote values listener. A call made from a listener publishes with
  /// its own reason, and the outer publish's reason is back for the listeners after it.
  LightPublishReason get_publish_reason() const { return this->publish_reason_; }
#endif
  LightCall make_call();
#ifdef USE_LIGHT_CALLER_ID
  /// Return the caller ID associated with the current call or active transition.
  LightCallerId get_caller_id() const {
    if (this->call_caller_id_ != NO_ACTIVE_CALL)
      return this->call_caller_id_;
    return this->is_transitioning() ? this->transformer_caller_id_ : LightCallerId::LIGHT_CALLER_ID_NONE;
  }
#endif

  /// Take over the state of a light mirrored from elsewhere: current and target values at once,
  /// published but not written or saved; a running effect stops. False while a write is pending or
  /// a transition or flash runs.
  bool set_external_state(const LightColorValues &values);

  /// The color temperature `values` show. A light on cold/warm white channels without native color temperature can have
  /// its channels set directly, and then they carry the color temperature, not values.get_color_temperature(): it is
  /// derived from their (gamma-corrected) mix, the inverse of the color temperature to channels formula. Falls back to
  /// the stored color temperature when both channels are dark, or without a valid range.
  float get_shown_color_temperature(const LightColorValues &values, float min_mireds, float max_mireds) const;

#ifdef USE_LIGHT_MOVE
  /// The values shown now; differs from current_values during an addressable light's own transition.
  LightColorValues get_shown_values();
  /// The values the light is left at once the running transformer ends: a flash's are those it restores.
  LightColorValues get_end_values() const;
  /// Perform `call` (a transition) as a linear move from `start`, usually get_shown_values(). `kind` is the
  /// attribute it moves; stop_move() freezes only that one.
  void perform_move(LightCall &call, const LightColorValues &start, LightMoveKind kind);
#ifdef USE_LIGHT_MOVE_COLOR_TEMPERATURE
  /// The level the cold/warm white channels are set to, which a move of color temperature keeps: the stronger one. It
  /// is read from remote_values, the settled target, so the dip of a normal transition between two color temperatures,
  /// (0.5, 0.5) halfway, is not taken for a scale. Channels set directly, below full, have their level there; the
  /// channels of a color temperature are at full.
  float get_channel_scale() const {
    return std::max(this->remote_values.get_cold_white(), this->remote_values.get_warm_white());
  }
#endif
  /// Freeze a running move's attribute where it is; does nothing when no move runs.
  void stop_move();
  /// Whether a move of this kind is running.
  bool is_moving(LightMoveKind kind) const { return this->move_ == kind; }
#endif

  // ========== INTERNAL METHODS ===};

  // (In most use cases you won't need these)
  /// Load state from preferences
  void setup() override;
  void dump_config() override;
  void loop() override;
  /// Shortly after HARDWARE.
  float get_setup_priority() const override { return setup_priority::HARDWARE - 1.0f; }

  /** The current values of the light as outputted to the light.
   *
   * These values represent the "real" state of the light - During transitions this
   * property will be changed continuously (in contrast to .remote_values, where they
   * are constant during transitions).
   *
   * This value does not have gamma correction applied.
   *
   * This property is read-only for users. Any changes to it will be ignored.
   */
  LightColorValues current_values;

  /** The remote color values reported to the frontend.
   *
   * These are different from the "current" values: For example transitions will
   * continuously change the "current" values. But the remote values will immediately
   * switch to the target value for a transition, reducing the number of packets sent.
   *
   * This value does not have gamma correction applied.
   *
   * This property is read-only for users. Any changes to it will be ignored.
   */
  LightColorValues remote_values;

  /// Publish the currently active state to the frontend.
  void publish_state();

  /// Get the light output associated with this object.
  LightOutput *get_output() const;

  /// Return the name of the current effect, or if no effect is active "None".
  StringRef get_effect_name();

  /** Add a listener for remote values changes.
   * Listener is notified when the light's remote values change (state, brightness, color, etc.)
   * Lazily allocates the callback list it shares with add_remote_values_callback() on first registration.
   */
  void add_remote_values_listener(LightRemoteValuesListener *listener);
  /// For a listener of a derived type with a public override: a final one is called directly, without the vtable.
  template<typename T>
    requires(std::derived_from<T, LightRemoteValuesListener> && !std::same_as<T, LightRemoteValuesListener> &&
             requires(T *l) { l->on_light_remote_values_update(); })
  void add_remote_values_listener(T *listener) {
    this->remote_values_callback_.add([listener]() { listener->on_light_remote_values_update(); });
  }

  /** Add a listener for target state reached.
   * Listener is notified when the light finishes a transition and reaches its target state.
   * Lazily allocates the callback list it shares with add_target_state_reached_callback() on first registration.
   */
  void add_target_state_reached_listener(LightTargetStateReachedListener *listener);
  /// For a listener of a derived type with a public override: a final one is called directly, without the vtable.
  template<typename T>
    requires(std::derived_from<T, LightTargetStateReachedListener> &&
             !std::same_as<T, LightTargetStateReachedListener> &&
             requires(T *l) { l->on_light_target_state_reached(); })
  void add_target_state_reached_listener(T *listener) {
    this->target_state_reached_callback_.add([listener]() { listener->on_light_target_state_reached(); });
  }

  /// Called on every publish_state(), in one list with the remote values listeners.
  template<typename F> void add_remote_values_callback(F &&callback) {
    this->remote_values_callback_.add(std::forward<F>(callback));
  }
  /// Called each time the light reaches its target, in one list with the target state reached listeners.
  template<typename F> void add_target_state_reached_callback(F &&callback) {
    this->target_state_reached_callback_.add(std::forward<F>(callback));
  }

  /// Set the default transition length, i.e. the transition length when no transition is provided.
  /// Does nothing in builds with only on/off lights, which have no transitions.
#ifdef USE_LIGHT_BRIGHTNESS
  void set_default_transition_length(uint32_t default_transition_length) {
    this->default_transition_length_ = default_transition_length;
  }
  uint32_t get_default_transition_length() const { return this->default_transition_length_; }
#else
  void set_default_transition_length(uint32_t default_transition_length) {}
  uint32_t get_default_transition_length() const { return 0; }
#endif

#ifdef USE_LIGHT_FLASH_TRANSITION_LENGTH
  /// Set the flash transition length; only compiled in when a light configures one
  void set_flash_transition_length(uint32_t flash_transition_length) {
    this->flash_transition_length_ = flash_transition_length;
  }
  uint32_t get_flash_transition_length() const { return this->flash_transition_length_; }
#else
  // Remove before 2027.4.0
  ESPDEPRECATED("set_flash_transition_length() does nothing unless flash_transition_length is set in YAML. Removed in "
                "2027.4.0",
                "2026.10.0")
  void set_flash_transition_length(uint32_t flash_transition_length) {}
  uint32_t get_flash_transition_length() const { return 0; }
#endif

  // Remove before 2027.4.0
  ESPDEPRECATED("set_gamma_correct() does nothing; gamma is fixed at build time by gamma_correct in YAML. Removed in "
                "2027.4.0",
                "2026.10.0")
  void set_gamma_correct(float gamma_correct) {}
  /// The gamma correction factor, read from the entry after the gamma lookup table; 0 without one
  float get_gamma_correct() const;

#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  void set_transition_state_publish_interval(uint32_t transition_state_publish_interval) {
    this->transition_state_publish_interval_ = transition_state_publish_interval;
  }
  uint32_t get_transition_state_publish_interval() const { return this->transition_state_publish_interval_; }
#endif

#ifdef USE_LIGHT_GAMMA_LUT
  /// Set the pre-computed PROGMEM gamma curve
  void set_gamma_table(const GammaTable *table) { this->gamma_table_ = table; }

  /// Get the forward gamma lookup table, 256 PROGMEM entries
  const uint16_t *get_gamma_table() const { return this->gamma_table_ != nullptr ? this->gamma_table_->lut : nullptr; }

  /// Apply gamma correction using the pre-computed forward LUT
  float gamma_correct_lut(float value) const;
  /// Reverse gamma correction by binary-searching the forward LUT
  float gamma_uncorrect_lut(float value) const;
#else
  /// No gamma LUT — passthrough
  float gamma_correct_lut(float value) const { return value; }
  float gamma_uncorrect_lut(float value) const { return value; }
#endif  // USE_LIGHT_GAMMA_LUT

  /// The cold and warm white levels for a color temperature: the stronger one at `scale`, gamma-uncorrected like every
  /// other channel value. Inline, so a build without light.move pays for no call.
  void color_temperature_to_cwww(float color_temperature, float min_mireds, float max_mireds, float *cold_white,
                                 float *warm_white, float scale = 1.0f) const {
    const float ww_fraction =
        (clamp(color_temperature, min_mireds, max_mireds) - min_mireds) / (max_mireds - min_mireds);
    const float cw_fraction = 1.0f - ww_fraction;
    const float max_cw_ww = std::max(ww_fraction, cw_fraction);
    *cold_white = this->gamma_uncorrect_lut(cw_fraction / max_cw_ww) * scale;
    *warm_white = this->gamma_uncorrect_lut(ww_fraction / max_cw_ww) * scale;
  }

  /// Set the callback that resolves the boot-time state, called once during setup then
  /// cleared. `restored` is true only when a persisted state actually loaded, in which
  /// case the state argument already holds the loaded values; otherwise it is freshly
  /// default-constructed. Values live in flash as code.
  void set_state_callback(void (*callback)(LightStateRTCState &, bool restored)) { this->state_callback_ = callback; }

  /// Set whether this light persists its state to preferences at all.
  void set_save_enabled(bool save_enabled) { this->save_enabled_ = save_enabled; }

#ifdef USE_LIGHT_RESUME_EFFECT
  /// Set whether a plain turn-on restores the effect that was active when the light was turned off.
  void set_resume_effect(bool resume_effect) { this->resume_effect_ = resume_effect; }
#endif  // USE_LIGHT_RESUME_EFFECT

#ifdef USE_LIGHT_WRITE_ON_SETUP
  /// Set whether setup() writes the initial state to the output, instead of the first loop().
  void set_write_on_setup(bool write_on_setup) { this->write_on_setup_ = write_on_setup; }
#endif  // USE_LIGHT_WRITE_ON_SETUP

  /// Return whether the light has any effects that meet the trait requirements.
  bool supports_effects() const { return !this->effects_.empty(); }

  /// Get all effects for this light state.
  const ConstVector<LightEffect *> &get_effects() const { return this->effects_; }

#ifdef USE_LIGHT_EFFECTS
  /// Codegen only: point at the generated table of this light's effects, which must outlive it.
  /// Codegen caps the count at 65535, so an effect index always fits the uint16_t active index.
  void add_effects(LightEffect *const *effects, size_t count) {
    this->effects_ = ConstVector<LightEffect *>(effects, count);
  }
#endif

  /// Get the total number of effects available for this light.
  size_t get_effect_count() const { return this->effects_.size(); }

  /// Get the currently active effect index (0 = no effect, 1+ = effect index).
  uint32_t get_current_effect_index() const { return this->active_effect_index_; }

  /// Get effect index by name. Returns 0 if effect not found.
  uint32_t get_effect_index(const std::string &effect_name) const {
    return this->get_effect_index(effect_name.data(), effect_name.size());
  }

  /// Get effect index by name (const char* overload, avoids std::string construction).
  uint32_t get_effect_index(const char *name, size_t len) const {
    if (len == 4 && ESPHOME_strncasecmp_P(name, ESPHOME_PSTR("none"), 4) == 0) {
      return 0;
    }
    StringRef ref(name, len);
    for (size_t i = 0; i < this->effects_.size(); i++) {
      if (str_equals_case_insensitive(ref, this->effects_[i]->get_name())) {
        return i + 1;
      }
    }
    return 0;
  }

  /// Get effect by index. Returns nullptr if index is invalid.
  LightEffect *get_effect_by_index(uint32_t index) const {
    if (index == 0 || index > this->effects_.size()) {
      return nullptr;
    }
    return this->effects_[index - 1];  // Effects are 1-indexed in active_effect_index_
  }

  /// Get effect name by index. Returns "None" for index 0, empty string for invalid index.
  std::string get_effect_name_by_index(uint32_t index) const {
    if (index == 0) {
      return "None";
    }
    if (index > this->effects_.size()) {
      return "";  // Invalid index
    }
    return std::string(this->effects_[index - 1]->get_name());
  }

  /// The result of all the current_values_as_* methods have gamma correction applied.
  void current_values_as_binary(bool *binary) { this->current_values.as_binary(binary); }

  void current_values_as_brightness(float *brightness);

  void current_values_as_rgb(float *red, float *green, float *blue);

  void current_values_as_rgbw(float *red, float *green, float *blue, float *white);

  void current_values_as_rgbww(float *red, float *green, float *blue, float *cold_white, float *warm_white,
                               bool constant_brightness = false) {
    this->current_values_as_rgbww(red, green, blue, cold_white, warm_white,
                                  constant_brightness ? ConstantBrightness::CONSTANT_BRIGHTNESS_ENABLED
                                                      : ConstantBrightness::CONSTANT_BRIGHTNESS_DISABLED);
  }
  void current_values_as_rgbww(float *red, float *green, float *blue, float *cold_white, float *warm_white,
                               ConstantBrightness constant_brightness);

  void current_values_as_rgbct(float *red, float *green, float *blue, float *color_temperature,
                               float *white_brightness);

  void current_values_as_cwww(float *cold_white, float *warm_white, bool constant_brightness = false) {
    this->current_values_as_cwww(cold_white, warm_white,
                                 constant_brightness ? ConstantBrightness::CONSTANT_BRIGHTNESS_ENABLED
                                                     : ConstantBrightness::CONSTANT_BRIGHTNESS_DISABLED);
  }
  void current_values_as_cwww(float *cold_white, float *warm_white, ConstantBrightness constant_brightness);

#ifdef USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS
  /** current_values_as_cwww() for white channels of unequal light output.
   *
   * The relative brightnesses give each channel's light at full output, normalised so the stronger is 1.0 (codegen
   * does this from cold_to_warm_ratio); both must be > 0. The mode then balances the light instead of the output
   * levels: enabled holds it at what the weaker channel gives alone, color temperature priority drives both
   * channels fully where their light balances, disabled splits the light by color temperature and drives the
   * stronger-needed channel at the brightness, so both are full exactly where their light balances. 1.0 for both is
   * the overload above.
   */
  void current_values_as_cwww(float *cold_white, float *warm_white, ConstantBrightness constant_brightness,
                              float cold_white_relative_brightness, float warm_white_relative_brightness);
  /// current_values_as_rgbww() for white channels of unequal light output, see current_values_as_cwww().
  void current_values_as_rgbww(float *red, float *green, float *blue, float *cold_white, float *warm_white,
                               ConstantBrightness constant_brightness, float cold_white_relative_brightness,
                               float warm_white_relative_brightness);
#endif

  void current_values_as_ct(float *color_temperature, float *white_brightness);

  /**
   * Indicator if a transformer (e.g. transition) is active. This is useful
   * for effects e.g. at the start of the apply() method, add a check like:
   *
   * if (this->state_->is_transformer_active()) {
   *   // Something is already running.
   *   return;
   * }
   */
  bool is_transformer_active() const { return this->is_transformer_active_; }

 protected:
  // The two halves of loop()
  void apply_effect_and_transformer_();
  void write_if_pending_();
#ifdef USE_LIGHT_WRITE_ON_SETUP
  /// The write of a loop() pass, without its effect and transition steps; setup() calls it with write_on_setup.
  virtual void write_start_up_state() { this->write_if_pending_(); }
#endif  // USE_LIGHT_WRITE_ON_SETUP
  friend LightOutput;
  friend LightCall;
  friend class AddressableLight;
  friend class LightFlashTransformer;

#ifdef USE_LIGHT_CALLER_ID
  /// Value of call_caller_id_ while no call or transition end is running
  static constexpr LightCallerId NO_ACTIVE_CALL = static_cast<LightCallerId>(0xFF);

  class CallerIdScope {
   public:
    CallerIdScope(LightState &state, LightCallerId caller_id)
        : state_(state), previous_caller_id_(state.call_caller_id_) {
      this->state_.call_caller_id_ = caller_id;
    }
    ~CallerIdScope() { this->state_.call_caller_id_ = this->previous_caller_id_; }
    CallerIdScope(const CallerIdScope &) = delete;
    CallerIdScope &operator=(const CallerIdScope &) = delete;

   private:
    LightState &state_;
    LightCallerId previous_caller_id_;
  };
#endif

#ifdef USE_LIGHT_PUBLISH_REASON
  void publish_state_(LightPublishReason reason);
#else
  void publish_state_(LightPublishReason /*reason*/) { this->publish_state(); }
#endif

  /// Internal method to start an effect with the given index
  void start_effect_(uint32_t effect_index);
  /// Internal method to get the currently active effect
  LightEffect *get_active_effect_();
  /// Internal method to stop the current effect (if one is active).
  void stop_effect_();
#ifdef USE_LIGHT_BRIGHTNESS
  /// Internal method to start a transition to the target color with the given length.
#ifdef USE_LIGHT_MOVE
  void start_transition_(const LightColorValues &target, uint32_t length, bool set_remote_values, LightMoveKind move);
#else
  void start_transition_(const LightColorValues &target, uint32_t length, bool set_remote_values);
#endif

  /// End the running transformer: keep a reusable one in transformer_ for the next transition, free others.
  void end_transformer_();
  bool is_transformer_running_() const { return this->transformer_running_; }
#else
  // Only flash exists without brightness, and its transformer is freed when it ends
  void end_transformer_() { this->transformer_ = nullptr; }
  bool is_transformer_running_() const { return this->transformer_ != nullptr; }
#endif

  /// Internal method to start a flash for the specified amount of time.
  void start_flash_(const LightColorValues &target, uint32_t length, bool set_remote_values);

  /// Internal method to set the color values to target immediately (with no transition).
  void set_immediately_(const LightColorValues &target, bool set_remote_values);

  /// Point remote_values at the new transformer's target and, when this light publishes
  /// intermediate states on an interval, start the interval clock.
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  void set_transformer_remote_values_(const LightColorValues &target, bool set_remote_values);
#else
  void set_transformer_remote_values_(const LightColorValues &target, bool set_remote_values) {
    if (set_remote_values) {
      this->remote_values = target;
    }
  }
#endif

#ifdef USE_LIGHT_PREFERENCES
  /// Internal method to save the current remote_values to the preferences
  void save_remote_values_();
#endif

#ifdef USE_LIGHT_MOVE_COLOR_TEMPERATURE
  /// During a move of color temperature on cold/warm white channels, set the channels from the color temperature, at
  /// the scale the move started with.
  void follow_color_temperature_();
#endif

  /// Disable loop if neither transformer nor effect is active
  void disable_loop_if_idle_();

  /// Schedule a write to the light output and enable the loop to process it
  void schedule_write_() {
    this->next_write_ = true;
    this->enable_loop();
  }

  /// Store the output to allow effects to have more access.
  LightOutput *output_;
  /// The running transformer (transition/flash), or the last reusable transition kept for the next one.
  /// Only valid as the running one while is_transformer_running_() is true.
  std::unique_ptr<LightTransformer> transformer_{nullptr};
#ifdef USE_LIGHT_EFFECTS
  /// List of effects for this light.
  ConstVector<LightEffect *> effects_;
#else
  // No light has effects; the effect paths fold away
  static constexpr ConstVector<LightEffect *> effects_ PROGMEM{};
#endif
#ifdef USE_LIGHT_PREFERENCES
  /// Object used to store the persisted values of the light.
  ESPPreferenceObject rtc_;
#endif

  /** Listeners for remote values changes.
   *
   * "Remote values" are light color values that are reported to the frontend and have a lower
   * publish frequency than the "real" color values. For example, during transitions the current
   * color value may change continuously, but the remote values will be reported as the target values
   * starting with the beginning of the transition.
   *
   * Held inline on MQTT builds, which always register here, and lazily allocated otherwise.
   * Holds the listeners and the on_turn_on and on_state callbacks in registration order.
   */
  EntityCallbackManager<void()> remote_values_callback_;

  /** Listeners for target state reached.
   * Notified when the state of current_values and remote_values are equal
   * (when the transition is finished).
   *
   * Lazily allocated - only created when a listener is actually registered.
   * Holds the listeners and the on_turn_off callbacks in registration order.
   */
  LazyCallbackManager<void()> target_state_reached_callback_;

  /// Callback that resolves the boot-time state — called once during setup, then cleared.
  /// Values live in flash as function body; no per-instance data storage beyond this pointer.
  void (*state_callback_)(LightStateRTCState &, bool restored){nullptr};

#ifdef USE_LIGHT_BRIGHTNESS
  /// Default transition length for all transitions in ms.
  uint32_t default_transition_length_{};
#endif
#ifdef USE_LIGHT_FLASH_TRANSITION_LENGTH
  /// Transition length to use for flash transitions.
  uint32_t flash_transition_length_{};  // Keep in sync with DEFAULT_FLASH_TRANSITION_LENGTH in __init__.py
#endif
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  uint32_t transition_state_publish_interval_{0};
  uint32_t last_transition_state_publish_{0};
#endif
#ifdef USE_LIGHT_GAMMA_LUT
  const GammaTable *gamma_table_{nullptr};
#endif  // USE_LIGHT_GAMMA_LUT

#ifdef USE_LIGHT_EFFECTS
  /// 1-based index of the active effect, 0 if none; codegen caps effects at MAX_EFFECTS in effects.py
  uint16_t active_effect_index_{};
#else
  static constexpr uint16_t active_effect_index_{0};
#endif
#ifdef USE_LIGHT_RESUME_EFFECT
  /// The effect index that was active when the light was last turned off; shares the active index's word
  uint16_t previous_effect_index_{0};
#endif  // USE_LIGHT_RESUME_EFFECT
  /// Whether the light value should be written in the next cycle.
  bool next_write_{true};  // a plain bool: it is the most written flag, and still shares the index's word
  // for effects, true if a transformer (transition) is active.
  bool is_transformer_active_ : 1 {false};
#ifdef USE_LIGHT_BRIGHTNESS
  /// True from the call that starts a transition or flash until it ends; transformer_ may outlive it.
  bool transformer_running_ : 1 {false};
#endif
  bool called_ : 1 {false};  // see called_since_clear()
#ifdef USE_LIGHT_MOVE
  /// The running move
  LightMoveKind move_ : 2 {LightMoveKind::LIGHT_MOVE_KIND_NONE};
#endif
  /// Whether this light persists its state to preferences at all.
  bool save_enabled_ : 1 {false};
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  /// True while the active transformer publishes current_values on an interval from loop().
  bool transition_publish_enabled_ : 1 {false};
#ifdef USE_LIGHT_PUBLISH_REASON
  /// Set by a flash whose end the light publishes itself, see transition_publish_enabled_
  bool flash_end_pending_ : 1 {false};
#endif
#endif
#ifdef USE_LIGHT_PUBLISH_REASON
  LightPublishReason publish_reason_ : 2 {LightPublishReason::LIGHT_PUBLISH_REASON_CALL};
#endif
#ifdef USE_LIGHT_RESUME_EFFECT
  /// Whether a plain turn-on restores the effect that was active when the light was turned off.
  bool resume_effect_ : 1 {false};
#endif  // USE_LIGHT_RESUME_EFFECT
#ifdef USE_LIGHT_WRITE_ON_SETUP
  /// Whether setup() writes the initial state; the output must be set up before the light.
  bool write_on_setup_ : 1 {false};
#endif  // USE_LIGHT_WRITE_ON_SETUP
#ifdef USE_LIGHT_CALLER_ID
  LightCallerId call_caller_id_{NO_ACTIVE_CALL};
  LightCallerId transformer_caller_id_{LightCallerId::LIGHT_CALLER_ID_NONE};
#endif
};

}  // namespace esphome::light
