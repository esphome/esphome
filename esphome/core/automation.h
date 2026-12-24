#pragma once

#include "esphome/core/chain.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/core/progmem.h"
#include "esphome/core/string_ref.h"
#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstring>
#include <functional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace esphome {

/// Function-pointer-only templatable storage (4 bytes on 32-bit).
/// Used by the TEMPLATABLE_VALUE macro for codegen-managed fields.
/// Codegen wraps constants in stateless lambdas so only a function pointer is needed.
template<typename T, typename... X> class TemplatableFn {
 public:
  constexpr TemplatableFn() = default;
  TemplatableFn(std::nullptr_t) = delete;

  // Exact return type match — direct function pointer storage
  // constexpr so codegen can place arrays of these in flash.
  template<typename F>
  constexpr TemplatableFn(F f)
    requires std::convertible_to<F, T (*)(X...)>
      : f_(f) {}

  // Convertible return type (e.g., int -> uint8_t) — casting trampoline.
  // Stateless lambdas are default-constructible in C++20, so F{} recreates the lambda inside
  // the trampoline without capturing. This compiles to the same code as a direct call + cast.
  // Deprecated: codegen should use the correct output type to avoid the trampoline.
  template<typename F>
  [[deprecated("Lambda return type does not match TemplatableFn<T> — use the correct type in "
               "codegen")]] TemplatableFn(F)
    requires(!std::convertible_to<F, T (*)(X...)>) && std::invocable<F, X...> &&
            std::convertible_to<std::invoke_result_t<F, X...>, T> && std::is_empty_v<F> && std::default_initializable<F>
      : f_([](X... x) -> T { return static_cast<T>(F{}(std::forward<X>(x)...)); }) {}

  // Reject any callable that didn't match the above (stateful lambdas or inconvertible return types)
  template<typename F>
  TemplatableFn(F)
    requires std::invocable<F, X...> && (!std::convertible_to<F, T (*)(X...)>) &&
                 (!std::is_empty_v<F> || !std::convertible_to<std::invoke_result_t<F, X...>, T> ||
                  !std::default_initializable<F>)
  = delete;

  // Reject raw (non-callable) values with a helpful diagnostic pointing at the Python-side fix.
  // TemplatableFn stores only a function pointer (4 bytes), so constants must be wrapped in a
  // stateless lambda by codegen. External components hitting this error should use
  // `cg.templatable(value, args, type)` in their Python __init__.py before passing to the setter.
  template<typename V>
  TemplatableFn(V)
    requires(!std::invocable<V, X...>) && (!std::convertible_to<V, T (*)(X...)>)
  {
    static_assert(sizeof(V) == 0, "Missing cg.templatable(...) in Python codegen for this TEMPLATABLE_VALUE "
                                  "field. The wrapper was always required; it worked by accident because the old "
                                  "TemplatableValue implicitly converted raw constants. TemplatableFn cannot. See "
                                  "https://developers.esphome.io/blog/2026/04/09/"
                                  "templatablefn-4-byte-templatable-storage-for-trivially-copyable-types/");
  }

  bool has_value() const { return this->f_ != nullptr; }

  T value(X... x) const { return this->f_ ? this->f_(std::forward<X>(x)...) : T{}; }

  optional<T> optional_value(X... x) const {
    if (!this->f_)
      return {};
    return this->f_(std::forward<X>(x)...);
  }

  T value_or(X... x, T default_value) const { return this->f_ ? this->f_(std::forward<X>(x)...) : default_value; }

 protected:
  T (*f_)(X...){nullptr};
};

/// Byte payload that is either a stateless lambda or a static table, which may be in PROGMEM.
/// 8 bytes on 32-bit; codegen stores constant payloads as shared flash tables.
template<typename B, typename... Ts> class TemplatableBuffer {
 public:
  void set_template(B (*func)(Ts...)) {
    this->code_.func = func;
    this->len_ = -1;
  }
  void set_static(const uint8_t *data, uint16_t len) {
    this->code_.data = data;
    this->len_ = len;
  }
  bool is_static() const { return this->len_ >= 0; }
  /// Only valid when is_static(); may point to PROGMEM, so read it with progmem_memcpy or progmem_read_byte.
  const uint8_t *data() const { return this->code_.data; }
  /// Only valid when is_static().
  size_t size() const { return static_cast<size_t>(this->len_); }
  B value(const Ts &...x) const {
    if (this->len_ < 0)
      return this->code_.func(x...);
    return to_buffer(this->code_.data, this->size());
  }
  /// Calls fn(const uint8_t *data, size_t len) with the payload readable from RAM: the lambda's buffer, a static
  /// table directly, or on ESP8266 a copy of the PROGMEM table (on the stack up to N bytes).
  template<size_t N = 64, typename F> void visit(F &&fn, const Ts &...x) const {
    if (this->len_ < 0) {
      const B bytes = this->code_.func(x...);
      fn(bytes.data(), bytes.size());
      return;
    }
    const size_t len = this->static_len_();
#ifdef USE_ESP8266
    SmallBufferWithHeapFallback<N> buf(len);
    if (len != 0)
      progmem_memcpy(buf.get(), this->code_.data, len);
    fn(buf.get(), len);
#else
    fn(this->code_.data, len);
#endif
  }

 protected:
  // A fixed-capacity B keeps only what fits, so visit() passes what value() returns
  size_t static_len_() const {
    if constexpr (requires { B::capacity(); }) {
      return std::min(this->size(), B::capacity());
    } else {
      return this->size();
    }
  }

  static B to_buffer(const uint8_t *data, size_t len) {
    B out;
    out.resize(len);
    // An empty payload is (nullptr, 0), and memcpy from nullptr is undefined even for zero bytes.
    if (out.size() != 0)
      progmem_memcpy(out.data(), data, out.size());  // byte loads from flash fault on ESP8266
    return out;
  }

  union {
    B (*func)(Ts...);
    const uint8_t *data;
  } code_{};
  int32_t len_{-1};  // -1: lambda, otherwise the length of the static table
};

