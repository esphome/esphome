#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/progmem.h"

#define ARDUINOJSON_ENABLE_STD_STRING 1  // NOLINT

#define ARDUINOJSON_USE_LONG_LONG 1  // NOLINT

#include <ArduinoJson.h>

namespace esphome::json {

// Link a string into the document instead of copying it. Only for a literal, a codegen table
// entry or a name set once during setup; never a stack buffer or an entity state.
inline JsonString linked(const char *s) { return JsonString(s, true); }
inline JsonString linked(const char *s, size_t len) { return JsonString(s, len, true); }
inline JsonString linked(const std::string &s) { return JsonString(s.c_str(), s.size(), true); }
JsonString linked(std::string &&) = delete;  // a temporary dies before the document is serialized
#ifdef USE_ESP8266
// A PROGMEM string is copied out of flash
inline ProgmemStr linked(ProgmemStr s) { return s; }
// A LogString is in flash on ESP8266, so it is copied out like a PROGMEM string
inline ProgmemStr linked(const LogString *s) { return reinterpret_cast<ProgmemStr>(s); }
#else
// Elsewhere a LogString is a plain string literal
inline JsonString linked(const LogString *s) { return linked(reinterpret_cast<const char *>(s)); }
#endif

/// Buffer for JSON serialization that uses stack allocation for small payloads.
/// Template parameter STACK_SIZE specifies the stack buffer size (default 512 bytes).
/// Supports move semantics for efficient return-by-value.
template<size_t STACK_SIZE = 640> class SerializationBuffer {
 public:
  static constexpr size_t BUFFER_SIZE = STACK_SIZE;  ///< Stack buffer size for this instantiation

  /// Construct with known size (typically from measureJson)
  explicit SerializationBuffer(size_t size) : size_(size) {
    if (size + 1 <= STACK_SIZE) {
      buffer_ = stack_buffer_;
    } else {
      heap_buffer_ = new char[size + 1];
      buffer_ = heap_buffer_;
    }
    buffer_[0] = '\0';
  }

  ~SerializationBuffer() { delete[] heap_buffer_; }

  // Move constructor - works with same template instantiation
  SerializationBuffer(SerializationBuffer &&other) noexcept
      : heap_buffer_(std::exchange(other.heap_buffer_, nullptr)), size_(other.size_) {
    if (other.buffer_ == other.stack_buffer_) {
      // Stack buffer - must copy content
      std::memcpy(stack_buffer_, other.stack_buffer_, size_ + 1);
      buffer_ = stack_buffer_;
    } else {
      // Heap buffer - ownership was taken above
      buffer_ = heap_buffer_;
    }
    // Leave moved-from object in valid empty state
    other.stack_buffer_[0] = '\0';
    other.buffer_ = other.stack_buffer_;
    other.size_ = 0;
  }

  // Move assignment
  SerializationBuffer &operator=(SerializationBuffer &&other) noexcept {
    if (this != &other) {
      delete[] heap_buffer_;
      heap_buffer_ = std::exchange(other.heap_buffer_, nullptr);
      size_ = other.size_;
      if (other.buffer_ == other.stack_buffer_) {
        std::memcpy(stack_buffer_, other.stack_buffer_, size_ + 1);
        buffer_ = stack_buffer_;
      } else {
        buffer_ = heap_buffer_;
      }
      // Leave moved-from object in valid empty state
      other.stack_buffer_[0] = '\0';
      other.buffer_ = other.stack_buffer_;
      other.size_ = 0;
    }
    return *this;
  }

  // Delete copy operations
  SerializationBuffer(const SerializationBuffer &) = delete;
  SerializationBuffer &operator=(const SerializationBuffer &) = delete;

  /// Get null-terminated C string
  const char *c_str() const { return buffer_; }
  /// Get data pointer
  const char *data() const { return buffer_; }
  /// Get string length (excluding null terminator)
  size_t size() const { return size_; }

  /// Implicit conversion to std::string for backward compatibility
  /// WARNING: This allocates a new std::string on the heap. Prefer using
  /// c_str() or data()/size() directly when possible to avoid allocation.
  operator std::string() const { return std::string(buffer_, size_); }  // NOLINT(google-explicit-constructor)

 private:
  friend class JsonBuilder;  ///< Allows JsonBuilder::serialize() to call private methods

  /// Get writable buffer (for serialization)
  char *data_writable_() { return buffer_; }
  /// Set actual size after serialization (must not exceed allocated size)
  /// Also ensures null termination for c_str() safety
  void set_size_(size_t size) {
    size_ = size;
    buffer_[size] = '\0';
  }

  /// Reallocate to heap buffer with new size (for when stack buffer is too small)
  /// This invalidates any previous buffer content. Used by JsonBuilder::serialize().
  void reallocate_heap_(size_t size) {
    delete[] heap_buffer_;
    heap_buffer_ = new char[size + 1];
    buffer_ = heap_buffer_;
    size_ = size;
    buffer_[0] = '\0';
  }

  char stack_buffer_[STACK_SIZE];
  char *heap_buffer_{nullptr};
  char *buffer_;
  size_t size_;
};

#ifdef USE_PSRAM
// Build an allocator for the JSON Library using the RAMAllocator class
// This is only compiled when PSRAM is enabled
struct SpiRamAllocator : ArduinoJson::Allocator {
  void *allocate(size_t size) override {
    RAMAllocator<uint8_t> allocator;
    return allocator.allocate(size);
  }