template<typename... Ts> using TemplatableBytes = TemplatableBuffer<std::vector<uint8_t>, Ts...>;

#define TEMPLATABLE_BUFFER(name, ...) \
 protected: \
  TemplatableBuffer<__VA_ARGS__, Ts...> name##_{}; \
\
 public: \
  void set_##name##_template(__VA_ARGS__ (*func)(Ts...)) { this->name##_.set_template(func); } \
  void set_##name##_static(const uint8_t *data, uint16_t len) { this->name##_.set_static(data, len); }

#define TEMPLATABLE_BYTES(name) TEMPLATABLE_BUFFER(name, std::vector<uint8_t>)

// Forward declaration for TemplatableValue (string specialization needs it)
template<typename T, typename... X> class TemplatableValue;

/// Selects TemplatableFn (4 bytes) for trivially copyable types, TemplatableValue (8 bytes) otherwise.
/// Non-trivial types (std::string, std::vector<uint8_t>, etc.) need TemplatableValue for raw value
/// storage, PROGMEM/FlashStringHelper support (strings), and proper copy/move/destruction.
template<typename T, typename... X>
using TemplatableStorage =
    std::conditional_t<std::is_trivially_copyable_v<T>, TemplatableFn<T, X...>, TemplatableValue<T, X...>>;

#define TEMPLATABLE_VALUE_(type, name) \
 protected: \
  TemplatableStorage<type, Ts...> name##_{}; \
\
 public: \
  template<typename V> void set_##name(V name) { this->name##_ = name; }

#define TEMPLATABLE_VALUE(type, name) TEMPLATABLE_VALUE_(type, name)

/// Primary TemplatableValue: stores either a constant value or a function pointer.
/// No std::function, no string-specific paths. 8 bytes on 32-bit.
/// Accepts raw constants for backward compatibility with direct C++ usage.
template<typename T, typename... X> class TemplatableValue {
 public:
  TemplatableValue() = default;
  TemplatableValue(std::nullptr_t) = delete;

  // Accept raw constants
  template<typename V>
  TemplatableValue(V value)
    requires(!std::invocable<V, X...>)
      : tag_(VALUE) {
    new (&this->storage_.value_) T(static_cast<T>(std::move(value)));
  }

  // Accept stateless lambdas (convertible to function pointer)
  template<typename F>
  TemplatableValue(F f)
    requires std::convertible_to<F, T (*)(X...)>
      : tag_(FN) {
    this->storage_.f_ = f;
  }

  // Convertible return type (e.g., int -> uint8_t) — casting trampoline
  template<typename F>
  [[deprecated("Lambda return type does not match TemplatableValue<T> — use the correct type in "
               "codegen")]] TemplatableValue(F)
    requires(!std::convertible_to<F, T (*)(X...)>) && std::invocable<F, X...> &&
            std::convertible_to<std::invoke_result_t<F, X...>, T> && std::is_empty_v<F> && std::default_initializable<F>
      : tag_(FN) {
    this->storage_.f_ = [](X... x) -> T { return static_cast<T>(F{}(std::forward<X>(x)...)); };
  }

  // Reject any callable that didn't match the above
  template<typename F>
  TemplatableValue(F)
    requires std::invocable<F, X...> && (!std::convertible_to<F, T (*)(X...)>) &&
                 (!std::is_empty_v<F> || !std::convertible_to<std::invoke_result_t<F, X...>, T> ||
                  !std::default_initializable<F>)
  = delete;

  TemplatableValue(const TemplatableValue &other) : tag_(other.tag_) {
    if (this->tag_ == VALUE) {
      new (&this->storage_.value_) T(other.storage_.value_);
    } else if (this->tag_ == FN) {
      this->storage_.f_ = other.storage_.f_;
    }
  }

  TemplatableValue(TemplatableValue &&other) noexcept : tag_(other.tag_) {
    if (this->tag_ == VALUE) {
      new (&this->storage_.value_) T(std::move(other.storage_.value_));
      other.destroy_();
    } else if (this->tag_ == FN) {
      this->storage_.f_ = other.storage_.f_;
    }
    other.tag_ = NONE;
  }

  TemplatableValue &operator=(const TemplatableValue &other) {
    if (this != &other) {
      this->destroy_();
      this->tag_ = other.tag_;
      if (this->tag_ == VALUE) {
        new (&this->storage_.value_) T(other.storage_.value_);
      } else if (this->tag_ == FN) {
        this->storage_.f_ = other.storage_.f_;
      }
    }
    return *this;
  }

  TemplatableValue &operator=(TemplatableValue &&other) noexcept {
    if (this != &other) {
      this->destroy_();
      this->tag_ = other.tag_;
      if (this->tag_ == VALUE) {
        new (&this->storage_.value_) T(std::move(other.storage_.value_));
        other.destroy_();
      } else if (this->tag_ == FN) {
        this->storage_.f_ = other.storage_.f_;
      }
      other.tag_ = NONE;
    }
    return *this;
  }

  ~TemplatableValue() { this->destroy_(); }

  bool has_value() const { return this->tag_ != NONE; }

  T value(X... x) const {
    if (this->tag_ == FN)
      return this->storage_.f_(std::forward<X>(x)...);
    if (this->tag_ == VALUE)
      return this->storage_.value_;
    return T{};
  }

  optional<T> optional_value(X... x) const {
    if (this->tag_ == NONE)
      return {};
    return this->value(std::forward<X>(x)...);
  }

  T value_or(X... x, T default_value) const {
    if (this->tag_ == NONE)
      return default_value;
    return this->value(std::forward<X>(x)...);
  }

 protected:
  void destroy_() {
    if constexpr (!std::is_trivially_destructible_v<T>) {
      if (this->tag_ == VALUE)
        this->storage_.value_.~T();
    }
  }

  enum Tag : uint8_t { NONE, VALUE, FN } tag_{NONE};
  // Union with explicit ctor/dtor to support non-trivially-constructible/destructible T
  // (e.g., std::vector<uint8_t>). Lifetime of value_ is managed externally via
  // placement new and destroy_().
  union Storage {
    constexpr Storage() : f_(nullptr) {}
    constexpr ~Storage() {}
    T value_;
    T (*f_)(X...);
  } storage_;
};