  void deallocate(void *ptr) override {
    // ArduinoJson's Allocator interface doesn't provide the size parameter in deallocate.
    // RAMAllocator::deallocate() requires the size, which we don't have access to here.
    // RAMAllocator::deallocate implementation just calls free() regardless of whether
    // the memory was allocated with heap_caps_malloc or malloc.
    // This is safe because ESP-IDF's heap implementation internally tracks the memory region
    // and routes free() to the appropriate heap.
    free(ptr);  // NOLINT(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
  }

  void *reallocate(void *ptr, size_t new_size) override {
    RAMAllocator<uint8_t> allocator;
    return allocator.reallocate(static_cast<uint8_t *>(ptr), new_size);
  }
};
#endif

/// Callback function typedef for parsing JsonObjects.
using json_parse_t = std::function<bool(JsonObject)>;

/// Callback function typedef for building JsonObjects.
using json_build_t = std::function<void(JsonObject)>;

/// Non-owning reference to a JSON build callable, valid only for the call it is passed to. Lets one
/// out-of-line body run any callable without a std::function, which allocates for captures over 8 bytes.
struct JsonBuildRef {
  void (*fn)(void *ctx, JsonObject root);
  void *ctx;
  void operator()(JsonObject root) const { this->fn(this->ctx, root); }
};

/// A lambda or other callable object that can be called as passed. Anything else (function names and
/// pointers, a const mutable lambda) goes through the json_build_t overloads.
template<typename F>
concept JsonBuildCallable =
    std::is_class_v<std::remove_cvref_t<F>> && std::is_invocable_v<std::remove_reference_t<F> &, JsonObject>;

/// Wrap `f` without copying it; `f` must outlive the returned reference.
template<typename F> JsonBuildRef json_build_ref(F &f) {
  return {[](void *ctx, JsonObject root) { (*static_cast<F *>(ctx))(std::move(root)); },
          const_cast<void *>(static_cast<const void *>(std::addressof(f)))};
}

/// Build a JSON string with the provided json build function.
/// Returns SerializationBuffer for stack-first allocation; implicitly converts to std::string.
SerializationBuffer<> build_json(JsonBuildRef f);
/// Build a JSON string from a JsonBuildCallable; it is not copied, so its captures never allocate.
template<JsonBuildCallable F> SerializationBuffer<> build_json(F &&f) { return build_json(json_build_ref(f)); }
inline SerializationBuffer<> build_json(const json_build_t &f) { return build_json(json_build_ref(f)); }

/// Non-owning reference to a JSON parse callable, valid only for the call it is passed to; the parse
/// counterpart of JsonBuildRef.
struct JsonParseRef {
  bool (*fn)(void *ctx, JsonObject root);
  void *ctx;
  bool operator()(JsonObject root) const { return this->fn(this->ctx, root); }
};

/// A lambda or other callable object returning bool that can be called as passed. Anything else goes
/// through the json_parse_t overloads.
template<typename F>
concept JsonParseCallable = std::is_class_v<std::remove_cvref_t<F>> &&
                            std::is_invocable_r_v<bool, std::remove_reference_t<F> &, JsonObject>;

/// Wrap `f` without copying it; `f` must outlive the returned reference.
template<typename F> JsonParseRef json_parse_ref(F &f) {
  return {[](void *ctx, JsonObject root) -> bool { return (*static_cast<F *>(ctx))(std::move(root)); },
          const_cast<void *>(static_cast<const void *>(std::addressof(f)))};
}

/// Parse JSON from raw bytes and run the provided json parse function if it's valid.
bool parse_json(const uint8_t *data, size_t len, JsonParseRef f);
/// Parse from a JsonParseCallable; it is not copied, so its captures never allocate.
template<JsonParseCallable F> bool parse_json(const uint8_t *data, size_t len, F &&f) {
  return parse_json(data, len, json_parse_ref(f));
}
inline bool parse_json(const uint8_t *data, size_t len, const json_parse_t &f) {
  return parse_json(data, len, json_parse_ref(f));
}
/// Parse a JSON string and run the provided json parse function if it's valid.
template<JsonParseCallable F> bool parse_json(const std::string &data, F &&f) {
  return parse_json(reinterpret_cast<const uint8_t *>(data.c_str()), data.size(), json_parse_ref(f));
}
inline bool parse_json(const std::string &data, const json_parse_t &f) {
  return parse_json(reinterpret_cast<const uint8_t *>(data.c_str()), data.size(), json_parse_ref(f));
}

/// Parse a JSON string and return the root JsonDocument (or an unbound object on error)
JsonDocument parse_json(const uint8_t *data, size_t len);
/// Parse a JSON string and return the root JsonDocument (or an unbound object on error)
inline JsonDocument parse_json(const std::string &data) {
  return parse_json(reinterpret_cast<const uint8_t *>(data.c_str()), data.size());
}

/// The allocator a JsonBuilder uses by default (PSRAM first when available)
ArduinoJson::Allocator *heap_json_allocator();

#ifdef USE_JSON_ARENA
/// Size of one ArduinoJson slot pool, the first allocation every document makes (1 KB on 32 bit targets)
constexpr size_t JSON_POOL_BYTES = ARDUINOJSON_POOL_CAPACITY * sizeof(ArduinoJson::detail::VariantData);
/// One pool plus room for copied string nodes; a 40 option select with linked options fits
constexpr size_t JSON_ARENA_SIZE = JSON_POOL_BYTES + 1152;
static_assert(sizeof(void *) != 4 || JSON_ARENA_SIZE == 2176, "the arena was sized for a 1 KB pool");

/// Bump allocator over a fixed buffer for a document built and serialized in one scope. What the
/// buffer cannot hold goes to the heap allocator; nothing is freed until the arena goes away.
template<size_t N> class JsonArena final : public ArduinoJson::Allocator {
 public:
  // Takes what the buffer cannot hold
  explicit JsonArena(ArduinoJson::Allocator *fallback = heap_json_allocator()) : fallback_(fallback) {}
  // The document points into buf_
  JsonArena(const JsonArena &) = delete;
  JsonArena &operator=(const JsonArena &) = delete;

  void *allocate(size_t size) override {
    if (size > N) {
      return this->fallback_->allocate(size);  // also keeps the rounding below from wrapping
    }
    size = (size + ALIGN - 1) & ~(ALIGN - 1);
    if (size > N - this->used_) {
      return this->fallback_->allocate(size);
    }
    this->last_ = this->used_;
    this->used_ += size;
    return this->buf_ + this->last_;
  }
  void deallocate(void *ptr) override {
    if (!this->owns_(ptr)) {
      this->fallback_->deallocate(ptr);
    }
  }
  void *reallocate(void *ptr, size_t new_size) override {
    if (!this->owns_(ptr)) {
      return this->fallback_->reallocate(ptr, new_size);
    }
    const size_t off = static_cast<uint8_t *>(ptr) - this->buf_;
    const size_t size = new_size > N ? N + ALIGN : (new_size + ALIGN - 1) & ~(ALIGN - 1);
    const bool newest = off == this->last_;
    if (newest && size <= N - off) {
      this->used_ = off + size;  // the newest block grows or shrinks in place
      return ptr;
    }
    // An older block's size is unknown; copying to the end of the buffer stays in bounds
    const size_t old_size = newest ? this->used_ - off : N - off;
    void *moved = this->fallback_->allocate(new_size);
    if (moved == nullptr) {
      return nullptr;  // the caller keeps ptr, so its arena space stays reserved
    }
    std::memcpy(moved, ptr, std::min(new_size, old_size));
    if (newest) {
      this->used_ = off;  // it moved to the heap, so its arena space is free again
    }
    return moved;
  }
  /// Bytes of the buffer handed out so far
  size_t used() const { return this->used_; }

 private:
  static constexpr size_t ALIGN = alignof(std::max_align_t);
  bool owns_(const void *ptr) const { return ptr >= this->buf_ && ptr < this->buf_ + N; }
  ArduinoJson::Allocator *fallback_;
  alignas(ALIGN) uint8_t buf_[N];
  size_t used_{0};
  size_t last_{0};
};
#endif  // USE_JSON_ARENA

/// Builder class for creating JSON documents without lambdas
class JsonBuilder {
 public:
  // Out of line: inlining the JsonDocument constructor duplicates it at every call site
  JsonBuilder();
#ifdef USE_JSON_ARENA
  // The builder must not outlive the allocator
  explicit JsonBuilder(ArduinoJson::Allocator *allocator);
#endif

  JsonObject root() {
    if (!root_created_) {
      root_ = doc_.to<JsonObject>();
      root_created_ = true;
    }
    return root_;
  }

  /// Serialize into a caller owned buffer. Returns the length; cap or more means it did not fit
  /// and buf holds a truncated, unterminated copy. An overflowed document serializes as "{}".
  size_t serialize_to(char *buf, size_t cap);

  /// Serialize the JSON document to a SerializationBuffer (stack-first allocation)
  /// Uses 512-byte stack buffer by default, falls back to heap for larger JSON
  SerializationBuffer<> serialize();

 private:
  JsonDocument doc_;
  JsonObject root_;
  bool root_created_{false};
};

}  // namespace esphome::json