/// Specialization for std::string: supports VALUE, STATIC_STRING, FLASH_STRING,
/// stateless lambdas, and stateful lambdas (std::function).
template<typename... X> class TemplatableValue<std::string, X...> {
 public:
  TemplatableValue() : type_(NONE) {}

  // For const char*: store pointer directly, no heap allocation.
  // String remains in flash and is only converted to std::string when value() is called.
  TemplatableValue(const char *str) : type_(STATIC_STRING) { this->static_str_ = str; }

#ifdef USE_ESP8266
  // On ESP8266, __FlashStringHelper* is a distinct type from const char*.
  // ESPHOME_F(s) expands to F(s) which returns __FlashStringHelper* pointing to PROGMEM.
  // Store as FLASH_STRING — value()/is_empty()/ref_or_copy_to() use _P functions.
  TemplatableValue(const __FlashStringHelper *str) : type_(FLASH_STRING) {
    this->static_str_ = reinterpret_cast<const char *>(str);
  }
#endif

  template<typename F>
  TemplatableValue(F value)
    requires(!std::invocable<F, X...>)
      : type_(VALUE) {
    this->value_ = new std::string(std::move(value));
  }

  // For stateless lambdas (convertible to function pointer): use function pointer
  template<typename F>
  TemplatableValue(F f)
    requires std::invocable<F, X...> && std::convertible_to<F, std::string (*)(X...)>
      : type_(STATELESS_LAMBDA) {
    this->stateless_f_ = f;  // Implicit conversion to function pointer
  }

  // For stateful lambdas (not convertible to function pointer): use std::function
  template<typename F>
  TemplatableValue(F f)
    requires std::invocable<F, X...> && (!std::convertible_to<F, std::string (*)(X...)>)
      : type_(LAMBDA) {
    this->f_ = new std::function<std::string(X...)>(std::move(f));
  }

  // Copy constructor
  TemplatableValue(const TemplatableValue &other) : type_(other.type_) {
    if (this->type_ == VALUE) {
      this->value_ = new std::string(*other.value_);
    } else if (this->type_ == LAMBDA) {
      this->f_ = new std::function<std::string(X...)>(*other.f_);
    } else if (this->type_ == STATELESS_LAMBDA) {
      this->stateless_f_ = other.stateless_f_;
    } else if (this->type_ == STATIC_STRING || this->type_ == FLASH_STRING) {
      this->static_str_ = other.static_str_;
    }
  }

  // Move constructor
  TemplatableValue(TemplatableValue &&other) noexcept : type_(other.type_) {
    if (this->type_ == VALUE) {
      this->value_ = other.value_;
      other.value_ = nullptr;
    } else if (this->type_ == LAMBDA) {
      this->f_ = other.f_;
      other.f_ = nullptr;
    } else if (this->type_ == STATELESS_LAMBDA) {
      this->stateless_f_ = other.stateless_f_;
    } else if (this->type_ == STATIC_STRING || this->type_ == FLASH_STRING) {
      this->static_str_ = other.static_str_;
    }
    other.type_ = NONE;
  }

  // Assignment operators
  TemplatableValue &operator=(const TemplatableValue &other) {
    if (this != &other) {
      this->~TemplatableValue();
      new (this) TemplatableValue(other);
    }
    return *this;
  }

  TemplatableValue &operator=(TemplatableValue &&other) noexcept {
    if (this != &other) {
      this->~TemplatableValue();
      new (this) TemplatableValue(std::move(other));
    }
    return *this;
  }

  ~TemplatableValue() {
    if (this->type_ == VALUE) {
      delete this->value_;
    } else if (this->type_ == LAMBDA) {
      delete this->f_;
    }
    // STATELESS_LAMBDA/STATIC_STRING/FLASH_STRING/NONE: no cleanup needed (pointers, not heap-allocated)
  }

  bool has_value() const { return this->type_ != NONE; }
  /// Whether the value comes from a lambda, so it may differ between reads.
  bool is_lambda() const { return this->type_ == LAMBDA || this->type_ == STATELESS_LAMBDA; }

  std::string value(X... x) const {
    switch (this->type_) {
      case STATELESS_LAMBDA:
        return this->stateless_f_(std::forward<X>(x)...);  // Direct function pointer call
      case LAMBDA:
        return (*this->f_)(std::forward<X>(x)...);  // std::function call
      case VALUE:
        return *this->value_;
      case STATIC_STRING:
        return std::string(this->static_str_);
#ifdef USE_ESP8266
      case FLASH_STRING:
        return progmem_string(reinterpret_cast<ProgmemStr>(this->static_str_));
#endif
      case NONE:
      default:
        return {};
    }
  }

  optional<std::string> optional_value(X... x) const {
    if (!this->has_value())
      return {};
    return this->value(std::forward<X>(x)...);
  }

  std::string value_or(X... x, std::string default_value) const {
    if (!this->has_value())
      return default_value;
    return this->value(std::forward<X>(x)...);
  }

  /// Check if this holds a static string (const char* stored without allocation)
  /// The pointer is always directly readable (RAM or flash-mapped).
  /// Returns false for FLASH_STRING (PROGMEM on ESP8266, requires _P functions).
  // Remove before 2027.4.0
  ESPDEPRECATED("Read the value with ref_or_copy_to() instead. Removed in 2027.4.0", "2026.10.0")
  bool is_static_string() const { return this->type_ == STATIC_STRING; }

  /// Get the static string pointer (only valid if is_static_string() returns true)
  /// The pointer is always directly readable — FLASH_STRING uses a separate type.
  // Remove before 2027.4.0
  ESPDEPRECATED("Use ref_or_copy_to() instead. Removed in 2027.4.0", "2026.10.0")
  const char *get_static_string() const { return this->static_str_; }

  /// Check if the string value is empty without allocating.
  /// For NONE, returns true. For STATIC_STRING/VALUE, checks without allocation.
  /// For LAMBDA/STATELESS_LAMBDA, must call value() which may allocate.
  bool is_empty() const {
    switch (this->type_) {
      case NONE:
        return true;
      case STATIC_STRING:
        return this->static_str_ == nullptr || this->static_str_[0] == '\0';
#ifdef USE_ESP8266
      case FLASH_STRING:
        // PROGMEM pointer — must use progmem_read_byte on ESP8266
        return this->static_str_ == nullptr ||
               progmem_read_byte(reinterpret_cast<const uint8_t *>(this->static_str_)) == '\0';
#endif
      case VALUE:
        return this->value_->empty();
      default:  // LAMBDA/STATELESS_LAMBDA - must call value()
        return this->value().empty();
    }
  }

  /// Get a StringRef to the string value without heap allocation when possible.
  /// For STATIC_STRING/VALUE, returns reference to existing data (no allocation).
  /// For FLASH_STRING (ESP8266 PROGMEM), copies to provided buffer via _P functions.
  /// For LAMBDA/STATELESS_LAMBDA, calls value(), copies to provided buffer, returns ref to buffer.
  /// @param lambda_buf Buffer used only for copy cases (must remain valid while StringRef is used).
  /// @param lambda_buf_size Size of the buffer.
  /// @return StringRef pointing to the string data.
  StringRef ref_or_copy_to(char *lambda_buf, size_t lambda_buf_size) const {
    switch (this->type_) {
      case NONE:
        return StringRef();
      case STATIC_STRING:
        if (this->static_str_ == nullptr)
          return StringRef();
        return StringRef(this->static_str_, strlen(this->static_str_));
#ifdef USE_ESP8266
      case FLASH_STRING:
        if (this->static_str_ == nullptr)
          return StringRef();
        {
          // PROGMEM pointer — copy to buffer via _P functions
          size_t len = strlen_P(this->static_str_);
          size_t copy_len = std::min(len, lambda_buf_size - 1);
          memcpy_P(lambda_buf, this->static_str_, copy_len);
          lambda_buf[copy_len] = '\0';
          return StringRef(lambda_buf, copy_len);
        }
#endif
      case VALUE:
        return StringRef(this->value_->data(), this->value_->size());
      default: {  // LAMBDA/STATELESS_LAMBDA - must call value() and copy
        std::string result = this->value();
        size_t copy_len = std::min(result.size(), lambda_buf_size - 1);
        memcpy(lambda_buf, result.data(), copy_len);
        lambda_buf[copy_len] = '\0';
        return StringRef(lambda_buf, copy_len);
      }
    }
  }

 protected:
  enum : uint8_t {
    NONE,
    VALUE,
    LAMBDA,
    STATELESS_LAMBDA,
    STATIC_STRING,  // For const char* — avoids heap allocation
    FLASH_STRING,   // PROGMEM pointer on ESP8266; never set on other platforms
  } type_;
  union {
    std::string *value_;                   // Heap-allocated string (VALUE)
    std::function<std::string(X...)> *f_;  // Heap-allocated std::function (LAMBDA)
    std::string (*stateless_f_)(X...);     // Function pointer (STATELESS_LAMBDA)
    const char *static_str_;               // For STATIC_STRING and FLASH_STRING types
  };
};

/// How deferring actions store a trigger argument: a copy, since a referenced object may be gone once the trigger
/// returns, unless the type cannot be copied (e.g. an entity, which outlives the wait). A copyable `Base &` would be
/// stored sliced, so entity-like argument types must not be copyable.
template<typename T>
using stored_trigger_arg_t =
    std::conditional_t<std::is_copy_constructible_v<std::remove_cvref_t<T>>, std::remove_cvref_t<T>, T>;

/** Base class for all automation conditions.
 *
 * @tparam Ts The template parameters to pass when executing.
 */
template<typename... Ts> class Condition {
 public:
  /// Check whether this condition passes. This condition check must be instant, and not cause any delays.
  virtual bool check(const Ts &...x) = 0;

  /// Call check with a tuple of values as parameter.
  bool check_tuple(const std::tuple<Ts...> &tuple) {
    return this->check_tuple_(tuple, std::make_index_sequence<sizeof...(Ts)>{});
  }

 protected:
  template<size_t... S> bool check_tuple_(const std::tuple<Ts...> &tuple, std::index_sequence<S...> /*unused*/) {
    return this->check(std::get<S>(tuple)...);
  }
};

/// The bounds of an on_value_range trigger; a NaN bound is not checked.
struct ValueRange {
  float min;
  float max;
  /// Whether x is in range; with both bounds NaN the previous result is kept.
  bool contains(float x, bool previous) const {
    if (std::isnan(this->min))
      return std::isnan(this->max) ? previous : x <= this->max;
    if (std::isnan(this->max))
      return x >= this->min;
    return this->min <= x && x <= this->max;
  }
};

template<typename... Ts> class Automation;

template<typename... Ts> class Trigger {
 public:
  /// Inform the parent automation that the event has triggered.
  // Force-inline: collapses the Trigger→Automation→ActionList forwarding
  // chain into a single frame, reducing automation call stack depth.
  inline void trigger(const Ts &...x) ESPHOME_ALWAYS_INLINE {
    if (this->automation_parent_ == nullptr)
      return;
    this->automation_parent_->trigger(x...);
  }
  void set_automation_parent(Automation<Ts...> *automation_parent) { this->automation_parent_ = automation_parent; }

  /// Stop any action connected to this trigger.
  void stop_action() {
    if (this->automation_parent_ == nullptr)
      return;
    this->automation_parent_->stop();
  }
  /// Returns true if any action connected to this trigger is running.
  bool is_action_running() {
    if (this->automation_parent_ == nullptr)
      return false;
    return this->automation_parent_->is_running();
  }

 protected:
  Automation<Ts...> *automation_parent_{nullptr};
};

template<typename... Ts> class ActionList;

// A branch's last action links to its owner (if, while). Only Action objects are tagged, never function pointers,
// which use the low bit on ARM Thumb (#9283).
template<typename... Ts> class Action {
 public:
  virtual void play_complex(const Ts &...x) {
    this->num_running_++;
    this->play(x...);
    this->play_next_(x...);
  }
  void stop_complex() {
    if (num_running_) {
      this->stop();
      this->num_running_ = 0;
    }
    this->stop_next_();
  }
  /// Check if this or any of the following actions are currently running.
  bool is_running() { return this->num_running_ > 0 || this->is_running_next_(); }

  /// The total number of actions that are currently running in this plus any of
  /// the following actions in the chain.
  int num_running_total() {
    int total = this->num_running_;
    if (Action *next = this->link_.next())
      total += next->num_running_total();
    return total;
  }

 protected:
  friend ActionList<Ts...>;

  /// For a branch owner (if, while), play() runs when the branch finishes.
  virtual void play(const Ts &...x) = 0;
  void play_next_(const Ts &...x) {
    if (this->num_running_ > 0) {
      this->num_running_--;
      if (this->link_.is_owner()) {
        this->link_.owner()->play(x...);
      } else if (Action *next = this->link_.next()) {
        next->play_complex(x...);
      }
    }
  }
  template<size_t... S> void play_next_tuple_(const std::tuple<Ts...> &tuple, std::index_sequence<S...> /*unused*/) {
    this->play_next_(std::get<S>(tuple)...);
  }
  void play_next_tuple_(const std::tuple<Ts...> &tuple) {
    this->play_next_tuple_(tuple, std::make_index_sequence<sizeof...(Ts)>{});
  }

  virtual void stop() {}
  void stop_next_() {
    if (Action *next = this->link_.next())
      next->stop_complex();
  }

  bool is_running_next_() {
    Action *next = this->link_.next();
    return next != nullptr && next->is_running();
  }

  /// The next action, or the owner on a branch's last action; nullptr ends a top-level list.
  ChainLink<Action<Ts...>, Action<Ts...>> link_;

  /// The number of instances of this sequence in the list of actions
  /// that is currently being executed.
  int num_running_{0};
};

template<typename... Ts> class ActionList {
 public:
  void add_action(Action<Ts...> *action) { *this->tail_() = action; }
  void add_actions(const std::initializer_list<Action<Ts...> *> &actions) {
    // Find tail once, then append all actions in a single pass
    Action<Ts...> **tail = this->tail_();
    for (auto *action : actions) {
      *tail = action;
      tail = action->link_.next_slot();
    }
  }
  /// Resume `owner` via play() when the list finishes; call once, after adding actions.
  void set_owner(Action<Ts...> *owner) {
    // Nothing to tag in an empty list
    if (this->actions_ != nullptr)
      *this->tail_() = ChainLink<Action<Ts...>, Action<Ts...>>::tagged(owner);
  }
  // Force-inline: part of the Trigger→Automation→ActionList forwarding
  // chain collapsed to reduce automation call stack depth.
  inline void play(const Ts &...x) ESPHOME_ALWAYS_INLINE {
    if (this->actions_ != nullptr)
      this->actions_->play_complex(x...);
  }
  void play_tuple(const std::tuple<Ts...> &tuple) {
    this->play_tuple_(tuple, std::make_index_sequence<sizeof...(Ts)>{});
  }
  void stop() {
    if (this->actions_ != nullptr)
      this->actions_->stop_complex();
  }
  bool empty() const { return this->actions_ == nullptr; }

  /// Check if any action in this action list is currently running.
  bool is_running() {
    if (this->actions_ == nullptr)
      return false;
    return this->actions_->is_running();
  }
  /// Return the number of actions in this action list that are currently running.
  int num_running() {
    if (this->actions_ == nullptr)
      return 0;
    return this->actions_->num_running_total();
  }

 protected:
  template<size_t... S> void play_tuple_(const std::tuple<Ts...> &tuple, std::index_sequence<S...> /*unused*/) {
    this->play(std::get<S>(tuple)...);
  }
  // Walk to the end of the chain; action lists are short and only built during setup()
  Action<Ts...> **tail_() {
    Action<Ts...> **tail = &this->actions_;
    while (*tail != nullptr) {
      // Not checked in release builds: only automation.py builds these lists, appending each action and
      // then finishing the branch once, so appending after set_owner() would be a codegen bug.
      ESPHOME_DEBUG_ASSERT(!(*tail)->link_.is_owner());
      tail = (*tail)->link_.next_slot();
    }
    return tail;
  }

  Action<Ts...> *actions_{nullptr};
};

template<typename... Ts> class Automation {
 public:
  /// Default constructor for use with TriggerForwarder (no Trigger object needed).
  // User provided, not "= default": `new(p) Automation()` would zero-fill .bss that is already zero.
  // constexpr and noexcept keep the rest of the implicit constructor's contract.
  constexpr Automation() noexcept {}
  explicit Automation(Trigger<Ts...> *trigger) { trigger->set_automation_parent(this); }

  void add_action(Action<Ts...> *action) { this->actions_.add_action(action); }
  void add_actions(const std::initializer_list<Action<Ts...> *> &actions) { this->actions_.add_actions(actions); }

  void stop() { this->actions_.stop(); }

  // Force-inline: part of the Trigger→Automation→ActionList forwarding
  // chain collapsed to reduce automation call stack depth.
  inline void trigger(const Ts &...x) ESPHOME_ALWAYS_INLINE { this->actions_.play(x...); }

  bool is_running() { return this->actions_.is_running(); }

  /// Return the number of actions in the action part of this automation that are currently running.
  int num_running() { return this->actions_.num_running(); }

 protected:
  ActionList<Ts...> actions_;
};

/// Triggers each automation in order; shared by every AutomationList size with the same arguments.
template<typename... Ts>
void trigger_automations(std::span<Automation<Ts...> *const> automations, const std::type_identity_t<Ts> &...x) {
  for (auto *automation : automations)
    automation->trigger(x...);
}

/// Automations a component triggers itself, sized at codegen time (count from cg.slot_counter).
template<size_t N, typename... Ts> class AutomationList {
 public:
  void add(Automation<Ts...> *automation) { this->automations_.push_back(automation); }
  bool empty() const { return this->automations_.empty(); }
  /// Arguments convert to Ts only when the list is not empty (e.g. `const char *` to std::string).
  template<typename... Args> void trigger(Args &&...x) {
    if (this->automations_.empty())
      return;
    trigger_automations<Ts...>(std::span<Automation<Ts...> *const>(this->automations_), x...);
  }

 protected:
  StaticVector<Automation<Ts...> *, N> automations_;
};

/// Callback forwarder that triggers an Automation directly.
/// One operator() instantiation per Automation<Ts...> signature, shared across all call sites.
/// Must stay pointer-sized to fit inline in Callback::ctx_ without heap allocation.
template<typename... Ts> struct TriggerForwarder {
  Automation<Ts...> *automation;
  void operator()(const Ts &...args) const { this->automation->trigger(args...); }
};

/// Callback forwarder that triggers an Automation<> only when the bool arg is true.
/// Must stay pointer-sized to fit inline in Callback::ctx_ without heap allocation.
struct TriggerOnTrueForwarder {
  Automation<> *automation;
  void operator()(bool state) const {
    if (state)
      this->automation->trigger();
  }
};

/// Callback forwarder that triggers an Automation<> only when the bool arg is false.
/// Must stay pointer-sized to fit inline in Callback::ctx_ without heap allocation.
struct TriggerOnFalseForwarder {
  Automation<> *automation;
  void operator()(bool state) const {
    if (!state)
      this->automation->trigger();
  }
};

// Ensure forwarders fit in Callback::ctx_ (pointer-sized inline storage).
// If these fail, the forwarder would heap-allocate in Callback::create().
static_assert(sizeof(TriggerForwarder<>) <= sizeof(void *));
static_assert(sizeof(TriggerOnTrueForwarder) <= sizeof(void *));
static_assert(sizeof(TriggerOnFalseForwarder) <= sizeof(void *));
static_assert(std::is_trivially_copyable_v<TriggerForwarder<>>);
static_assert(std::is_trivially_copyable_v<TriggerOnTrueForwarder>);
static_assert(std::is_trivially_copyable_v<TriggerOnFalseForwarder>);

/// What a TriggerTarget asks its function to do; int, as uint8_t costs a zero extension on Xtensa.
enum class TriggerTargetOp {
  TRIGGER_TARGET_OP_TRIGGER,
  TRIGGER_TARGET_OP_STOP,
  TRIGGER_TARGET_OP_TRIGGER_IF_IDLE,  // a kept Automation skips it while running; an inline run treats it as TRIGGER
};

/// Runs or stops a kept Automation; one copy per argument list, which trigger_target_automation() calls.
/// `x` is not deduced, so Automation<const int> matches.
template<typename... Ts>
void trigger_target_run_automation(Automation<Ts...> *automation, TriggerTargetOp op,
                                   const std::type_identity_t<Ts> *...x) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP) {
    automation->stop();
    return;
  }
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER_IF_IDLE && automation->is_running())
    return;
  automation->trigger(*x...);
}

/// A TriggerTarget function for an automation that keeps its Automation; A is the address of its pointer.
template<auto *A, typename... Ts> void trigger_target_automation(TriggerTargetOp op, const Ts *...x) {
  trigger_target_run_automation(*A, op, x...);
}

/// A TriggerTarget function that calls `void Body(const Ts &...)` on trigger; a stop does nothing.
template<auto Body, typename... Ts> void trigger_target_call(TriggerTargetOp op, const Ts *...x) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    return;
  Body(*x...);
}

/// A TriggerTarget function that calls `void Body(const uint8_t &running, const Ts &...)` on trigger; Body returns
/// once `running` reads 0. A stop inside a nested run ends the outer run too, as Automation::stop() does.
template<auto Body, typename... Ts> void trigger_target_stoppable(TriggerTargetOp op, const Ts *...x) {
  static uint8_t running;  // 0 once stopped; restored for an outer run
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP) {
    running = 0;
    return;
  }
  const uint8_t outer = running;
  running = 1;
  Body(running, *x...);
  if (!outer)
    running = 0;
}

/// Replaces a Trigger member: set by a setter from build_trigger_target(), checked with has_value().
/// stop_action() reaches only a kept Automation or a stoppable inline run.
/// R != void is for a component that derives from it to ask its own op through fn_; it wraps the adapters
/// and answers that op itself, as they run on any op but STOP.
template<typename R, typename... Ts> class BasicTriggerTarget {
  static_assert((!std::is_reference_v<Ts> && ...), "arguments are passed by pointer");

 public:
  using Fn = R (*)(TriggerTargetOp, const Ts *...);

  constexpr BasicTriggerTarget() = default;
  constexpr explicit BasicTriggerTarget(Fn fn) : fn_(fn) {}

  void trigger(const Ts &...x) const {
    if (this->fn_ != nullptr)
      this->fn_(TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER, &x...);
  }
  /// Runs the automation unless a kept Automation is still running from an earlier trigger.
  void trigger_if_idle(const Ts &...x) const {
    if (this->fn_ != nullptr)
      this->fn_(TriggerTargetOp::TRIGGER_TARGET_OP_TRIGGER_IF_IDLE, &x...);
  }
  void stop_action() const {
    if (this->fn_ != nullptr)
      this->fn_(TriggerTargetOp::TRIGGER_TARGET_OP_STOP, static_cast<const Ts *>(nullptr)...);
  }
  /// Whether an automation was set.
  bool has_value() const { return this->fn_ != nullptr; }

 protected:
  Fn fn_{nullptr};
};

template<typename... Ts> using TriggerTarget = BasicTriggerTarget<void, Ts...>;

static_assert(sizeof(TriggerTarget<>) == sizeof(void *));
static_assert(std::is_trivially_copyable_v<TriggerTarget<>>);

// Codegen use only. Under internal, so no YAML id has to be reserved for them.
namespace internal::change_trigger {

/// Codegen use only: whether `now` is true and `last` was not. Stores `now` in `last`, the copy one automation keeps.
inline bool entered(bool &last, bool now) {
  const bool result = now && !last;
  last = now;
  return result;
}

/// Codegen use only: whether `now` is false and `last` was true. Stores `now` in `last`.
inline bool left(bool &last, bool now) {
  const bool result = last && !now;
  last = now;
  return result;
}

/// Codegen use only: whether `now` differs from `last`; NaN counts as equal to NaN. Stores `now` in `last`.
/// `now` may be any type that converts to the copy's type without narrowing. A `last` that does not own its value
/// (StringRef) points at `now`'s bytes, which must stay valid and unchanged until the next call replaces `last`:
/// freed bytes leave it dangling, and bytes rewritten in place compare equal, so the change is missed.
template<typename T, typename U>
  requires(!std::is_same_v<T, const char *>) && requires(const U &u) { T{u}; }
bool changed(T &last, const U &now) {
  const T value{now};
  bool result = value != last;
  if constexpr (std::is_floating_point_v<T>)
    result = result && !(std::isnan(value) && std::isnan(last));
  last = value;
  return result;
}

/// Codegen use only: whether the null-terminated text `now` differs from `last`; nullptr counts as "".
/// Keeps the pointer, so the text `now` points to must outlive it and stay unchanged until replaced.
inline bool changed(const char *&last, const char *now) {
  const bool result = last != now && strcmp(last != nullptr ? last : "", now != nullptr ? now : "") != 0;
  last = now;
  return result;
}

}  // namespace internal::change_trigger

/// Component whose own logic decides when to run its automation: it calls fire(), which FireCallback implements.
/// Ts is the automation's argument list; derive from FiringComponent<Ts...> instead of Component.
template<typename... Ts> class FiringComponent : public Component {
  // fire() takes Ts by value, so a buffer type (vector, string) must be a reference or it is copied on every fire
  static_assert(((std::is_reference_v<Ts> || std::is_trivially_copyable_v<Ts>) && ...),
                "FiringComponent arguments must be references or trivially copyable");

 public:
  using Firing = FiringComponent;

 protected:
  virtual void fire(Ts... x) = 0;
};

/// The generated leaf for a FiringComponent base: fire() calls the automation function Fn, so the base's logic is
/// compiled once and each automation only adds a vtable.
template<auto Fn, class Base, class = typename Base::Firing> class FireCallback;
template<auto Fn, class Base, typename... Ts> class FireCallback<Fn, Base, FiringComponent<Ts...>> final : public Base {
 public:
  using Base::Base;

 protected:
  void fire(Ts... x) override { Fn(x...); }
};

}  // namespace esphome
