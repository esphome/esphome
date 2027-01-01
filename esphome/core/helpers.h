#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <numeric>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <concepts>
#include <strings.h>

#include "esphome/core/optional.h"
#include "esphome/core/parse_float.h"
#include "esphome/core/time_conversion.h"

#ifdef USE_ESP8266
#include <Esp.h>
#include <core_esp8266_features.h>  // xt_rsil, xt_wsr_ps
#include <pgmspace.h>
#endif

#ifdef USE_RP2
#include <Arduino.h>
#endif

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#endif

#ifdef USE_LIBRETINY
// From FlashDB, which LibreTiny always links; the full flashdb.h pulls in its storage layer
extern "C" uint32_t fdb_calc_crc32(uint32_t crc, const void *buf, size_t size);
#endif

#if defined(USE_ESP32)
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#elif defined(USE_LIBRETINY)
#include <FreeRTOS.h>
#include <semphr.h>
#endif

#ifdef USE_HOST
#include <mutex>
#endif

#define HOT __attribute__((hot))
#define ESPDEPRECATED(msg, when) __attribute__((deprecated(msg)))
#define ESPHOME_ALWAYS_INLINE __attribute__((always_inline))
#define PACKED __attribute__((packed))

/// Declares the `<name>_publisher_` function pointer and `set_<name>_publisher()` that a cg.HubFunction named
/// `<name>` fills; the pointer stays nullptr when no child added an item, so check it before calling.
/// Use it in a public section: it ends on `public:`. A hub that exists only once can use `direct=` instead.
#define HUB_PUBLISHER(name, ...) HUB_PUBLISHER_RETURNING(void, name, __VA_ARGS__)
/// HUB_PUBLISHER for a cg.HubFunction that returns `ret` (bool: whether any item was true).
#define HUB_PUBLISHER_RETURNING(ret, name, ...) \
 protected: \
  ret (*name##_publisher_)(__VA_ARGS__){nullptr}; \
\
 public: \
  void set_##name##_publisher(ret (*publisher)(__VA_ARGS__)) { this->name##_publisher_ = publisher; }

namespace esphome {

// Forward declaration to avoid circular dependency with string_ref.h
class StringRef;

/// @name STL backports
///@{

// Keep "using" even after the removal of our backports, to avoid breaking existing code.
using std::to_string;
using std::is_trivially_copyable;
using std::make_unique;
using std::enable_if_t;
using std::clamp;
using std::is_invocable;
#if __cpp_lib_bit_cast >= 201806
using std::bit_cast;
#else
/// Convert data between types, without aliasing issues or undefined behaviour.
/// Forced inline: GCC 10 for ESP8266 otherwise emits it out of line at -Os.
template<
    typename To, typename From,
    enable_if_t<sizeof(To) == sizeof(From) && is_trivially_copyable<From>::value && is_trivially_copyable<To>::value,
                int> = 0>
ESPHOME_ALWAYS_INLINE inline To bit_cast(const From &src) {
  To dst;
  __builtin_memcpy(&dst, &src, sizeof(To));
  return dst;
}
#endif

// clang-format off
inline float lerp(float completion, float start, float end) = delete;  // Please use std::lerp. Notice that it has different order on arguments!
// clang-format on

// std::byteswap from C++23
template<typename T> constexpr T byteswap(T n) {
  T m;
  for (size_t i = 0; i < sizeof(T); i++)
    reinterpret_cast<uint8_t *>(&m)[i] = reinterpret_cast<uint8_t *>(&n)[sizeof(T) - 1 - i];
  return m;
}
template<> constexpr uint8_t byteswap(uint8_t n) { return n; }
#ifdef USE_LIBRETINY
// LibreTiny's Beken framework redefines __builtin_bswap functions as non-constexpr
template<> inline uint16_t byteswap(uint16_t n) { return __builtin_bswap16(n); }
template<> inline uint32_t byteswap(uint32_t n) { return __builtin_bswap32(n); }
template<> inline uint64_t byteswap(uint64_t n) { return __builtin_bswap64(n); }
template<> inline int8_t byteswap(int8_t n) { return n; }
template<> inline int16_t byteswap(int16_t n) { return __builtin_bswap16(n); }
template<> inline int32_t byteswap(int32_t n) { return __builtin_bswap32(n); }
template<> inline int64_t byteswap(int64_t n) { return __builtin_bswap64(n); }
#else
template<> constexpr uint16_t byteswap(uint16_t n) { return __builtin_bswap16(n); }
template<> constexpr uint32_t byteswap(uint32_t n) { return __builtin_bswap32(n); }
template<> constexpr uint64_t byteswap(uint64_t n) { return __builtin_bswap64(n); }
template<> constexpr int8_t byteswap(int8_t n) { return n; }
template<> constexpr int16_t byteswap(int16_t n) { return __builtin_bswap16(n); }
template<> constexpr int32_t byteswap(int32_t n) { return __builtin_bswap32(n); }
template<> constexpr int64_t byteswap(int64_t n) { return __builtin_bswap64(n); }
#endif

///@}

/// @name Container utilities
///@{

/// Read-only view of bytes in a buffer owned elsewhere, valid only until that buffer is written again.
/// Converts to std::vector, so lambdas written for a std::vector argument keep working.
class ByteView : public std::span<const uint8_t> {
 public:
  using std::span<const uint8_t>::span;
  operator std::vector<uint8_t>() const { return {this->begin(), this->end()}; }  // NOLINT(google-explicit-constructor)
  // std::vector's own operator== is a template, so the conversion above is not tried for it
  bool operator==(const std::vector<uint8_t> &rhs) const {
    return std::equal(this->begin(), this->end(), rhs.begin(), rhs.end());
  }
};

/// Lightweight read-only view over a const array stored in RODATA (will typically be in flash memory).
/// Iterators are raw pointers like FixedVector. With Owning = true it can also hold a heap copy it
/// owns (see the specialization below); the default view never frees and has no extra cost.
template<typename T, bool Owning = false> class ConstVector {
 public:
  using value_type = T;

  constexpr ConstVector() = default;
  constexpr ConstVector(const T *data, size_t size) : data_(data), size_(size) {}

  const T *begin() const { return this->data_; }
  const T *end() const { return this->data_ + this->size_; }
  const T *data() const { return this->data_; }
  constexpr size_t size() const { return this->size_; }
  constexpr bool empty() const { return this->size_ == 0; }
  const constexpr T &operator[](size_t i) const { return this->data_[i]; }
  const T &at(size_t i) const { return this->data_[i]; }

 protected:
  const T *data_{nullptr};
  size_t size_{0};
};

/// Owning variant: a codegen table that outlives it, or a heap copy of a runtime list it owns.
/// Ownership is the top bit of the size; it is not copyable, so a copy can never outlive the owner.
/// Elements must be whole words: on ESP8266, iterating or indexing a codegen table reads them straight from flash.
template<typename T> class ConstVector<T, true> {
  static_assert(std::is_trivially_copyable_v<T> && sizeof(T) % sizeof(uint32_t) == 0,
                "ConstVector elements must be whole words so ESP8266 can index them in flash");

 public:
  using value_type = T;

  constexpr ConstVector() = default;
  constexpr ConstVector(const T *data, size_t size) : data_(data), size_(size) {}
  ConstVector(const ConstVector &) = delete;
  ConstVector &operator=(const ConstVector &) = delete;
  ~ConstVector() { this->release_(); }

  const T *begin() const { return this->data_; }
  const T *end() const { return this->data_ + this->size(); }
  const T *data() const { return this->data_; }
  size_t size() const { return this->size_ & ~OWNED_BIT; }
  bool empty() const { return this->size() == 0; }
  const T &operator[](size_t index) const { return this->data_[index]; }
  const T &at(size_t index) const { return this->data_[index]; }

  /// Codegen only: call before any runtime copy; it does not free a previous owned copy
  /// (generated setup() runs before any lambda or automation can call set_options).
  void assign_static(const T *data, size_t size) {
    this->data_ = data;
    this->size_ = size;
  }
  /// Appends count elements into one new heap array this owns; the current list and extra may be codegen tables in
  /// flash.
  void append_copy(const T *extra, size_t count) { this->merge_copy_(this->data_, this->size(), extra, count); }
  /// Like append_copy(), with extra placed in front of the current list.
  void prepend_copy(const T *extra, size_t count) { this->merge_copy_(extra, count, this->data_, this->size()); }
  /// Copies the list into a heap array this owns, freeing a previous owned copy.
  void assign_copy(const T *data, size_t size) { this->merge_copy_(data, size, nullptr, 0); }

 protected:
  static constexpr size_t OWNED_BIT = size_t{1} << (sizeof(size_t) * 8 - 1);

  void release_() {
    if (this->size_ & OWNED_BIT)
      delete[] this->data_;  // NOLINT(cppcoreguidelines-owning-memory)
  }
  void merge_copy_(const T *first, size_t first_count, const T *second, size_t second_count) {
    auto *table = new T[first_count + second_count];  // NOLINT(cppcoreguidelines-owning-memory)
    copy_items(first, first_count, table);
    copy_items(second, second_count, table + first_count);
    this->release_();  // after the copies: first or second may be the current list
    this->data_ = table;
    this->size_ = (first_count + second_count) | OWNED_BIT;
  }
  // ESP8266: the source may be a table in flash
  static void copy_items(const T *src, size_t count, T *dst) {
    if (count == 0)
      return;
#ifdef USE_ESP8266
    memcpy_P(dst, src, count * sizeof(T));
#else
    std::copy(src, src + count, dst);
#endif
  }

  const T *data_{nullptr};
  size_t size_{0};  // top bit set when data_ is an owned heap copy
};
static_assert(sizeof(ConstVector<const char *, true>) == 2 * sizeof(void *),
              "ConstVector must stay a pointer and a size");

/// Small buffer optimization - stores data inline when small, heap-allocates for large data
/// This avoids heap fragmentation for common small allocations while supporting arbitrary sizes.
/// Memory management is encapsulated - callers just use set() and data().
template<size_t InlineSize = 8> class SmallInlineBuffer {
 public:
  SmallInlineBuffer() = default;
  ~SmallInlineBuffer() {
    if (!this->is_inline_())
      delete[] this->heap_;
  }

  // Move constructor
  SmallInlineBuffer(SmallInlineBuffer &&other) noexcept : len_(other.len_) {
    if (other.is_inline_()) {
      memcpy(this->inline_, other.inline_, this->len_);
    } else {
      this->heap_ = other.heap_;
      other.heap_ = nullptr;
    }
    other.len_ = 0;
  }

  // Move assignment
  SmallInlineBuffer &operator=(SmallInlineBuffer &&other) noexcept {
    if (this != &other) {
      if (!this->is_inline_())
        delete[] this->heap_;
      this->len_ = other.len_;
      if (other.is_inline_()) {
        memcpy(this->inline_, other.inline_, this->len_);
      } else {
        this->heap_ = other.heap_;
        other.heap_ = nullptr;
      }
      other.len_ = 0;
    }
    return *this;
  }

  // Disable copy (would need deep copy of heap data)
  SmallInlineBuffer(const SmallInlineBuffer &) = delete;
  SmallInlineBuffer &operator=(const SmallInlineBuffer &) = delete;

  bool empty() const { return this->len_ == 0; }

  // Conversion to std::span for compatibility with span-based APIs
  operator std::span<const uint8_t>() const { return std::span<const uint8_t>(this->data(), this->len_); }

  /// Resize to `size` bytes of (uninitialized) storage and return a writable pointer to fill.
  /// Allocates heap only when `size` exceeds the inline capacity. Use this when the contents are
  /// built in place (e.g. assembling a frame and appending a checksum) to avoid a staging copy.
  uint8_t *init(size_t size) {
    // Free existing heap allocation if switching from heap to inline or different heap size
    if (!this->is_inline_() && (size <= InlineSize || size != this->len_)) {
      delete[] this->heap_;
      this->heap_ = nullptr;  // Defensive: prevent use-after-free if logic changes
    }
    // Allocate new heap buffer if needed
    if (size > InlineSize && (this->is_inline_() || size != this->len_)) {
      this->heap_ = new uint8_t[size];  // NOLINT(cppcoreguidelines-owning-memory)
    }
    this->len_ = size;
    return this->data();
  }

  /// Set buffer contents, allocating heap if needed
  void set(const uint8_t *src, size_t size) { memcpy(this->init(size), src, size); }

  uint8_t *data() { return this->is_inline_() ? this->inline_ : this->heap_; }
  const uint8_t *data() const { return this->is_inline_() ? this->inline_ : this->heap_; }
  size_t size() const { return this->len_; }

 protected:
  bool is_inline_() const { return this->len_ <= InlineSize; }

  size_t len_{0};
  union {
    uint8_t inline_[InlineSize]{};  // Zero-init ensures clean initial state
    uint8_t *heap_;
  };
};

/// Minimal static vector - saves memory by avoiding std::vector overhead
template<typename T, size_t N> class StaticVector {
 public:
  using value_type = T;
  using iterator = typename std::array<T, N>::iterator;
  using const_iterator = typename std::array<T, N>::const_iterator;
  using reverse_iterator = std::reverse_iterator<iterator>;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;

 private:
  std::array<T, N> data_;  // intentionally not value-initialized to avoid memset
  size_t count_{0};

 public:
  // User provided, not "= default": otherwise `StaticVector<...> x_{}` members
  // value-initialize and memset data_, defeating the comment above.
  constexpr StaticVector() noexcept {}

  // Iterator range constructor
  template<typename InputIt> StaticVector(InputIt first, InputIt last) {
    while (first != last && count_ < N) {
      data_[count_++] = *first++;
    }
  }

  // Initializer list constructor
  StaticVector(std::initializer_list<T> init) {
    for (const auto &val : init) {
      if (count_ >= N)
        break;
      data_[count_++] = val;
    }
  }

  // Converting constructor from a smaller StaticVector of the same element type
  template<size_t M> StaticVector(const StaticVector<T, M> &other) : StaticVector(other.begin(), other.end()) {
    static_assert(M <= N, "Source StaticVector cannot be larger than the destination");
  }

  // Minimal vector-compatible interface - only what we actually use
  void push_back(const T &value) {
    if (count_ < N) {
      data_[count_++] = value;
    }
  }

  // Clear all elements
  void clear() { count_ = 0; }
  // Set the element count, capped at N. Elements are neither initialized when growing nor destroyed when
  // shrinking; release owning elements before shrinking past them.
  void resize(size_t n) { count_ = n < N ? n : N; }

  // Assign from iterator range
  template<typename InputIt> void assign(InputIt first, InputIt last) {
    count_ = 0;
    while (first != last && count_ < N) {
      data_[count_++] = *first++;
    }
  }

  // Return reference to next element and increment count (with bounds checking)
  T &emplace_next() {
    if (count_ >= N) {
      // Should never happen with proper size calculation
      // Return reference to last element to avoid crash
      return data_[N - 1];
    }
    return data_[count_++];
  }

  size_t size() const { return count_; }
  static constexpr size_t capacity() { return N; }
  bool empty() const { return count_ == 0; }

  // Direct access to underlying data
  T *data() { return data_.data(); }
  const T *data() const { return data_.data(); }

  T &operator[](size_t i) { return data_[i]; }
  const T &operator[](size_t i) const { return data_[i]; }

  // For range-based for loops
  iterator begin() { return data_.begin(); }
  iterator end() { return data_.begin() + count_; }
  const_iterator begin() const { return data_.begin(); }
  const_iterator end() const { return data_.begin() + count_; }

  // Reverse iterators
  reverse_iterator rbegin() { return reverse_iterator(end()); }
  reverse_iterator rend() { return reverse_iterator(begin()); }
  const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
  const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }

  // Conversion to std::span for compatibility with span-based APIs
  operator std::span<T>() { return std::span<T>(data_.data(), count_); }
  operator std::span<const T>() const { return std::span<const T>(data_.data(), count_); }
};

/// Always-empty `StaticVector` stand-in; takes no space as a `[[no_unique_address]]` member.
template<typename T> class EmptyList {
 public:
  static constexpr T *begin() { return nullptr; }
  static constexpr T *end() { return nullptr; }
  static constexpr size_t size() { return 0; }
  static constexpr bool empty() { return true; }
  [[noreturn]] T &operator[](size_t /*i*/) const { __builtin_trap(); }
  void push_back(const T & /*value*/) {}
};

/// `StaticVector<T, N>`, or `EmptyList<T>` when `N` is 0.
template<typename T, size_t N> using SlotList = std::conditional_t<N == 0, EmptyList<T>, StaticVector<T, N>>;

/// Put before a hand-written register method; it does not compile when `count` is 0.
#define SLOT_LIST_REQUIRES(count) \
  template<size_t SLOT_LIST_COUNT = (count)> \
    requires(SLOT_LIST_COUNT > 0)

/// Declare a `SlotList<type *, count>` member and a `register_fn(type *)` that appends to it.
/// Use it in a public section; it ends on `public:`.
#define SLOT_LIST(type, member, register_fn, count) \
 protected: \
  [[no_unique_address]] SlotList<type *, count> member; /* NOLINT(bugprone-macro-parentheses) */ \
\
 public: \
  SLOT_LIST_REQUIRES(count) \
  void register_fn(type *item) { /* NOLINT(bugprone-macro-parentheses) */ this->member.push_back(item); }

/// Fixed-size circular buffer with FIFO semantics and iteration support.
///
/// A tiny ring buffer that avoids dynamic allocations from std::deque/std::queue
/// (which can be wasteful on MCUs), while supporting iteration over queued elements.
///
/// Not thread-safe. All access (push/pop/iteration) must occur from a single
/// context, or the caller must provide external synchronization.
template<typename T, size_t N> class StaticRingBuffer {
  using index_type = std::conditional_t<(N <= std::numeric_limits<uint8_t>::max()), uint8_t, uint16_t>;

 public:
  class Iterator {
   public:
    Iterator(StaticRingBuffer *buf, index_type pos) : buf_(buf), pos_(pos) {}
    T &operator*() { return buf_->data_[(buf_->head_ + pos_) % N]; }
    Iterator &operator++() {
      ++pos_;
      return *this;
    }
    bool operator!=(const Iterator &other) const { return pos_ != other.pos_; }

   private:
    StaticRingBuffer *buf_;
    index_type pos_;
  };

  class ConstIterator {
   public:
    ConstIterator(const StaticRingBuffer *buf, index_type pos) : buf_(buf), pos_(pos) {}
    const T &operator*() const { return buf_->data_[(buf_->head_ + pos_) % N]; }
    ConstIterator &operator++() {
      ++pos_;
      return *this;
    }
    bool operator!=(const ConstIterator &other) const { return pos_ != other.pos_; }

   private:
    const StaticRingBuffer *buf_;
    index_type pos_;
  };

  bool push(const T &value) {
    if (this->count_ >= N) {
      return false;
    }
    this->data_[this->tail_] = value;
    this->tail_ = (this->tail_ + 1) % N;
    ++this->count_;
    return true;
  }

  /// Insert `value` so it is popped next; returns false when full.
  bool push_front(const T &value) {
    if (this->count_ >= N) {
      return false;
    }
    this->head_ = (this->head_ + N - 1) % N;
    this->data_[this->head_] = value;
    ++this->count_;
    return true;
  }

  void pop() {
    if (this->count_ > 0) {
      this->head_ = (this->head_ + 1) % N;
      --this->count_;
    }
  }

  /// Push up to `len` values without overwriting. Returns how many fit.
  size_t push(const T *data, size_t len) {
    static_assert(std::is_trivially_copyable<T>::value, "bulk push copies with memcpy");
    len = std::min<size_t>(len, this->free_space());
    const size_t first = std::min<size_t>(len, N - this->tail_);
    std::memcpy(this->data_ + this->tail_, data, first * sizeof(T));
    if (len > first)
      std::memcpy(this->data_, data + first, (len - first) * sizeof(T));
    // Below 2 * N, so one subtraction wraps it; % N is a library call without a hardware divider
    const size_t tail = this->tail_ + len;
    this->tail_ = tail >= N ? tail - N : tail;
    this->count_ += len;
    return len;
  }

  /// Move up to `len` of the oldest values into `out`. Returns how many were copied.
  size_t pop(T *out, size_t len) {
    static_assert(std::is_trivially_copyable<T>::value, "bulk pop copies with memcpy");
    len = std::min<size_t>(len, this->count_);
    const size_t first = std::min<size_t>(len, N - this->head_);
    std::memcpy(out, this->data_ + this->head_, first * sizeof(T));
    if (len > first)
      std::memcpy(out + first, this->data_, (len - first) * sizeof(T));
    const size_t head = this->head_ + len;
    this->head_ = head >= N ? head - N : head;
    this->count_ -= len;
    return len;
  }

  T &front() { return this->data_[this->head_]; }
  const T &front() const { return this->data_[this->head_]; }
  index_type size() const { return this->count_; }
  bool empty() const { return this->count_ == 0; }
  index_type free_space() const { return N - this->count_; }

  /// Clear all elements (reset to empty)
  void clear() {
    this->head_ = 0;
    this->tail_ = 0;
    this->count_ = 0;
  }

  Iterator begin() { return Iterator(this, 0); }
  Iterator end() { return Iterator(this, this->count_); }
  ConstIterator begin() const { return ConstIterator(this, 0); }
  ConstIterator end() const { return ConstIterator(this, this->count_); }

 protected:
  T data_[N];
  index_type head_{0};
  index_type tail_{0};
  index_type count_{0};
};

/// Fixed-capacity circular buffer - allocates once at runtime, never reallocates.
/// Runtime-sized equivalent of StaticRingBuffer - use when capacity is only known at initialization.
/// Supports FIFO push/pop and iteration over queued elements.
/// Not thread-safe.
template<typename T, size_t MAX_CAPACITY = std::numeric_limits<uint16_t>::max()> class FixedRingBuffer {
  using index_type = std::conditional_t<
      (MAX_CAPACITY <= std::numeric_limits<uint8_t>::max()), uint8_t,
      std::conditional_t<(MAX_CAPACITY <= std::numeric_limits<uint16_t>::max()), uint16_t, uint32_t>>;

 public:
  /// Walks the elements oldest first. It keeps a pointer to the current element and wraps it only when it runs
  /// past the end of the storage, so reading an element does not reload the buffer's fields.
  template<typename B, typename V> class IteratorImpl {
   public:
    ESPHOME_ALWAYS_INLINE IteratorImpl(B *buf, index_type pos)
        : ptr_(buf->data_ + buf->wrap_(static_cast<size_t>(buf->head_) + pos)),
          data_(buf->data_),
          data_end_(buf->data_ + buf->capacity_),
          pos_(pos) {}
    ESPHOME_ALWAYS_INLINE V &operator*() const { return *this->ptr_; }
    ESPHOME_ALWAYS_INLINE IteratorImpl &operator++() {
      ++this->pos_;
      if (++this->ptr_ == this->data_end_)
        this->ptr_ = this->data_;
      return *this;
    }
    // Compares positions, not pointers: when the buffer is full, begin() and end() point at the same element
    ESPHOME_ALWAYS_INLINE bool operator!=(const IteratorImpl &other) const { return this->pos_ != other.pos_; }

   private:
    V *ptr_;
    V *data_;
    V *data_end_;
    index_type pos_;
  };

  using Iterator = IteratorImpl<FixedRingBuffer, T>;
  using ConstIterator = IteratorImpl<const FixedRingBuffer, const T>;

  FixedRingBuffer() = default;
  ~FixedRingBuffer() {
    if constexpr (std::is_trivially_copyable<T>::value && std::is_trivially_default_constructible<T>::value) {
      ::operator delete(this->data_);
    } else {
      delete[] this->data_;
    }
  }

  // Disable copy
  FixedRingBuffer(const FixedRingBuffer &) = delete;
  FixedRingBuffer &operator=(const FixedRingBuffer &) = delete;

  /// Allocate capacity - can only be called once
  void init(index_type capacity) {
    if constexpr (std::is_trivially_copyable<T>::value && std::is_trivially_default_constructible<T>::value) {
      // Raw allocation without initialization (elements are written before read)
      // NOLINTNEXTLINE(bugprone-sizeof-expression)
      this->data_ = static_cast<T *>(::operator new(capacity * sizeof(T)));
    } else {
      this->data_ = new T[capacity];
    }
    this->capacity_ = capacity;
  }

  /// Push a value. Returns false if full.
  bool push(const T &value) {
    if (this->count_ >= this->capacity_)
      return false;
    this->data_[this->tail_] = value;
    this->tail_ = this->wrap_(static_cast<size_t>(this->tail_) + 1);
    ++this->count_;
    return true;
  }

  /// Push a value, overwriting the oldest if full.
  void push_overwrite(const T &value) {
    this->data_[this->tail_] = value;
    this->tail_ = this->wrap_(static_cast<size_t>(this->tail_) + 1);
    if (this->count_ >= this->capacity_) {
      // Buffer full - advance head to drop oldest, count stays at capacity
      this->head_ = this->tail_;
    } else {
      ++this->count_;
    }
  }

  /// Push up to `len` values without overwriting. Returns how many fit.
  size_t push(const T *data, size_t len) {
    static_assert(std::is_trivially_copyable<T>::value, "bulk push copies with memcpy");
    len = std::min<size_t>(len, this->free_space());
    if (len == 0)
      return 0;  // data_ may be null, and memcpy with a null pointer is undefined even for 0 bytes
    const size_t first = std::min<size_t>(len, this->capacity_ - this->tail_);
    std::memcpy(this->data_ + this->tail_, data, first * sizeof(T));
    std::memcpy(this->data_, data + first, (len - first) * sizeof(T));
    this->tail_ = this->wrap_(static_cast<size_t>(this->tail_) + len);
    this->count_ += len;
    return len;
  }

  /// Remove the oldest element.
  void pop() {
    if (this->count_ > 0) {
      this->head_ = this->wrap_(static_cast<size_t>(this->head_) + 1);
      --this->count_;
    }
  }

  /// Move up to `len` of the oldest values into `out`. Returns how many were copied.
  size_t pop(T *out, size_t len) {
    static_assert(std::is_trivially_copyable<T>::value, "bulk pop copies with memcpy");
    len = std::min<size_t>(len, this->count_);
    if (len == 0)
      return 0;
    const size_t first = std::min<size_t>(len, this->capacity_ - this->head_);
    std::memcpy(out, this->data_ + this->head_, first * sizeof(T));
    std::memcpy(out + first, this->data_, (len - first) * sizeof(T));
    this->head_ = this->wrap_(static_cast<size_t>(this->head_) + len);
    this->count_ -= len;
    return len;
  }

  T &front() { return this->data_[this->head_]; }
  const T &front() const { return this->data_[this->head_]; }
  index_type size() const { return this->count_; }
  bool empty() const { return this->count_ == 0; }
  index_type capacity() const { return this->capacity_; }
  index_type free_space() const { return this->capacity_ - this->count_; }
  bool full() const { return this->count_ == this->capacity_; }

  /// Clear all elements (reset to empty, keep capacity)
  void clear() {
    this->head_ = 0;
    this->tail_ = 0;
    this->count_ = 0;
  }

  ESPHOME_ALWAYS_INLINE Iterator begin() { return Iterator(this, 0); }
  ESPHOME_ALWAYS_INLINE Iterator end() { return Iterator(this, this->count_); }
  ESPHOME_ALWAYS_INLINE ConstIterator begin() const { return ConstIterator(this, 0); }
  ESPHOME_ALWAYS_INLINE ConstIterator end() const { return ConstIterator(this, this->count_); }

  /// The element `pos` places after the oldest one; the sum is widened so a small index type cannot truncate it
  const T &operator[](index_type pos) const { return this->data_[this->wrap_(static_cast<size_t>(this->head_) + pos)]; }

 protected:
  /// Fold an index below 2 * capacity back into the buffer
  index_type wrap_(size_t index) const { return index >= this->capacity_ ? index - this->capacity_ : index; }

  T *data_{nullptr};
  index_type head_{0};
  index_type tail_{0};
  index_type count_{0};
  index_type capacity_{0};
};

/// Initialize a std::array from an initializer_list. Uses memcpy for trivially copyable types (optimal codegen),
/// falls back to element-wise copy for non-trivially copyable types (e.g. TemplatableValue).
/// N is always set by code generation — the caller is responsible for ensuring src.size() == N.
/// The debug assert is a safety net for development, not a runtime check.
template<typename T, size_t N> inline void init_array_from(std::array<T, N> &dest, std::initializer_list<T> src) {
#ifdef ESPHOME_DEBUG
  assert(src.size() == N);
#endif
  if constexpr (std::is_trivially_copyable_v<T>) {
    __builtin_memcpy(dest.data(), src.begin(), N * sizeof(T));
  } else {
    size_t i = 0;
    for (const auto &v : src) {
      dest[i++] = v;
    }
  }
}

// Abort with a reason that reaches the panic output on ESP32. Elsewhere the literal is dropped
// before it can land in rodata, which is RAM on ESP8266
#ifdef USE_ESP32
#define ESPHOME_ABORT_WITH_REASON(reason) esp_system_abort(reason)
#else
#define ESPHOME_ABORT_WITH_REASON(reason) abort()
#endif

/// Fixed-capacity vector - sized once through init() or try_init(); push_back never reallocates
/// This avoids std::vector template overhead (_M_realloc_insert, _M_default_append)
/// when size is known at initialization but not at compile time
template<typename T> class FixedVector {
 private:
  T *data_{nullptr};
  size_t size_{0};
  size_t capacity_{0};

  // Helper to destroy all elements without freeing memory
  void destroy_elements_() {
    // Only call destructors for non-trivially destructible types
    if constexpr (!std::is_trivially_destructible<T>::value) {
      for (size_t i = 0; i < size_; i++) {
        data_[i].~T();
      }
    }
  }

  // Helper to destroy elements and free memory
  void cleanup_() {
    if (data_ != nullptr) {
      destroy_elements_();
      free(data_);  // NOLINT(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
    }
  }

  // Helper to reset pointers after cleanup
  void reset_() {
    data_ = nullptr;
    capacity_ = 0;
    size_ = 0;
  }

  // Helper to assign from initializer list (shared by constructor and assignment operator)
  void assign_from_initializer_list_(std::initializer_list<T> init_list) {
    init(init_list.size());
    size_t idx = 0;
    for (const auto &item : init_list) {
      new (data_ + idx) T(item);
      ++idx;
    }
    size_ = init_list.size();
  }

 public:
  FixedVector() = default;

  /// Constructor from initializer list - allocates exact size needed
  /// This enables brace initialization: FixedVector<int> v = {1, 2, 3};
  FixedVector(std::initializer_list<T> init_list) { assign_from_initializer_list_(init_list); }

  ~FixedVector() { cleanup_(); }

  // Disable copy operations (avoid accidental expensive copies)
  FixedVector(const FixedVector &) = delete;
  FixedVector &operator=(const FixedVector &) = delete;

  // Enable move semantics (allows use in move-only containers like std::vector)
  FixedVector(FixedVector &&other) noexcept : data_(other.data_), size_(other.size_), capacity_(other.capacity_) {
    other.reset_();
  }

  // Allow conversion to std::vector
  operator std::vector<T>() const { return {data_, data_ + size_}; }

  FixedVector &operator=(FixedVector &&other) noexcept {
    if (this != &other) {
      // Delete our current data
      cleanup_();
      // Take ownership of other's data
      data_ = other.data_;
      size_ = other.size_;
      capacity_ = other.capacity_;
      // Leave other in valid empty state
      other.reset_();
    }
    return *this;
  }

  /// Assignment from initializer list - avoids temporary and move overhead
  /// This enables: FixedVector<int> v; v = {1, 2, 3};
  FixedVector &operator=(std::initializer_list<T> init_list) {
    cleanup_();
    reset_();
    assign_from_initializer_list_(init_list);
    return *this;
  }

  // Allocate capacity - can be called multiple times to reinit
  // IMPORTANT: After calling init(), you MUST use push_back() to add elements.
  // Direct assignment via operator[] does NOT update the size counter.
  // Aborts on exhaustion; use try_init() to handle failure.
  void init(size_t n) {
    if (!try_init(n))
      ESPHOME_ABORT_WITH_REASON("FixedVector: out of memory");
  }

  // Same as init(), but returns false when memory is exhausted; the previous storage is freed either way
  bool try_init(size_t n) {
    cleanup_();
    reset_();
    if (n == 0)
      return true;
    if (n > SIZE_MAX / sizeof(T))
      return false;  // the byte count would wrap into a small block
    // sizeof(T) is correct here for any type T (value types, pointers, etc.)
    // NOLINTNEXTLINE(bugprone-sizeof-expression,cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
    data_ = static_cast<T *>(malloc(n * sizeof(T)));
    if (data_ == nullptr)
      return false;
    capacity_ = n;
    return true;
  }

  // Clear the vector (destroy all elements, reset size to 0, keep capacity)
  void clear() {
    destroy_elements_();
    size_ = 0;
  }

  // Release all memory (destroys elements and frees memory)
  void release() {
    cleanup_();
    reset_();
  }

  /// Add element without bounds checking
  /// Caller must ensure sufficient capacity was allocated via init()
  /// Silently ignores pushes beyond capacity (no exception or assertion)
  void push_back(const T &value) {
    if (size_ < capacity_) {
      // Use placement new to construct the object in pre-allocated memory
      new (&data_[size_]) T(value);
      size_++;
    }
  }

  /// Add element by move without bounds checking
  /// Caller must ensure sufficient capacity was allocated via init()
  /// Silently ignores pushes beyond capacity (no exception or assertion)
  void push_back(T &&value) {
    if (size_ < capacity_) {
      // Use placement new to move-construct the object in pre-allocated memory
      new (&data_[size_]) T(std::move(value));
      size_++;
    }
  }

  /// Emplace element without bounds checking - constructs in-place with arguments
  /// Caller must ensure sufficient capacity was allocated via init()
  /// Returns reference to the newly constructed element
  /// NOTE: Caller MUST ensure size_ < capacity_ before calling
  template<typename... Args> T &emplace_back(Args &&...args) {
    // Use placement new to construct the object in pre-allocated memory
    new (&data_[size_]) T(std::forward<Args>(args)...);
    size_++;
    return data_[size_ - 1];
  }

  /// Access first element (no bounds checking - matches std::vector behavior)
  /// Caller must ensure vector is not empty (size() > 0)
  T &front() { return data_[0]; }
  const T &front() const { return data_[0]; }

  /// Access last element (no bounds checking - matches std::vector behavior)
  /// Caller must ensure vector is not empty (size() > 0)
  T &back() { return data_[size_ - 1]; }
  const T &back() const { return data_[size_ - 1]; }

  /// Remove the last element in place (no reallocation, keeps capacity)
  /// Caller must ensure vector is not empty (size() > 0)
  void pop_back() {
    if constexpr (!std::is_trivially_destructible<T>::value) {
      data_[size_ - 1].~T();
    }
    size_--;
  }

  size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }
  size_t capacity() const { return capacity_; }
  bool full() const { return size_ == capacity_; }

  /// Access element without bounds checking (matches std::vector behavior)
  /// Caller must ensure index is valid (i < size())
  T &operator[](size_t i) { return data_[i]; }
  const T &operator[](size_t i) const { return data_[i]; }

  /// Access element with bounds checking (matches std::vector behavior)
  /// Note: No exception thrown on out of bounds - caller must ensure index is valid
  T &at(size_t i) { return data_[i]; }
  const T &at(size_t i) const { return data_[i]; }

  // Iterator support for range-based for loops
  T *begin() { return data_; }
  T *end() { return data_ + size_; }
  const T *begin() const { return data_; }
  const T *end() const { return data_ + size_; }
};

/// FixedVector over caller-owned raw storage (cg.static_storage): elements are destroyed, the storage is never freed.
template<typename T> class StaticFixedVector {
 public:
  StaticFixedVector() = default;
  ~StaticFixedVector() { this->clear(); }
  StaticFixedVector(const StaticFixedVector &) = delete;
  StaticFixedVector &operator=(const StaticFixedVector &) = delete;

  /// Called once by code generation, on an empty vector
  void init(std::span<T> storage) {
    this->data_ = storage.data();
    this->capacity_ = static_cast<uint16_t>(storage.size());
  }
  void clear() {
    if constexpr (!std::is_trivially_destructible_v<T>) {
      for (T &item : *this)
        item.~T();
    }
    this->size_ = 0;
  }

  /// Ignores pushes beyond the storage
  void push_back(const T &value) { this->emplace_back(value); }
  void push_back(T &&value) { this->emplace_back(std::move(value)); }
  /// The new element, or nullptr when full
  template<typename... Args> T *emplace_back(Args &&...args) {
    if (this->size_ >= this->capacity_)
      return nullptr;
    return new (&this->data_[this->size_++]) T(std::forward<Args>(args)...);
  }

  size_t size() const { return this->size_; }
  bool empty() const { return this->size_ == 0; }
  size_t capacity() const { return this->capacity_; }
  T &operator[](size_t i) { return this->data_[i]; }
  const T &operator[](size_t i) const { return this->data_[i]; }
  T *begin() { return this->data_; }
  T *end() { return this->data_ + this->size_; }
  const T *begin() const { return this->data_; }
  const T *end() const { return this->data_ + this->size_; }

 private:
  T *data_{nullptr};
  uint16_t capacity_{0};
  uint16_t size_{0};
};

/// @brief Helper class for efficient buffer allocation - uses stack for small sizes, heap for large
/// This is useful when most operations need a small buffer but occasionally need larger ones.
/// The stack buffer avoids heap allocation in the common case, while heap fallback handles edge cases.
/// @tparam STACK_SIZE Number of elements in the stack buffer
/// @tparam T Element type (default: uint8_t)
template<size_t STACK_SIZE, typename T = uint8_t> class SmallBufferWithHeapFallback {
 public:
  explicit SmallBufferWithHeapFallback(size_t size) {
    static_assert(std::is_trivially_default_constructible_v<T> && std::is_trivially_destructible_v<T>,
                  "the heap fallback leaves elements unconstructed");
    if (size <= STACK_SIZE) {
      this->buffer_ = this->stack_buffer_;
    } else {
      if (size <= SIZE_MAX / sizeof(T)) {
        // NOLINTNEXTLINE(bugprone-sizeof-expression,cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
        this->heap_buffer_ = static_cast<T *>(malloc(size * sizeof(T)));
      }
      // Callers write through get() unchecked, so exhaustion aborts like the new[] it replaces
      if (this->heap_buffer_ == nullptr)
        ESPHOME_ABORT_WITH_REASON("SmallBufferWithHeapFallback: out of memory");
      this->buffer_ = this->heap_buffer_;
    }
  }
  ~SmallBufferWithHeapFallback() { free(this->heap_buffer_); }  // NOLINT(cppcoreguidelines-no-malloc)

  // Delete copy and move operations to prevent double-delete
  SmallBufferWithHeapFallback(const SmallBufferWithHeapFallback &) = delete;
  SmallBufferWithHeapFallback &operator=(const SmallBufferWithHeapFallback &) = delete;
  SmallBufferWithHeapFallback(SmallBufferWithHeapFallback &&) = delete;
  SmallBufferWithHeapFallback &operator=(SmallBufferWithHeapFallback &&) = delete;

  T *get() { return this->buffer_; }

 private:
  T stack_buffer_[STACK_SIZE];
  T *heap_buffer_{nullptr};
  T *buffer_;
};

///@}

/// @name Mathematics
///@{

/// Compute floor(log10(fabs(value))) using iterative comparison.
/// Avoids pulling in __ieee754_logf/log10f (~1KB flash).
/// Only valid for finite, non-zero values.
int8_t ilog10(float value);

/// Compute 10^exp using iterative multiplication/division.
/// Avoids pulling in powf/__ieee754_powf (~2.3KB flash) for small integer exponents.  // NOLINT
/// Matches powf(10, exp) for the int8_t exponent range used by sensor accuracy_decimals.  // NOLINT
inline float pow10_int(int8_t exp) {
  float result = 1.0f;
  if (exp >= 0) {
    for (int8_t i = 0; i < exp; i++)
      result *= 10.0f;
  } else {
    for (int8_t i = exp; i < 0; i++)
      result /= 10.0f;
  }
  return result;
}

/// 10^n, exact while it fits in T.
template<typename T> constexpr T pow10_exact(uint32_t n) {
  T result = 1;
  T base = 10;
  for (;;) {
    if ((n & 1) != 0)
      result *= base;
    n >>= 1;
    if (n == 0)
      return result;
    base *= base;
  }
}

/// Whether c is '0' to '9'.
constexpr bool is_digit(char c) { return static_cast<uint8_t>(c - '0') <= 9; }

/// Whether c is C-locale white space, without isspace's ctype table.
constexpr bool is_space_c(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

/// Remap \p value from the range (\p min, \p max) to (\p min_out, \p max_out).
template<typename T, typename U> T remap(U value, U min, U max, T min_out, T max_out) {
  return (value - min) * (max_out - min_out) / (max - min) + min_out;
}

/// Add up the bytes of \p data with size \p len, truncated to 8 bits: the checksum many serial and IR
/// protocols use. Prefer this over a bare std::accumulate, whose result type follows the seed, so a plain 0
/// sums in int and compares wrong against a checksum byte.
constexpr uint8_t sum_bytes(const uint8_t *data, size_t len, uint8_t sum = 0) {
  return std::accumulate(data, data + len, sum);
}

/// Add up the bytes of \p data with size \p len, truncated to 16 bits.
constexpr uint16_t sum16_bytes(const uint8_t *data, size_t len, uint16_t sum = 0) {
  return std::accumulate(data, data + len, sum);
}

/// XOR the bytes of \p data with size \p len, starting from \p init.
constexpr uint8_t xor_bytes(const uint8_t *data, size_t len, uint8_t init = 0) {
  return std::accumulate(data, data + len, init, std::bit_xor<>());
}

/// Calculate a CRC-8 checksum of \p data with size \p len.
uint8_t crc8(const uint8_t *data, uint8_t len, uint8_t crc = 0x00, uint8_t poly = 0x8C, bool msb_first = false);

/// Calculate a CRC-16 checksum of \p data with size \p len.
uint16_t crc16(const uint8_t *data, uint16_t len, uint16_t crc = 0xffff, uint16_t reverse_poly = 0xa001,
               bool refin = false, bool refout = false);
uint16_t crc16be(const uint8_t *data, uint16_t len, uint16_t crc = 0, uint16_t poly = 0x1021, bool refin = false,
                 bool refout = false);

/// Calculate the standard reflected CRC-32 (as zlib, polynomial 0xEDB88320) of \p data with size \p len.
/// Seed with 0, or with a previous result to continue across chunks.
#if defined(USE_ESP32)
// The lookup table and loop live in the mask ROM, so callers call it directly
inline uint32_t crc32(uint32_t crc, const uint8_t *data, size_t len) { return esp_rom_crc32_le(crc, data, len); }
#elif defined(USE_LIBRETINY)
inline uint32_t crc32(uint32_t crc, const uint8_t *data, size_t len) { return fdb_calc_crc32(crc, data, len); }
#else
uint32_t crc32(uint32_t crc, const uint8_t *data, size_t len);
#endif

/// Calculate a FNV-1 hash of \p str.
/// Note: FNV-1a (fnv1a_hash) is preferred for new code due to better avalanche characteristics.
uint32_t fnv1_hash(const char *str);
inline uint32_t fnv1_hash(const std::string &str) { return fnv1_hash(str.c_str()); }

/// FNV-1 32-bit offset basis
constexpr uint32_t FNV1_OFFSET_BASIS = 2166136261UL;
/// FNV-1 32-bit prime
constexpr uint32_t FNV1_PRIME = 16777619UL;

/// FNV-1 hash over len raw bytes, each hashed as an unsigned value so results do not depend on the
/// signedness of char. read_byte(i) returns byte i, so a name in flash can be hashed through progmem_read_byte().
/// IMPORTANT: Must match Python fnv1_hash_name() in esphome/helpers.py, which hashes the UTF-8 bytes
/// of the name. Used to compute entity keys from raw names.
template<typename ReadByte> inline uint32_t fnv1_hash_bytes(size_t len, ReadByte read_byte) {
  uint32_t hash = FNV1_OFFSET_BASIS;
  for (size_t i = 0; i < len; i++) {
    hash *= FNV1_PRIME;
    hash ^= static_cast<uint8_t>(read_byte(i));
  }
  return hash;
}
inline uint32_t fnv1_hash_bytes(const char *str, size_t len) {
  return fnv1_hash_bytes(len, [str](size_t i) { return str[i]; });
}

/// Extend a FNV-1 hash with an integer (hashes each byte).
template<std::integral T> constexpr uint32_t fnv1_hash_extend(uint32_t hash, T value) {
  using UnsignedT = std::make_unsigned_t<T>;
  UnsignedT uvalue = static_cast<UnsignedT>(value);
  for (size_t i = 0; i < sizeof(T); i++) {
    hash *= FNV1_PRIME;
    hash ^= (uvalue >> (i * 8)) & 0xFF;
  }
  return hash;
}
/// Extend a FNV-1 hash with additional string data.
constexpr uint32_t fnv1_hash_extend(uint32_t hash, const char *str) {
  if (str) {
    while (*str) {
      hash *= FNV1_PRIME;
      hash ^= *str++;
    }
  }
  return hash;
}
inline uint32_t fnv1_hash_extend(uint32_t hash, const std::string &str) { return fnv1_hash_extend(hash, str.c_str()); }

/// Extend a FNV-1a hash with additional string data.
constexpr uint32_t fnv1a_hash_extend(uint32_t hash, const char *str) {
  if (str) {
    while (*str) {
      hash ^= *str++;
      hash *= FNV1_PRIME;
    }
  }
  return hash;
}
inline uint32_t fnv1a_hash_extend(uint32_t hash, const std::string &str) {
  return fnv1a_hash_extend(hash, str.c_str());
}
/// Extend a FNV-1a hash with an integer (hashes each byte).
template<std::integral T> constexpr uint32_t fnv1a_hash_extend(uint32_t hash, T value) {
  using UnsignedT = std::make_unsigned_t<T>;
  UnsignedT uvalue = static_cast<UnsignedT>(value);
  for (size_t i = 0; i < sizeof(T); i++) {
    hash ^= (uvalue >> (i * 8)) & 0xFF;
    hash *= FNV1_PRIME;
  }
  return hash;
}
/// Calculate a FNV-1a hash of \p str.
constexpr uint32_t fnv1a_hash(const char *str) { return fnv1a_hash_extend(FNV1_OFFSET_BASIS, str); }
inline uint32_t fnv1a_hash(const std::string &str) { return fnv1a_hash(str.c_str()); }

// micros_to_millis<>() lives in its own lightweight header so hal.h can pull it
// in for inline millis_64() without forcing every TU that includes hal.h to
// also include the rest of helpers.h.

/// Return a random 32-bit unsigned integer.
/// Not thread-safe. Must only be called from the main loop.
/// Not suitable for cryptographic use; use random_bytes() instead.
uint32_t random_uint32();
/// Return a random float between 0 and 1.
/// Not thread-safe. Must only be called from the main loop.
/// Not suitable for cryptographic use; use random_bytes() instead.
float random_float();
/// Generate \p len random bytes using the platform's secure RNG (hardware RNG or OS CSPRNG).
/// Thread-safe. Suitable for cryptographic use.
bool random_bytes(uint8_t *data, size_t len);

///@}

/// @name Bit manipulation
///@{

/// The high 4 bits of a byte, e.g. high_nibble(0xA5) == 0xA.
constexpr uint8_t high_nibble(uint8_t byte) { return byte >> 4; }
/// The low 4 bits of a byte, e.g. low_nibble(0xA5) == 0x5.
constexpr uint8_t low_nibble(uint8_t byte) { return byte & 0x0F; }

/// Encode a 12-bit value from its high 8 and low 4 bits, e.g. encode_uint12(0x12, 0x3) == 0x123.
/// Bits above the low 4 of \p low_bits are ignored.
constexpr uint16_t encode_uint12(uint8_t high_bits, uint8_t low_bits) {
  return (static_cast<uint16_t>(high_bits) << 4) | low_nibble(low_bits);
}
/// Encode a 16-bit value given the most and least significant byte.
constexpr uint16_t encode_uint16(uint8_t msb, uint8_t lsb) {
  return (static_cast<uint16_t>(msb) << 8) | (static_cast<uint16_t>(lsb));
}
/// Encode a 24-bit value given three bytes in most to least significant byte order.
constexpr uint32_t encode_uint24(uint8_t byte1, uint8_t byte2, uint8_t byte3) {
  return (static_cast<uint32_t>(byte1) << 16) | (static_cast<uint32_t>(byte2) << 8) | (static_cast<uint32_t>(byte3));
}
/// Encode a 32-bit value given four bytes in most to least significant byte order.
constexpr uint32_t encode_uint32(uint8_t byte1, uint8_t byte2, uint8_t byte3, uint8_t byte4) {
  return (static_cast<uint32_t>(byte1) << 24) | (static_cast<uint32_t>(byte2) << 16) |
         (static_cast<uint32_t>(byte3) << 8) | (static_cast<uint32_t>(byte4));
}

/// Sign-extend the low \p BITS bits of \p value, e.g. sign_extend<24>(0xFFFFFE) == -2. Higher bits are ignored.
template<unsigned BITS> constexpr int32_t sign_extend(uint32_t value) {
  static_assert(BITS > 0 && BITS <= 32, "BITS must be 1 to 32");
  return static_cast<int32_t>(value << (32 - BITS)) >> (32 - BITS);
}

/// Encode a value from its constituent bytes (from most to least significant) in an array with length sizeof(T).
/// A signed T takes the two's complement of the assembled bits.
template<typename T, enable_if_t<std::is_integral<T>::value, int> = 0> constexpr T encode_value(const uint8_t *bytes) {
  if constexpr (sizeof(T) == 1) {
    return static_cast<T>(bytes[0]);
  } else {
    std::make_unsigned_t<T> val = 0;
    for (size_t i = 0; i < sizeof(T); i++) {
      val <<= 8;
      val |= bytes[i];
    }
    return static_cast<T>(val);
  }
}
/// Encode a value from its constituent bytes (from most to least significant) in an std::array with length sizeof(T).
template<typename T, enable_if_t<std::is_integral<T>::value, int> = 0>
constexpr T encode_value(const std::array<uint8_t, sizeof(T)> bytes) {
  return encode_value<T>(bytes.data());
}
/// Encode a value from its constituent bytes (from least to most significant) in an array with length sizeof(T).
/// A signed T takes the two's complement of the assembled bits.
template<typename T, enable_if_t<std::is_integral<T>::value, int> = 0>
constexpr T encode_value_le(const uint8_t *bytes) {
  // Loops here grow 16-bit callers by up to 48 bytes on ESP8266 through different inlining
  if constexpr (sizeof(T) == 1) {
    return static_cast<T>(bytes[0]);
  } else if constexpr (sizeof(T) == 2) {
    return static_cast<T>(encode_uint16(bytes[1], bytes[0]));
  } else {
    std::make_unsigned_t<T> val = 0;
    for (size_t i = sizeof(T); i > 0; i--) {
      val <<= 8;
      val |= bytes[i - 1];
    }
    return static_cast<T>(val);
  }
}
/// Decode a value into its constituent bytes (from most to least significant).
template<typename T, enable_if_t<std::is_unsigned<T>::value, int> = 0>
constexpr std::array<uint8_t, sizeof(T)> decode_value(T val) {
  std::array<uint8_t, sizeof(T)> ret{};
  for (size_t i = sizeof(T); i > 0; i--) {
    ret[i - 1] = val & 0xFF;
    val >>= 8;
  }
  return ret;
}

/// Write the low 16, 24 or 32 bits of \p value to \p dst, most significant byte first (be) or least
/// significant byte first (le). Returns the pointer past the last byte written.
constexpr uint8_t *put_be16(uint8_t *dst, uint16_t value) {
  dst[0] = static_cast<uint8_t>(value >> 8);
  dst[1] = static_cast<uint8_t>(value);
  return dst + 2;
}
constexpr uint8_t *put_be24(uint8_t *dst, uint32_t value) {
  dst[0] = static_cast<uint8_t>(value >> 16);
  dst[1] = static_cast<uint8_t>(value >> 8);
  dst[2] = static_cast<uint8_t>(value);
  return dst + 3;
}
constexpr uint8_t *put_be32(uint8_t *dst, uint32_t value) {
  dst[0] = static_cast<uint8_t>(value >> 24);
  dst[1] = static_cast<uint8_t>(value >> 16);
  dst[2] = static_cast<uint8_t>(value >> 8);
  dst[3] = static_cast<uint8_t>(value);
  return dst + 4;
}
constexpr uint8_t *put_le16(uint8_t *dst, uint16_t value) {
  dst[0] = static_cast<uint8_t>(value);
  dst[1] = static_cast<uint8_t>(value >> 8);
  return dst + 2;
}
constexpr uint8_t *put_le32(uint8_t *dst, uint32_t value) {
  dst[0] = static_cast<uint8_t>(value);
  dst[1] = static_cast<uint8_t>(value >> 8);
  dst[2] = static_cast<uint8_t>(value >> 16);
  dst[3] = static_cast<uint8_t>(value >> 24);
  return dst + 4;
}

/// Decode a two-digit packed BCD byte (tens in the high nibble) to its value, e.g. 0x59 to 59.
constexpr uint8_t bcd_to_uint8(uint8_t bcd) { return high_nibble(bcd) * 10 + low_nibble(bcd); }
/// Encode a value from 0 to 99 as a two-digit packed BCD byte, e.g. 59 to 0x59.
constexpr uint8_t uint8_to_bcd(uint8_t value) { return ((value / 10) << 4) | (value % 10); }

/// Set the bits of \p mask in \p value when \p on is true, clear them otherwise.
/// Use an unsigned mask for a register wider than int; a negative int mask is sign-extended.
template<typename T> ESPHOME_ALWAYS_INLINE constexpr void assign_bits(T &value, std::type_identity_t<T> mask, bool on) {
  if (on) {
    value |= mask;
  } else {
    value &= ~mask;
  }
}

/// Reverse the order of 8 bits.
inline uint8_t reverse_bits(uint8_t x) {
  x = ((x & 0xAA) >> 1) | ((x & 0x55) << 1);
  x = ((x & 0xCC) >> 2) | ((x & 0x33) << 2);
  x = ((x & 0xF0) >> 4) | ((x & 0x0F) << 4);
  return x;
}
/// Reverse the order of 16 bits.
inline uint16_t reverse_bits(uint16_t x) {
  return (reverse_bits(static_cast<uint8_t>(x & 0xFF)) << 8) | reverse_bits(static_cast<uint8_t>((x >> 8) & 0xFF));
}
/// Reverse the order of 32 bits.
inline uint32_t reverse_bits(uint32_t x) {
  return (reverse_bits(static_cast<uint16_t>(x & 0xFFFF)) << 16) |
         reverse_bits(static_cast<uint16_t>((x >> 16) & 0xFFFF));
}

/// Convert a value between host byte order and big endian (most significant byte first) order.
template<typename T> constexpr T convert_big_endian(T val) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  return byteswap(val);
#else
  return val;
#endif
}

/// Convert a value between host byte order and little endian (least significant byte first) order.
template<typename T> constexpr T convert_little_endian(T val) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  return val;
#else
  return byteswap(val);
#endif
}

/// Compare len bytes of a and b in a time that does not depend on where they first differ.
/// Use this for digests, passwords and tokens, where memcmp's early exit leaks how many bytes matched.
inline bool constant_time_equals(const uint8_t *a, const uint8_t *b, size_t len) {
  volatile uint8_t diff = 0;
  for (size_t i = 0; i < len; i++) {
    diff = diff | (a[i] ^ b[i]);
  }
  return diff == 0;
}

///@}

/// @name Strings
///@{

/// Compare strings for equality in case-insensitive manner.
bool str_equals_case_insensitive(const std::string &a, const std::string &b);
/// Compare StringRefs for equality in case-insensitive manner.
bool str_equals_case_insensitive(StringRef a, StringRef b);
/// Compare C strings for equality in case-insensitive manner (no heap allocation).
inline bool str_equals_case_insensitive(const char *a, const char *b) { return strcasecmp(a, b) == 0; }
inline bool str_equals_case_insensitive(const std::string &a, const char *b) { return strcasecmp(a.c_str(), b) == 0; }
inline bool str_equals_case_insensitive(const char *a, const std::string &b) { return strcasecmp(a, b.c_str()) == 0; }

/// Check whether a string starts with a value.
// Remove before 2027.6.0
ESPDEPRECATED("Use std::string::starts_with() instead. Removed in 2027.6.0", "2026.12.0")
bool str_startswith(const std::string &str, const std::string &start);
/// Check whether a string ends with a value.
// Remove before 2027.6.0
ESPDEPRECATED("Use std::string::ends_with() instead. Removed in 2027.6.0", "2026.12.0")
bool str_endswith(const std::string &str, const std::string &end);

/// Case-insensitive check if string ends with suffix (no heap allocation).
bool str_endswith_ignore_case(const char *str, size_t str_len, const char *suffix, size_t suffix_len);
inline bool str_endswith_ignore_case(const char *str, const char *suffix) {
  return str_endswith_ignore_case(str, strlen(str), suffix, strlen(suffix));
}
inline bool str_endswith_ignore_case(const std::string &str, const char *suffix) {
  return str_endswith_ignore_case(str.c_str(), str.size(), suffix, strlen(suffix));
}

/// Fallback implementation for case insensitive substring comparison.
bool str_contains_ignore_case_fallback(const char *haystack, const char *needle);

#ifdef USE_ESP8266
/// ESP8266 internal implementation reading the needle from flash — prefer the
/// `str_contains_ignore_case` macro which wraps needle literals with PSTR() automatically.
bool str_contains_ignore_case_p(const char *haystack, PGM_P needle);
/// Case-insensitive check if needle string is contained in haystack (no heap allocation).
/// On ESP8266 the needle is wrapped with PSTR() so it stays in flash, which requires it to be
/// a string literal; a runtime needle needs str_contains_ignore_case_p behind #ifdef USE_ESP8266.
#define str_contains_ignore_case(haystack, needle) str_contains_ignore_case_p(haystack, PSTR(needle))
#else
/// Case-insensitive check if needle string is contained in haystack (no heap allocation).
inline bool str_contains_ignore_case(const char *haystack, const char *needle) {
  if (!needle || !haystack) {
    return false;
  }

// strcasestr is a GNU extension: newlib only declares it when _GNU_SOURCE is set.
// ESP32/host builds get it from their framework or from g++ on Linux;
// LibreTiny, RP2 and Zephyr do not, so they use the hand-rolled fallback.
#if defined(USE_LIBRETINY) || defined(USE_RP2) || defined(USE_ZEPHYR)
  return str_contains_ignore_case_fallback(haystack, needle);
#else   // defined(USE_LIBRETINY) || defined(USE_RP2) || defined(USE_ZEPHYR)
  return strcasestr(haystack, needle) != nullptr;
#endif  // defined(USE_LIBRETINY) || defined(USE_RP2) || defined(USE_ZEPHYR)
}
#endif  // USE_ESP8266

/// Convert a single char to snake_case: lowercase and space to underscore.
constexpr char to_snake_case_char(char c) { return (c == ' ') ? '_' : (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c; }

/// Sanitize a single char: keep alphanumerics, dashes, underscores; replace others with underscore.
constexpr char to_sanitized_char(char c) {
  return (c == '-' || c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) ? c : '_';
}

/** Sanitize a string to buffer, keeping only alphanumerics, dashes, and underscores.
 *
 * @param buffer Output buffer to write to.
 * @param buffer_size Size of the output buffer.
 * @param str Input string to sanitize.
 * @return Pointer to buffer.
 *
 * Buffer size needed: strlen(str) + 1.
 */
char *str_sanitize_to(char *buffer, size_t buffer_size, const char *str);

/// Sanitize a string to buffer. Automatically deduces buffer size.
template<size_t N> inline char *str_sanitize_to(char (&buffer)[N], const char *str) {
  return str_sanitize_to(buffer, N, str);
}

/// Calculate FNV-1 hash of a string while applying snake_case + sanitize transformations.
/// This is the LEGACY entity hash, kept to reconstruct the values existing devices already have stored;
/// see https://github.com/esphome/backlog/issues/85. read_byte(i) returns character i, so a name in
/// flash can be hashed through progmem_read_byte().
/// With per_code_point set, UTF-8 continuation bytes are skipped so each multi-byte character
/// contributes one underscore; this matches Python fnv1_hash_object_id() in esphome/helpers.py,
/// which produced the hash for named entities. The per-byte form (default) matches the old
/// runtime hash for entities without their own name. Do not change either behavior.
/// Known limitation: Python's lower() is Unicode aware, so the rare code points it maps to a
/// different number of characters or to ASCII (e.g. 'İ', the Kelvin sign) reconstruct wrong.
template<typename ReadByte>
inline uint32_t fnv1_hash_object_id(size_t len, ReadByte read_byte, bool per_code_point = false) {
  uint32_t hash = FNV1_OFFSET_BASIS;
  for (size_t i = 0; i < len; i++) {
    char c = read_byte(i);
    if (per_code_point && (static_cast<uint8_t>(c) & 0xC0) == 0x80)
      continue;  // UTF-8 continuation byte, already counted via its lead byte
    hash *= FNV1_PRIME;
    // Apply snake_case (space->underscore, uppercase->lowercase) then sanitize
    hash ^= static_cast<uint8_t>(to_sanitized_char(to_snake_case_char(c)));
  }
  return hash;
}
inline uint32_t fnv1_hash_object_id(const char *str, size_t len, bool per_code_point = false) {
  return fnv1_hash_object_id(len, [str](size_t i) { return str[i]; }, per_code_point);
}

#ifdef USE_ESP8266
// ESP8266: Use vsnprintf_P to keep format strings in flash (PROGMEM)
// Format strings must be wrapped with PSTR() macro
/// Safely append formatted string to buffer, returning new position (capped at size).
/// @param buf Output buffer
/// @param size Total buffer size
/// @param pos Current position in buffer
/// @param fmt Format string (must be in PROGMEM on ESP8266)
/// @return New position after appending (capped at size on overflow)
inline size_t buf_append_printf_p(char *buf, size_t size, size_t pos, PGM_P fmt, ...) {
  if (pos >= size) {
    return size;
  }
  va_list args;
  va_start(args, fmt);
  int written = vsnprintf_P(buf + pos, size - pos, fmt, args);
  va_end(args);
  if (written < 0) {
    return pos;  // encoding error
  }
  return std::min(pos + static_cast<size_t>(written), size);
}
#define buf_append_printf(buf, size, pos, fmt, ...) buf_append_printf_p(buf, size, pos, PSTR(fmt), ##__VA_ARGS__)
#else
/// Safely append formatted string to buffer, returning new position (capped at size).
/// Handles snprintf edge cases: negative returns (encoding errors) and truncation.
/// @param buf Output buffer
/// @param size Total buffer size
/// @param pos Current position in buffer
/// @param fmt printf-style format string
/// @return New position after appending (capped at size on overflow)
__attribute__((format(printf, 4, 5))) inline size_t buf_append_printf(char *buf, size_t size, size_t pos,
                                                                      const char *fmt, ...) {
  if (pos >= size) {
    return size;
  }
  va_list args;
  va_start(args, fmt);
  int written = vsnprintf(buf + pos, size - pos, fmt, args);
  va_end(args);
  if (written < 0) {
    return pos;  // encoding error
  }
  return std::min(pos + static_cast<size_t>(written), size);
}
#endif

/// Copy a PROGMEM string to `dst`, stopping at its null terminator or at `end`, and return the new end of `dst`.
/// No terminator is written. Flash only allows aligned 32-bit loads on ESP8266, so `src` is read a whole word at a
/// time, including the bytes after its null in the last word; `src` must be readable up to the end of that word.
inline char *ESPHOME_ALWAYS_INLINE progmem_copy_str(char *dst, const char *end, const char *src) {
  const uint32_t offset = reinterpret_cast<uintptr_t>(src) & 3;
  const uint32_t *word = reinterpret_cast<const uint32_t *>(src - offset);
  uint32_t bytes = *word++;
  // Enters the loop at the first byte of src; after that each word runs its four steps without another dispatch, and
  // one step per byte keeps each a single extract
  switch (offset) {
    for (;;) {
      bytes = *word++;
      [[fallthrough]];
      case 0:
        if (dst >= end || static_cast<char>(bytes) == '\0')
          return dst;
        *dst++ = static_cast<char>(bytes);
        [[fallthrough]];
      case 1:
        if (dst >= end || static_cast<char>(bytes >> 8) == '\0')
          return dst;
        *dst++ = static_cast<char>(bytes >> 8);
        [[fallthrough]];
      case 2:
        if (dst >= end || static_cast<char>(bytes >> 16) == '\0')
          return dst;
        *dst++ = static_cast<char>(bytes >> 16);
        [[fallthrough]];
      default:
        if (dst >= end || static_cast<char>(bytes >> 24) == '\0')
          return dst;
        *dst++ = static_cast<char>(bytes >> 24);
    }
  }
}

#ifdef USE_ESP8266
/// Safely append a PROGMEM string to buffer, returning new position (capped at size).
/// ESP8266 internal implementation — prefer the `buf_append_str` macro which wraps
/// literals with `PSTR()` automatically so they stay in flash instead of eating RAM.
/// @param buf Output buffer
/// @param size Total buffer size
/// @param pos Current position in buffer
/// @param str PROGMEM-resident string to append (must not be null)
/// @return New position after appending; returns `size` if `pos >= size`, otherwise
///         returns at most `size - 1` because one byte is reserved for the null terminator
size_t buf_append_str_p(char *buf, size_t size, size_t pos, PGM_P str);
/// Safely append a string to buffer, returning new position (capped at size).
/// More efficient than buf_append_printf for plain string literals.
/// On ESP8266 the literal is wrapped with PSTR() so it stays in flash.
#define buf_append_str(buf, size, pos, str) buf_append_str_p(buf, size, pos, PSTR(str))
#else
/// Safely append a string to buffer, returning new position (capped at size).
/// More efficient than buf_append_printf for plain string literals.
/// @param buf Output buffer
/// @param size Total buffer size
/// @param pos Current position in buffer
/// @param str String to append (must not be null)
/// @return New position after appending (capped at size on overflow)
inline size_t buf_append_str(char *buf, size_t size, size_t pos, const char *str) {
  if (pos >= size) {
    return size;
  }
  size_t remaining = size - pos - 1;  // reserve space for null terminator
  size_t len = 0;
  while (len < remaining && str[len] != '\0') {
    len++;
  }
  memcpy(buf + pos, str, len);
  pos += len;
  buf[pos] = '\0';
  return pos;
}
/// Append a string that is in PROGMEM on ESP8266; on other platforms flash is readable like RAM.
inline size_t buf_append_str_p(char *buf, size_t size, size_t pos, const char *str) {
  return buf_append_str(buf, size, pos, str);
}
#endif

/// Maximum size for name with suffix: 120 (max friendly name) + 1 (separator) + 6 (MAC suffix) + 1 (null term)
static constexpr size_t MAX_NAME_WITH_SUFFIX_SIZE = 128;

/// Format name + separator + suffix directly into buffer without heap allocation.
/// @param buffer Output buffer (must have space for result + null terminator)
/// @param buffer_size Size of the output buffer
/// @param name The base name string
/// @param name_len Length of the name
/// @param sep Single character separator
/// @param suffix_ptr Pointer to the suffix characters
/// @param suffix_len Length of the suffix
/// @return Length written (excluding null terminator)
size_t make_name_with_suffix_to(char *buffer, size_t buffer_size, const char *name, size_t name_len, char sep,
                                const char *suffix_ptr, size_t suffix_len);

/// Length of the suffix name_add_mac_suffix appends: "-" plus 6 characters of the MAC address
static constexpr size_t MAC_ADDRESS_SUFFIX_WITH_SEPARATOR_LEN = 7;

/// Copy a name into a buffer, cutting it when it does not fit.
/// A name that is cut keeps its last keep_suffix_len characters (for example a MAC suffix) and loses
/// the middle instead; pass 0 to cut the end.
/// @param buffer Output buffer; holds at most buffer_size - 1 characters plus the null terminator
/// @return Length written (excluding null terminator)
size_t truncate_name_to(char *buffer, size_t buffer_size, const char *name, size_t name_len, size_t keep_suffix_len);

///@}

/// @name Parsing & formatting
///@{

/// Parse an unsigned decimal number from a null-terminated string.
template<typename T, enable_if_t<(std::is_integral<T>::value && std::is_unsigned<T>::value), int> = 0>
optional<T> parse_number(const char *str) {
  char *end = nullptr;
  unsigned long value = ::strtoul(str, &end, 10);  // NOLINT(google-runtime-int)
  if (end == str || *end != '\0' || value > std::numeric_limits<T>::max())
    return {};
  return value;
}
/// Parse an unsigned decimal number.
template<typename T, enable_if_t<(std::is_integral<T>::value && std::is_unsigned<T>::value), int> = 0>
optional<T> parse_number(const std::string &str) {
  return parse_number<T>(str.c_str());
}
/// Parse a signed decimal number from a null-terminated string.
template<typename T, enable_if_t<(std::is_integral<T>::value && std::is_signed<T>::value), int> = 0>
optional<T> parse_number(const char *str) {
  char *end = nullptr;
  signed long value = ::strtol(str, &end, 10);  // NOLINT(google-runtime-int)
  if (end == str || *end != '\0' || value < std::numeric_limits<T>::min() || value > std::numeric_limits<T>::max())
    return {};
  return value;
}
/// Parse a signed decimal number.
template<typename T, enable_if_t<(std::is_integral<T>::value && std::is_signed<T>::value), int> = 0>
optional<T> parse_number(const std::string &str) {
  return parse_number<T>(str.c_str());
}
/// Parse a decimal floating-point number from a null-terminated string.
template<typename T, enable_if_t<(std::is_same<T, float>::value), int> = 0> optional<T> parse_number(const char *str) {
  return parse_float(str);
}
/// Parse a decimal floating-point number.
template<typename T, enable_if_t<(std::is_same<T, float>::value), int> = 0>
optional<T> parse_number(const std::string &str) {
  return parse_number<T>(str.c_str());
}
/// Parse a number from a StringRef without building a std::string; input of 32 characters or more falls back to one.
/// S is a template parameter so this compiles while StringRef is only forward-declared here.
template<typename T, typename S>
  requires std::same_as<S, StringRef> && (std::is_integral_v<T> || std::is_same_v<T, float>)
optional<T> parse_number(const S &str) {
  char buf[32];
  if (str.size() >= sizeof(buf))
    return parse_number<T>(str.str());
  buf[str.copy(buf, sizeof(buf) - 1)] = '\0';
  return parse_number<T>(buf);
}

/** Parse bytes from a hex-encoded string into a byte array.
 *
 * When \p len is less than \p 2*count, the result is written to the back of \p data (i.e. this function treats \p str
 * as if it were padded with zeros at the front).
 *
 * @param str String to read from.
 * @param len Length of \p str (excluding optional null-terminator), is a limit on the number of characters parsed.
 * @param data Byte array to write to.
 * @param count Length of \p data.
 * @return The number of characters parsed from \p str.
 */
size_t parse_hex(const char *str, size_t len, uint8_t *data, size_t count);
/// Parse \p count bytes from the hex-encoded string \p str of at least \p 2*count characters into array \p data.
inline bool parse_hex(const char *str, uint8_t *data, size_t count) {
  return parse_hex(str, strlen(str), data, count) == 2 * count;
}
/// Parse \p count bytes from the hex-encoded string \p str of at least \p 2*count characters into array \p data.
inline bool parse_hex(const std::string &str, uint8_t *data, size_t count) {
  return parse_hex(str.c_str(), str.length(), data, count) == 2 * count;
}
/// Parse \p count bytes from the hex-encoded string \p str of at least \p 2*count characters into vector \p data.
inline bool parse_hex(const char *str, std::vector<uint8_t> &data, size_t count) {
  data.resize(count);
  return parse_hex(str, strlen(str), data.data(), count) == 2 * count;
}
/// Parse \p count bytes from the hex-encoded string \p str of at least \p 2*count characters into vector \p data.
inline bool parse_hex(const std::string &str, std::vector<uint8_t> &data, size_t count) {
  data.resize(count);
  return parse_hex(str.c_str(), str.length(), data.data(), count) == 2 * count;
}
/** Parse a hex-encoded string into an unsigned integer.
 *
 * @param str String to read from, starting with the most significant byte.
 * @param len Length of \p str (excluding optional null-terminator), is a limit on the number of characters parsed.
 */
template<typename T, enable_if_t<std::is_unsigned<T>::value, int> = 0>
optional<T> parse_hex(const char *str, size_t len) {
  T val = 0;
  if (len > 2 * sizeof(T) || parse_hex(str, len, reinterpret_cast<uint8_t *>(&val), sizeof(T)) == 0)
    return {};
  return convert_big_endian(val);
}
/// Parse a hex-encoded null-terminated string (starting with the most significant byte) into an unsigned integer.
template<typename T, enable_if_t<std::is_unsigned<T>::value, int> = 0> optional<T> parse_hex(const char *str) {
  return parse_hex<T>(str, strlen(str));
}
/// Parse a hex-encoded null-terminated string (starting with the most significant byte) into an unsigned integer.
template<typename T, enable_if_t<std::is_unsigned<T>::value, int> = 0> optional<T> parse_hex(const std::string &str) {
  return parse_hex<T>(str.c_str(), str.length());
}

/// Parse a hex character to its nibble value (0-15), returns 255 on invalid input
/// Returned by parse_hex_char() for non-hex characters.
static constexpr uint8_t INVALID_HEX_CHAR = 255;

constexpr uint8_t parse_hex_char(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return INVALID_HEX_CHAR;
}

/// Convert a nibble (0-15) to hex char with specified base ('a' for lowercase, 'A' for uppercase)
ESPHOME_ALWAYS_INLINE inline char format_hex_char(uint8_t v, char base) { return v >= 10 ? base + (v - 10) : '0' + v; }

/// Convert a nibble (0-15) to lowercase hex char
ESPHOME_ALWAYS_INLINE inline char format_hex_char(uint8_t v) { return format_hex_char(v, 'a'); }

/// Convert a nibble (0-15) to uppercase hex char (used for pretty printing)
ESPHOME_ALWAYS_INLINE inline char format_hex_pretty_char(uint8_t v) { return format_hex_char(v, 'A'); }

/// Largest number of output bytes a single input byte can expand to when JSON escaped (a \u00XX sequence).
static constexpr size_t JSON_ESCAPE_MAX_EXPANSION = 6;

/// Copy value into buf, escaping the characters that cannot appear raw inside a JSON string literal.
///
/// Escapes " and \ along with the control characters below 0x20. Other ASCII and valid UTF-8 sequences are copied
/// verbatim. Each byte that is not part of a valid UTF-8 sequence is replaced with U+FFFD, so the
/// result is always valid UTF-8. The result is always null terminated; anything that would not fit is dropped
/// rather than written partially. Returns buf so the call can be used directly as an argument.
///
/// With short_control_escapes the five control characters JSON gives a short form get it (\n \r \t \b \f) and the
/// rest become \u00XX. Pass false to write every control character as \u00XX, which some consumers expect.
///
/// To size buf so that no input is ever dropped, allow JSON_ESCAPE_MAX_EXPANSION bytes per input byte plus one for
/// the null terminator.
const char *json_escape_into_buffer(std::span<char> buf, StringRef value, bool short_control_escapes = true);

/// Write int8 value to buffer without modulo operations.
/// Buffer must have at least 4 bytes free. Returns pointer past last char written.
inline char *int8_to_str(char *buf, int8_t val) {
  int32_t v = val;
  if (v < 0) {
    *buf++ = '-';
    v = -v;
  }
  if (v >= 100) {
    *buf++ = '1';  // int8 max is 128, so hundreds digit is always 1
    v -= 100;
    // Must write tens digit (even if 0) after hundreds
    int32_t tens = v / 10;
    *buf++ = '0' + tens;
    v -= tens * 10;
  } else if (v >= 10) {
    int32_t tens = v / 10;
    *buf++ = '0' + tens;
    v -= tens * 10;
  }
  *buf++ = '0' + v;
  return buf;
}

/// Append a separator char and a string to a buffer, respecting remaining space.
/// Returns pointer past last char written. The buffer is always null-terminated
/// when remaining >= 1 (even on the no-room early-return), so callers always get
/// a valid C string.
inline char *buf_append_sep_str(char *buf, size_t remaining, char separator, const char *str, size_t str_len) {
  if (remaining < 2) {
    if (remaining >= 1) {
      *buf = '\0';
    }
    return buf;
  }
  *buf++ = separator;
  remaining--;
  size_t copy_len = std::min(str_len, remaining - 1);
  memcpy(buf, str, copy_len);
  buf += copy_len;
  *buf = '\0';
  return buf;
}

/// Return 10^n for small non-negative n (0-4) as uint32_t, avoiding float.
inline uint32_t small_pow10(int8_t n) { return n == 4 ? 10000 : n == 3 ? 1000 : n == 2 ? 100 : n == 1 ? 10 : 1; }

/// Minimum buffer size for uint32_to_str: 10 digits + null terminator.
static constexpr size_t UINT32_MAX_STR_SIZE = 11;

/// Write unsigned 32-bit integer to buffer (internal, no size check).
/// Buffer must have at least 10 bytes free. Returns pointer past last char written.
char *uint32_to_str_unchecked(char *buf, uint32_t val);

/// Write unsigned 32-bit integer to buffer with compile-time size check.
/// Null-terminates the output. Returns number of chars written (excluding null).
inline size_t uint32_to_str(std::span<char, UINT32_MAX_STR_SIZE> buf, uint32_t val) {
  char *end = uint32_to_str_unchecked(buf.data(), val);
  *end = '\0';
  return static_cast<size_t>(end - buf.data());
}

/// Write fractional digits with leading zeros to buffer (internal, no size check).
/// frac is the fractional value, divisor is the highest place value (e.g. 100 for 3 digits).
/// Returns pointer past last char written.
inline char *frac_to_str_unchecked(char *buf, uint32_t frac, uint32_t divisor) {
  while (divisor > 0) {
    *buf++ = '0' + static_cast<char>(frac / divisor);
    frac %= divisor;
    divisor /= 10;
  }
  return buf;
}

/// Format byte array as lowercase hex to buffer (base implementation).
char *format_hex_to(char *buffer, size_t buffer_size, const uint8_t *data, size_t length);

/// Format byte array as lowercase hex to buffer. Automatically deduces buffer size.
/// Truncates output if data exceeds buffer capacity. Returns pointer to buffer.
template<size_t N> inline char *format_hex_to(char (&buffer)[N], const uint8_t *data, size_t length) {
  static_assert(N >= 3, "Buffer must hold at least one hex byte (3 chars)");
  return format_hex_to(buffer, N, data, length);
}

/// Format an unsigned integer in lowercased hex to buffer, starting with the most significant byte.
template<size_t N, typename T, enable_if_t<std::is_unsigned<T>::value, int> = 0>
inline char *format_hex_to(char (&buffer)[N], T val) {
  static_assert(N >= sizeof(T) * 2 + 1, "Buffer too small for type");
  val = convert_big_endian(val);
  return format_hex_to(buffer, reinterpret_cast<const uint8_t *>(&val), sizeof(T));
}

/// Format std::vector<uint8_t> as lowercase hex to buffer.
template<size_t N> inline char *format_hex_to(char (&buffer)[N], const std::vector<uint8_t> &data) {
  return format_hex_to(buffer, data.data(), data.size());
}

/// Format std::array<uint8_t, M> as lowercase hex to buffer.
template<size_t N, size_t M> inline char *format_hex_to(char (&buffer)[N], const std::array<uint8_t, M> &data) {
  return format_hex_to(buffer, data.data(), data.size());
}

/// Format a ByteView as lowercase hex to buffer, without the copy its std::vector conversion makes.
template<size_t N, typename T, enable_if_t<std::is_same<T, ByteView>::value, int> = 0>
inline char *format_hex_to(char (&buffer)[N], const T &data) {
  return format_hex_to(buffer, data.data(), data.size());
}

/// Calculate buffer size needed for format_hex_to: "XXXXXXXX...\0" = bytes * 2 + 1
constexpr size_t format_hex_size(size_t byte_count) { return byte_count * 2 + 1; }

/// Calculate buffer size needed for format_hex_prefixed_to: "0xXXXXXXXX...\0" = bytes * 2 + 3
constexpr size_t format_hex_prefixed_size(size_t byte_count) { return byte_count * 2 + 3; }

/// Format an unsigned integer as "0x" prefixed lowercase hex to buffer.
template<size_t N, typename T, enable_if_t<std::is_unsigned<T>::value, int> = 0>
inline char *format_hex_prefixed_to(char (&buffer)[N], T val) {
  static_assert(N >= sizeof(T) * 2 + 3, "Buffer too small for prefixed hex");
  buffer[0] = '0';
  buffer[1] = 'x';
  val = convert_big_endian(val);
  format_hex_to(buffer + 2, N - 2, reinterpret_cast<const uint8_t *>(&val), sizeof(T));
  return buffer;
}

/// Format byte array as "0x" prefixed lowercase hex to buffer.
template<size_t N> inline char *format_hex_prefixed_to(char (&buffer)[N], const uint8_t *data, size_t length) {
  static_assert(N >= 5, "Buffer must hold at least '0x' + one hex byte + null");
  buffer[0] = '0';
  buffer[1] = 'x';
  format_hex_to(buffer + 2, N - 2, data, length);
  return buffer;
}

/// Calculate buffer size needed for format_hex_pretty_to with separator: "XX:XX:...:XX\0"
constexpr size_t format_hex_pretty_size(size_t byte_count) { return byte_count * 3; }

/** Format byte array as uppercase hex to buffer (base implementation).
 *
 * @param buffer Output buffer to write to.
 * @param buffer_size Size of the output buffer.
 * @param data Pointer to the byte array to format.
 * @param length Number of bytes in the array.
 * @param separator Character to use between hex bytes, or '\0' for no separator.
 * @return Pointer to buffer.
 *
 * Buffer size needed: length * 3 with separator (for "XX:XX:XX\0"), length * 2 + 1 without.
 */
char *format_hex_pretty_to(char *buffer, size_t buffer_size, const uint8_t *data, size_t length, char separator = ':');

/// Format byte array as uppercase hex with separator to buffer. Automatically deduces buffer size.
template<size_t N>
inline char *format_hex_pretty_to(char (&buffer)[N], const uint8_t *data, size_t length, char separator = ':') {
  static_assert(N >= 3, "Buffer must hold at least one hex byte");
  return format_hex_pretty_to(buffer, N, data, length, separator);
}

/// Format std::vector<uint8_t> as uppercase hex with separator to buffer.
template<size_t N>
inline char *format_hex_pretty_to(char (&buffer)[N], const std::vector<uint8_t> &data, char separator = ':') {
  return format_hex_pretty_to(buffer, data.data(), data.size(), separator);
}

/// Format std::array<uint8_t, M> as uppercase hex with separator to buffer.
template<size_t N, size_t M>
inline char *format_hex_pretty_to(char (&buffer)[N], const std::array<uint8_t, M> &data, char separator = ':') {
  return format_hex_pretty_to(buffer, data.data(), data.size(), separator);
}

/// Format a ByteView as uppercase hex with separator to buffer, without the copy its std::vector conversion makes.
template<size_t N, typename T, enable_if_t<std::is_same<T, ByteView>::value, int> = 0>
inline char *format_hex_pretty_to(char (&buffer)[N], const T &data, char separator = ':') {
  return format_hex_pretty_to(buffer, data.data(), data.size(), separator);
}

/// Format an unsigned integer in uppercase hex without separators, starting with the most significant byte.
template<size_t N, typename T, enable_if_t<std::is_unsigned<T>::value, int> = 0>
inline char *format_hex_pretty_to(char (&buffer)[N], T val) {
  static_assert(N >= sizeof(T) * 2 + 1, "Buffer too small for type");
  val = convert_big_endian(val);
  return format_hex_pretty_to(buffer, N, reinterpret_cast<const uint8_t *>(&val), sizeof(T), 0);
}

/// Calculate buffer size needed for format_hex_pretty_to with uint16_t data: "XXXX:XXXX:...:XXXX\0"
constexpr size_t format_hex_pretty_uint16_size(size_t count) { return count * 5; }

/**
 * Format uint16_t array as uppercase hex with separator to pre-allocated buffer.
 * Each uint16_t is formatted as 4 hex chars in big-endian order.
 *
 * @param buffer Output buffer to write to.
 * @param buffer_size Size of the output buffer.
 * @param data Pointer to uint16_t array.
 * @param length Number of uint16_t values.
 * @param separator Character to use between values, or '\0' for no separator.
 * @return Pointer to buffer.
 *
 * Buffer size needed: length * 5 with separator (for "XXXX:XXXX\0"), length * 4 + 1 without.
 */
char *format_hex_pretty_to(char *buffer, size_t buffer_size, const uint16_t *data, size_t length, char separator = ':');

/// Format uint16_t array as uppercase hex with separator to buffer. Automatically deduces buffer size.
template<size_t N>
inline char *format_hex_pretty_to(char (&buffer)[N], const uint16_t *data, size_t length, char separator = ':') {
  static_assert(N >= 5, "Buffer must hold at least one hex uint16_t");
  return format_hex_pretty_to(buffer, N, data, length, separator);
}

/// MAC address size in bytes
static constexpr size_t MAC_ADDRESS_SIZE = 6;
/// Buffer size for MAC address with separators: "XX:XX:XX:XX:XX:XX\0"
static constexpr size_t MAC_ADDRESS_PRETTY_BUFFER_SIZE = format_hex_pretty_size(MAC_ADDRESS_SIZE);
/// Buffer size for MAC address without separators: "XXXXXXXXXXXX\0"
static constexpr size_t MAC_ADDRESS_BUFFER_SIZE = MAC_ADDRESS_SIZE * 2 + 1;

/// Format MAC address as XX:XX:XX:XX:XX:XX (uppercase, colon separators)
inline char *format_mac_addr_upper(const uint8_t *mac, char *output) {
  return format_hex_pretty_to(output, MAC_ADDRESS_PRETTY_BUFFER_SIZE, mac, MAC_ADDRESS_SIZE, ':');
}

/// Format MAC address as xxxxxxxxxxxxxx (lowercase, no separators)
inline void format_mac_addr_lower_no_sep(const uint8_t *mac, char *output) {
  format_hex_to(output, MAC_ADDRESS_BUFFER_SIZE, mac, MAC_ADDRESS_SIZE);
}

/// Calculate buffer size needed for format_bin_to: "01234567...\0" = bytes * 8 + 1
constexpr size_t format_bin_size(size_t byte_count) { return byte_count * 8 + 1; }

/** Format byte array as binary string to buffer.
 *
 * Each byte is formatted as 8 binary digits (MSB first).
 * Truncates output if data exceeds buffer capacity.
 *
 * @param buffer Output buffer to write to.
 * @param buffer_size Size of the output buffer.
 * @param data Pointer to the byte array to format.
 * @param length Number of bytes in the array.
 * @return Pointer to buffer.
 *
 * Buffer size needed: length * 8 + 1 (use format_bin_size()).
 *
 * Example:
 * @code
 * char buf[9];  // format_bin_size(1)
 * format_bin_to(buf, sizeof(buf), data, 1);  // "10101011"
 * @endcode
 */
char *format_bin_to(char *buffer, size_t buffer_size, const uint8_t *data, size_t length);

/// Format byte array as binary to buffer. Automatically deduces buffer size.
template<size_t N> inline char *format_bin_to(char (&buffer)[N], const uint8_t *data, size_t length) {
  static_assert(N >= 9, "Buffer must hold at least one binary byte (9 chars)");
  return format_bin_to(buffer, N, data, length);
}

/** Format an unsigned integer in binary to buffer, MSB first.
 *
 * @tparam N Buffer size (must be >= sizeof(T) * 8 + 1).
 * @tparam T Unsigned integer type.
 * @param buffer Output buffer to write to.
 * @param val The unsigned integer value to format.
 * @return Pointer to buffer.
 *
 * Example:
 * @code
 * char buf[9];  // format_bin_size(sizeof(uint8_t))
 * format_bin_to(buf, uint8_t{0xAA});  // "10101010"
 * char buf16[17];  // format_bin_size(sizeof(uint16_t))
 * format_bin_to(buf16, uint16_t{0x1234});  // "0001001000110100"
 * @endcode
 */
template<size_t N, typename T, enable_if_t<std::is_unsigned<T>::value, int> = 0>
inline char *format_bin_to(char (&buffer)[N], T val) {
  static_assert(N >= sizeof(T) * 8 + 1, "Buffer too small for type");
  val = convert_big_endian(val);
  return format_bin_to(buffer, reinterpret_cast<const uint8_t *>(&val), sizeof(T));
}

/// Return values for parse_on_off().
enum ParseOnOffState : uint8_t {
  PARSE_NONE = 0,
  PARSE_ON,
  PARSE_OFF,
  PARSE_TOGGLE,
};
/// Parse a string that contains either on, off or toggle.
ParseOnOffState parse_on_off(const char *str, const char *on = nullptr, const char *off = nullptr);

/// Maximum buffer size for value_accuracy formatting (float ~15 chars + space + UOM ~40 chars + null)
static constexpr size_t VALUE_ACCURACY_MAX_LEN = 64;

/// Format value with accuracy to buffer, returns chars written (excluding null)
size_t value_accuracy_to_buf(std::span<char, VALUE_ACCURACY_MAX_LEN> buf, float value, int8_t accuracy_decimals);
/// Format value with accuracy and UOM to buffer, returns chars written (excluding null)
size_t value_accuracy_with_uom_to_buf(std::span<char, VALUE_ACCURACY_MAX_LEN> buf, float value,
                                      int8_t accuracy_decimals, StringRef unit_of_measurement);

/// Derive accuracy in decimals from an increment step.
int8_t step_to_accuracy_decimals(float step);

size_t base64_decode(std::string const &encoded_string, uint8_t *buf, size_t buf_len);
size_t base64_decode(const uint8_t *encoded_data, size_t encoded_len, uint8_t *buf, size_t buf_len);

/// Decode base64/base64url string directly into vector of little-endian int32 values
/// @param base64 Base64 or base64url encoded string (both +/ and -_ accepted)
/// @param out Output vector (cleared and filled with decoded int32 values)
/// @return true if successful, false if decode failed or invalid size
bool base64_decode_int32_vector(const std::string &base64, std::vector<int32_t> &out);

///@}

/// @name Colors
///@{

/// Convert \p red, \p green and \p blue (all 0-1) values to \p hue (0-360), \p saturation (0-1) and \p value (0-1).
void rgb_to_hsv(float red, float green, float blue, int &hue, float &saturation, float &value);
/// Convert \p hue (0-360), \p saturation (0-1) and \p value (0-1) to \p red, \p green and \p blue (all 0-1).
void hsv_to_rgb(int hue, float saturation, float value, float &red, float &green, float &blue);

///@}

/// @name Units
///@{

/// Convert degrees Celsius to degrees Fahrenheit.
constexpr float celsius_to_fahrenheit(float value) { return value * 1.8f + 32.0f; }
/// Convert degrees Fahrenheit to degrees Celsius.
constexpr float fahrenheit_to_celsius(float value) { return (value - 32.0f) / 1.8f; }

enum class TemperatureUnit : uint8_t {
  CELSIUS = 0,
  FAHRENHEIT = 1,
  KELVIN = 2,
};

/// Convert degrees Celsius into the given unit.
constexpr float celsius_to(float value, TemperatureUnit unit) {
  if (unit == TemperatureUnit::FAHRENHEIT)
    return celsius_to_fahrenheit(value);
  if (unit == TemperatureUnit::KELVIN)
    return value + 273.15f;
  return value;
}

///@}

/// @name Utilities
/// @{

/// Whether a callable has nothing to call: nullptr, a null function pointer or an empty std::function.
/// Overloads, not std::is_assignable: after that trait GCC calls a capturing lambda not trivially copyable and boxes
/// it.
template<typename F> constexpr bool is_empty_callable(const F & /*callable*/) { return false; }
template<typename T> constexpr bool is_empty_callable(T *const &callable) { return callable == nullptr; }
template<typename S> bool is_empty_callable(const std::function<S> &callable) { return !callable; }
constexpr bool is_empty_callable(std::nullptr_t /*callable*/) { return true; }

/// Lightweight type-erased callback (8 bytes on 32-bit) that avoids std::function overhead.
/// No null check, no exceptions, no heap allocation for small trivially-copyable callables.
///
/// With C++20 if constexpr, automatically detects [this] lambdas (sizeof <= sizeof(void*),
/// trivially copyable, callable as const) and stores them inline. Larger callables, and mutable
/// ones whose state must survive between calls, are heap-allocated.
template<typename... X> struct Callback;

template<typename R, typename... Ts> struct Callback<R(Ts...)> {
  // The inline storage path stores callable bytes in ctx_ via memcpy and reads them back through a union.
  // sizeof equality with uintptr_t ensures void* can round-trip arbitrary bit patterns,
  // which combined with flat address spaces on all ESPHome targets means no trap representations.
  static_assert(sizeof(void *) == sizeof(std::uintptr_t), "void* must be the same size as uintptr_t");
  // The inline path calls a copy of the callable, so a returned reference could point into it.
  // The same holds for a pointer into the callable's own captures; return values, not addresses of captures.
  static_assert(!std::is_reference_v<R>, "Callback cannot return a reference");

  R (*fn_)(void *, Ts...){nullptr};
  void *ctx_{nullptr};

  /// Invoke the callback. fn_ must be set: it is not on a default-constructed Callback or an empty create_owned() one.
  R call(Ts... args) const { return this->fn_(this->ctx_, std::forward<Ts>(args)...); }

  /// Call fn; a void Callback drops any result, others convert it implicitly as std::function did.
  template<typename Fn> static R invoke_target(Fn &fn, Ts &...args) {
    if constexpr (std::is_void_v<R>) {
      std::invoke(fn, args...);
    } else {
      return std::invoke(fn, args...);
    }
  }

  /// Whether create() stores F inline in the ctx pointer. The inline path invokes a copy, so a
  /// callable that mutates its captures (a mutable lambda) is kept whole on the heap instead.
  template<typename F> static constexpr bool fits_inline() {
    using DecayF = std::decay_t<F>;
    return sizeof(DecayF) <= sizeof(void *) && std::is_trivially_copyable_v<DecayF> &&
           std::is_invocable_v<const DecayF &, Ts...>;
  }

  // The thunks take Ts by value like the declared signature, so a target taking T & gets its own copy.
  // NOLINTBEGIN(performance-unnecessary-value-param)
  /// Create from any callable. Small trivially-copyable callables (like [this] lambdas)
  /// are stored inline in the ctx pointer without heap allocation.
  template<typename F> static Callback create(F &&callable) {
    using DecayF = std::decay_t<F>;
    if constexpr (fits_inline<F>()) {
      // Small trivial callable (e.g. [this]() { this->method(); }) - store inline in ctx.
      Callback cb;  // fn and ctx are zero-initialized by default
      if constexpr (!std::is_empty_v<DecayF>) {
        // Decay callable to a local variable first. When F is a function reference
        // (e.g. void(&)(int)), &callable would point at machine code, not a pointer variable.
        DecayF decayed = std::forward<F>(callable);
        __builtin_memcpy(&cb.ctx_, &decayed, sizeof(DecayF));
      }  // an empty callable leaves ctx null, which stores as a constant
      cb.fn_ = [](void *c, Ts... args) -> R {
        // Union read (defined by GCC and Clang) instead of a byte buffer: a local array costs a stack
        // slot and, with -fstack-protector-strong, a canary. std::bit_cast rejects smaller captures.
        union {
          void *ptr;
          DecayF fn;
        } stored{c};
        return invoke_target(stored.fn, args...);
      };
      return cb;
    } else {
      // Large or non-trivial callable - heap allocate.
      // Intentionally never freed: callbacks in ESPHome are registered during setup()
      // and live for device lifetime. Same lifetime as the previous std::function approach.
      auto *stored = new DecayF(std::forward<F>(callable));
      return {[](void *c, Ts... args) -> R { return invoke_target(*static_cast<DecayF *>(c), args...); },
              static_cast<void *>(stored)};
    }
  }

  /// Heap home of a callable stored by create_boxed(); the header knows how to call and free it.
  struct Box {
    void (*free)(Box *box);
    R (*invoke)(Box *box, Ts... args);
  };

  /// The fn_ of every boxed Callback of this signature, which is how is_boxed() recognises one.
  static R invoke_boxed(void *ctx, Ts... args) {
    auto *box = static_cast<Box *>(ctx);
    return box->invoke(box, std::forward<Ts>(args)...);
  }

  /// Store any callable on the heap with a deleter, for an owner that can later free it.
  /// Most owners want create_owned(), which allocates only when needed.
  template<typename F> static Callback create_boxed(F &&callable) {
    struct Boxed : Box {
      std::decay_t<F> fn;
    };
    auto *box = new Boxed{{[](Box *b) { delete static_cast<Boxed *>(b); },  // NOLINT(cppcoreguidelines-owning-memory)
                           [](Box *b, Ts... args) -> R { return invoke_target(static_cast<Boxed *>(b)->fn, args...); }},
                          std::forward<F>(callable)};
    return {invoke_boxed, static_cast<Box *>(box)};
  }

  // NOLINTEND(performance-unnecessary-value-param)

  /// Store a callable for an owner that frees it with free_if_boxed(): inline if it fits, else on the heap.
  /// An empty one (see is_empty_callable()) gives an unset Callback, so check fn_ before call().
  template<typename F> static Callback create_owned(F &&callable) {
    if constexpr (std::is_null_pointer_v<std::decay_t<F>>) {
      return {};
    } else {
      if (is_empty_callable(callable))
        return {};
      if constexpr (fits_inline<F>()) {
        return create(std::forward<F>(callable));
      } else {
        return create_boxed(std::forward<F>(callable));
      }
    }
  }

  /// Whether this Callback was made by create_boxed() and not freed by free_if_boxed().
  bool is_boxed() const { return this->fn_ == invoke_boxed; }

  /// Free the callable of a Callback made by create_boxed(); the Callback must not be called afterwards.
  /// Leaves is_boxed() true, so prefer free_if_boxed().
  void free_boxed() const {
    auto *box = static_cast<Box *>(this->ctx_);
    box->free(box);
  }

  /// Free the callable if create_boxed() made it and leave the Callback unset; does nothing otherwise.
  void free_if_boxed() {
    if (this->is_boxed()) {
      // Unset first, so a destructor that reaches this Callback again frees nothing
      auto *box = static_cast<Box *>(this->ctx_);
      *this = Callback{};
      box->free(box);
    }
  }
};

/// Single subscriber slot: an instance pointer plus a plain function pointer, two words, trivially copyable.
/// Built by aggregate init:
///   InstanceCallback<void(int)> cb{this, [](void *self, int x) { static_cast<MyComponent *>(self)->on_x(x); }};
/// A slot initialised with {} is unset; callers check is_set() before invoke(). The members have no default
/// initialisers so that arrays of slots (StaticVector) are not zeroed at construction, so a class member slot
/// must be declared with {} (`InstanceCallback<void(int)> cb_{};`) or is_set() reads an indeterminate pointer.
template<typename X> struct InstanceCallback;

template<typename R, typename... Ts> struct InstanceCallback<R(Ts...)> {
  void *instance;
  R (*fn)(void *instance, Ts...);

  bool is_set() const { return this->fn != nullptr; }
  R invoke(Ts... args) const { return this->fn(this->instance, std::forward<Ts>(args)...); }
};

/// Built by bind_method(); one pointer, so Callback stores it inline.
template<auto Method, typename T> struct BoundMethod {
  T *self;
  template<typename... Args>
    requires std::is_invocable_v<decltype(Method), T *, Args...>
  decltype(auto) operator()(Args &&...args) const {
    return (this->self->*Method)(std::forward<Args>(args)...);
  }
  /// Also fills a single subscriber slot.
  template<typename R, typename... Ts>
    requires std::is_invocable_r_v<R, decltype(Method), T *, Ts...>
  operator InstanceCallback<R(Ts...)>() const {
    return {const_cast<std::remove_cv_t<T> *>(this->self), [](void *self, Ts... args) -> R {
              if constexpr (std::is_void_v<R>) {
                (static_cast<T *>(self)->*Method)(std::forward<Ts>(args)...);
              } else {
                return (static_cast<T *>(self)->*Method)(std::forward<Ts>(args)...);
              }
            }};
  }
};

/// Register a member function as a callback without restating its arguments:
///   parent->add_on_state_callback(bind_method<&MyComponent::on_state_>(this));
template<auto Method, typename T> constexpr BoundMethod<Method, T> bind_method(T *self) { return {self}; }

/// Grow a CallbackManager's backing array to exactly size+1. Defined in helpers.cpp.
void *callback_manager_grow(void *data, uint16_t size, uint16_t &capacity, size_t elem_size);

/// Header of a LazyCallbackManager block; the callbacks follow it in the same allocation.
struct alignas(void *) CallbackBlockHeader {
  uint16_t size;
};
/// Append one entry to a LazyCallbackManager block (null for none), reallocating it. Defined in helpers.cpp.
void callback_block_append(CallbackBlockHeader *&block, const void *entry, size_t elem_size);

template<typename... X> class CallbackManager;

/** Helper class to allow having multiple subscribers to a callback.
 *
 * Uses a trivial-copyable-specialized container instead of std::vector to avoid
 * template bloat (_M_realloc_insert, exception-safe copies). Since Callback is
 * trivially copyable (just {fn_ptr, ctx_ptr}), reallocation is a plain memcpy.
 * Uses uint16_t for size/capacity (8 bytes on 32-bit vs 12 for std::vector).
 * Grows to exact size on each add — callbacks are registered during setup()
 * and most instances have only 1-2 callbacks, so slack capacity is wasteful.
 *
 * @tparam Ts The arguments for the callbacks, wrapped in void().
 */
template<typename... Ts> class CallbackManager<void(Ts...)> {
  using CbType = Callback<void(Ts...)>;
  static_assert(std::is_trivially_copyable_v<CbType>, "Callback must be trivially copyable");

 public:
  CallbackManager() = default;
  ~CallbackManager() { ::operator delete(this->data_); }

  // Non-copyable (would alias data_), movable (for std::map support)
  CallbackManager(const CallbackManager &) = delete;
  CallbackManager &operator=(const CallbackManager &) = delete;
  CallbackManager(CallbackManager &&other) noexcept
      : data_(other.data_), size_(other.size_), capacity_(other.capacity_) {
    other.data_ = nullptr;
    other.size_ = 0;
    other.capacity_ = 0;
  }
  CallbackManager &operator=(CallbackManager &&other) noexcept {
    std::swap(this->data_, other.data_);
    std::swap(this->size_, other.size_);
    std::swap(this->capacity_, other.capacity_);
    return *this;
  }

  /// Add any callable. Small trivially-copyable callables (like [this] lambdas)
  /// are stored inline without heap allocation or std::function.
  template<typename F> void add(F &&callback) { this->add_(CbType::create(std::forward<F>(callback))); }

  /// Call all callbacks in this manager.
  inline void ESPHOME_ALWAYS_INLINE call(const Ts &...args) {
    if (this->size_ != 0) {
      for (auto *it = this->data_, *end = it + this->size_; it != end; ++it) {
        it->call(args...);
      }
    }
  }
  uint16_t size() const { return this->size_; }

  /// Call all callbacks in this manager.
  void operator()(const Ts &...args) { this->call(args...); }

 protected:
  /// Non-template core to avoid code duplication per lambda type.
  /// Inline fast path; cold growth path is in helpers.cpp via callback_manager_grow().
  void add_(CbType cb) {
    if (this->size_ == this->capacity_) {
      this->data_ =
          static_cast<CbType *>(callback_manager_grow(this->data_, this->size_, this->capacity_, sizeof(CbType)));
    }
    this->data_[this->size_++] = cb;
  }
  CbType *data_{nullptr};
  uint16_t size_{0};
  uint16_t capacity_{0};
};

/// How a callback list passes an argument to its loop: small trivially copyable arguments by value (a reference
/// makes every caller of an outlined loop spill them); others are borrowed. D defers the check to the first call,
/// when the argument type may be complete; the lists themselves accept incomplete types.
template<typename T> struct CallbackArgFitsInRegisters : std::bool_constant<(sizeof(T) <= 2 * sizeof(void *))> {};
template<typename T, typename D> struct CallbackArg {
  // The size check is its own template so conjunction skips it for a reference to an incomplete type
  using type = std::conditional_t<std::conjunction_v<std::negation<std::is_reference<T>>, std::is_trivially_copyable<T>,
                                                     CallbackArgFitsInRegisters<T>>,
                                  T, const T &>;
};

/** CallbackManager backed by StaticVector for compile-time-known callback counts.
 *
 * Drop-in replacement for CallbackManager that avoids std::vector template bloat
 * (_M_realloc_insert, etc.) when the maximum number of callbacks is known at compile time.
 *
 * @tparam N Maximum number of callbacks (compile-time constant, typically from cg.add_define())
 * @tparam Ts The arguments for the callbacks, wrapped in void().
 */
template<size_t N, typename... X> class StaticCallbackManager;

template<size_t N, typename... Ts> class StaticCallbackManager<N, void(Ts...)> {
 public:
  /// Add any callable. Small trivially-copyable callables (like [this] lambdas)
  /// are stored inline without heap allocation.
  template<typename F> void add(F &&callback) {
    auto cb = Callback<void(Ts...)>::create(std::forward<F>(callback));
    this->add_({cb.ctx_, cb.fn_});
  }
  /// Add a slot that is already an instance plus function pointer, e.g. add({this, &MyClass::thunk}).
  void add(InstanceCallback<void(Ts...)> cb) { this->add_(cb); }

  /// Call all callbacks in this manager.
  template<typename D = void> void call(typename CallbackArg<Ts, D>::type... args) {
    for (auto &cb : this->callbacks_)
      cb.invoke(args...);
  }
  size_t size() const { return this->callbacks_.size(); }

  /// Call all callbacks in this manager.
  template<typename D = void> void operator()(typename CallbackArg<Ts, D>::type... args) { this->call(args...); }

 protected:
  /// Non-template core to avoid code duplication per lambda type.
  void add_(InstanceCallback<void(Ts...)> cb) { this->callbacks_.push_back(cb); }
  StaticVector<InstanceCallback<void(Ts...)>, N> callbacks_;
};

template<typename... X> class LazyCallbackManager;

/** Lazy-allocating callback manager that only allocates memory when callbacks are registered.
 *
 * This is a drop-in replacement for CallbackManager that saves memory when no callbacks
 * are registered (common case after the Controller Registry eliminated per-entity callbacks
 * from API and web_server components).
 *
 * Memory overhead comparison (32-bit systems):
 * - CallbackManager: 8 bytes (pointer + uint16 size + uint16 capacity)
 * - LazyCallbackManager: 4 bytes (nullptr pointer); the first add() allocates one block holding
 *   the count and the callbacks, and each later add() grows it by one entry
 *
 * The class is explicitly non-copyable/non-movable for Rule of Five compliance.
 *
 * @tparam Ts The arguments for the callbacks, wrapped in void().
 */
template<typename... Ts> class LazyCallbackManager<void(Ts...)> {
  using CbType = Callback<void(Ts...)>;
  static_assert(std::is_trivially_copyable_v<CbType>, "Callback must be trivially copyable");
  static_assert(alignof(CbType) <= alignof(CallbackBlockHeader), "callbacks must fit the block alignment");

 public:
  LazyCallbackManager() = default;
  /// In practice this never runs (entities live for device lifetime) but included for correctness.
  ~LazyCallbackManager() { ::operator delete(this->block_); }

  // Non-copyable and non-movable (entities are never copied or moved)
  LazyCallbackManager(const LazyCallbackManager &) = delete;
  LazyCallbackManager &operator=(const LazyCallbackManager &) = delete;
  LazyCallbackManager(LazyCallbackManager &&) = delete;
  LazyCallbackManager &operator=(LazyCallbackManager &&) = delete;

  /// Add any callable. Allocates the block on first use.
  template<typename F> void add(F &&callback) { this->add_(CbType::create(std::forward<F>(callback))); }

  /// Call all callbacks in this manager. No-op if no callbacks registered.
  /// The null check is always inline so an empty list costs no call.
  inline void ESPHOME_ALWAYS_INLINE call(const Ts &...args) {
    if (this->block_ != nullptr)
      call_all(this->block_, args...);
  }

  /// Return the number of registered callbacks.
  size_t size() const { return this->block_ ? this->block_->size : 0; }

  /// Check if any callbacks are registered.
  bool empty() const { return this->block_ == nullptr; }

  /// Call all callbacks in this manager.
  void operator()(const Ts &...args) { this->call(args...); }

 protected:
  /// Non-template core to avoid code duplication per lambda type.
  void add_(CbType cb) { callback_block_append(this->block_, &cb, sizeof(CbType)); }
  /// Allocated only by add_(), and nothing removes callbacks, so an allocated block is never empty.
  CallbackBlockHeader *block_{nullptr};

 private:
  static CbType *entries(CallbackBlockHeader *block) { return reinterpret_cast<CbType *>(block + 1); }

  /// Left to GCC to inline: one call site inlines it, several share it out of line.
  template<typename D = void>
  static void call_all(CallbackBlockHeader *block, typename CallbackArg<Ts, D>::type... args) {
    auto *it = entries(block);
    auto *end = it + block->size;
    do {
      it->call(args...);
    } while (++it != end);
  }
};

/// Helper class to deduplicate items in a series of values.
template<typename T> class Deduplicator {
 public:
  /// Feeds the next item in the series to the deduplicator and returns false if this is a duplicate.
  bool next(T value) {
    if (this->has_value_ && !this->value_unknown_ && this->last_value_ == value) {
      return false;
    }
    this->has_value_ = true;
    this->value_unknown_ = false;
    this->last_value_ = value;
    return true;
  }
  /// Returns true if the deduplicator's value was previously known.
  bool next_unknown() {
    bool ret = !this->value_unknown_;
    this->value_unknown_ = true;
    return ret;
  }
  /// Returns true if this deduplicator has processed any items.
  bool has_value() const { return this->has_value_; }

 protected:
  bool has_value_{false};
  bool value_unknown_{false};
  T last_value_{};
};

/// Lets something happen at most once every \p INTERVAL_MS, such as a warning that could repeat on every loop.
/// The first call passes, unless it lands in the last \p INTERVAL_MS before the 32-bit millis() wrap; it then waits
/// at most one interval. \p now comes from the caller, usually App.get_loop_component_start_time().
template<uint32_t INTERVAL_MS> class RateLimiter {
  static_assert(INTERVAL_MS > 0, "RateLimiter interval must be non-zero");

 public:
  /// Returns true and starts a new interval if \p INTERVAL_MS has passed since the last one started.
  bool allow(uint32_t now) {
    if (!this->ready(now))
      return false;
    this->last_ = now;
    return true;
  }
  /// For an action that can fail: check ready() first and call mark() only once it succeeded.
  bool ready(uint32_t now) const { return now - this->last_ >= INTERVAL_MS; }
  void mark(uint32_t now) { this->last_ = now; }
  /// Lets the next call pass, with the same wrap caveat as the first call.
  void reset() { this->last_ = 0u - INTERVAL_MS; }

 protected:
  uint32_t last_{0u - INTERVAL_MS};
};

/// Helper class to easily give an object a parent of type \p T.
template<typename T> class Parented {
 public:
  Parented() {}
  Parented(T *parent) : parent_(parent) {}

  /// Get the parent of this object.
  T *get_parent() const { return parent_; }
  /// Set the parent of this object.
  void set_parent(T *parent) { parent_ = parent; }

 protected:
  T *parent_{nullptr};
};

/// @}

/// @name System APIs
///@{

/** Mutex implementation, with API based on the unavailable std::mutex.
 *
 * @note This mutex is non-recursive, so take care not to try to obtain the mutex while it is already taken.
 */
class Mutex {
 public:
  Mutex(const Mutex &) = delete;
  Mutex &operator=(const Mutex &) = delete;

#if defined(USE_ESP8266) || defined(USE_RP2)
  // Single-threaded platforms: inline no-ops so the compiler eliminates all call overhead.
  Mutex() = default;
  ~Mutex() = default;
  void lock() {}
  bool try_lock() { return true; }
  void unlock() {}
#elif defined(USE_ESP32) || defined(USE_LIBRETINY)
  // FreeRTOS platforms: inline to avoid out-of-line call overhead.
  Mutex() { handle_ = xSemaphoreCreateMutex(); }
  ~Mutex() = default;
  void lock() { xSemaphoreTake(this->handle_, portMAX_DELAY); }
  bool try_lock() { return xSemaphoreTake(this->handle_, 0) == pdTRUE; }
  void unlock() { xSemaphoreGive(this->handle_); }

 private:
  SemaphoreHandle_t handle_;
#else
  Mutex();
  ~Mutex();
  void lock();
  bool try_lock();
  void unlock();

 private:
  // d-pointer to store private data on new platforms
  void *handle_;  // NOLINT(clang-diagnostic-unused-private-field)
#endif
};

/** Helper class that wraps a mutex with a RAII-style API.
 *
 * This behaves like std::lock_guard: as long as the object is alive, the mutex is held.
 */
class LockGuard {
 public:
  LockGuard(Mutex &mutex) : mutex_(mutex) { mutex_.lock(); }
  ~LockGuard() { mutex_.unlock(); }

 private:
  Mutex &mutex_;
};

/** Copy, lock and replace a std::shared_ptr or std::weak_ptr that one task replaces while another copies it.
 *
 * Without a lock the copy is undefined: the assignment can free the old control block. Pass the same Mutex at every
 * access, usually one file-level `static Mutex` per component. A blocking mutex, not std::atomic<std::shared_ptr>
 * (spins with a yield, starving a preempted lower priority writer) or a spinlock (on chips without atomic
 * instructions every count change takes a pthread mutex). The old value is released after the lock.
 */
template<typename T> T locked_copy(Mutex &lock, const T &pointer) {
  LockGuard guard(lock);
  return pointer;
}

/// Lock a std::weak_ptr that another task may replace with locked_replace(); one count change instead of two.
template<typename T> std::shared_ptr<T> locked_lock(Mutex &lock, const std::weak_ptr<T> &pointer) {
  LockGuard guard(lock);
  return pointer.lock();
}

/// Replace a smart pointer that other tasks copy with locked_copy() or locked_lock().
/// value is copied before the lock, so a source another task replaces must come from locked_copy() first.
template<typename T> void locked_replace(Mutex &lock, T &pointer, std::type_identity_t<T> value) {
  LockGuard guard(lock);
  pointer.swap(value);
}

/// Clear a smart pointer that other tasks replace with locked_replace(), and return what it held.
template<typename T> T locked_take(Mutex &lock, T &pointer) {
  T taken;
  {
    LockGuard guard(lock);
    taken.swap(pointer);
  }
  return taken;
}

/** Helper class to disable interrupts.
 *
 * This behaves like std::lock_guard: as long as the object is alive, all interrupts are disabled.
 *
 * Please note all functions called when the interrupt lock must be marked IRAM_ATTR (loading code into
 * instruction cache is done via interrupts; disabling interrupts prevents data not already in cache from being
 * pulled from flash).
 *
 * Example usage:
 *
 * \code{.cpp}
 * // interrupts are enabled
 * {
 *   InterruptLock lock;
 *   // do something
 *   // interrupts are disabled
 * }
 * // interrupts are enabled
 * \endcode
 */
class InterruptLock {
 public:
#ifdef USE_ESP8266
  // Inline: saves two calls per lock, and the lock sits on bit-banged timing paths
  ESPHOME_ALWAYS_INLINE InterruptLock() : state_(xt_rsil(15)) {}
  ESPHOME_ALWAYS_INLINE ~InterruptLock() { xt_wsr_ps(this->state_); }
#else
  InterruptLock();
  ~InterruptLock();
#endif

 protected:
#if defined(USE_ESP8266) || defined(USE_RP2) || defined(USE_ZEPHYR)
  uint32_t state_;
#endif
};

/** Helper class to lock the lwIP TCPIP core when making lwIP API calls from non-TCPIP threads.
 *
 * This is needed on multi-threaded platforms (ESP32) when CONFIG_LWIP_TCPIP_CORE_LOCKING is enabled,
 * and on RP2040 when CYW43 WiFi is active (cyw43_arch_lwip_begin/end).
 *
 * On platforms without lwIP core locking (ESP8266, LibreTiny, Zephyr),
 * this is a no-op defined inline so the compiler can eliminate all call overhead.
 */
class LwIPLock {
 public:
  LwIPLock(const LwIPLock &) = delete;
  LwIPLock &operator=(const LwIPLock &) = delete;

#if defined(USE_ESP32) || defined(USE_RP2)
  // Platforms with potential lwIP core locking — out-of-line implementations in helpers.cpp
  LwIPLock();
  ~LwIPLock();
#ifdef USE_ESP32
 private:
  // Only the instance that took the core lock releases it; unused without CONFIG_LWIP_TCPIP_CORE_LOCKING
  [[maybe_unused]] bool locked_{false};
#endif
#else
  // No lwIP core locking — inline no-ops (empty bodies instead of = default
  // to prevent clang-tidy unused-variable warnings at call sites)
  LwIPLock() {}
  ~LwIPLock() {}
#endif
};

#if defined(USE_ESP8266) && F_CPU != 160000000L
// Forward decl from <user_interface.h>
// NOLINTNEXTLINE(readability-redundant-declaration)
extern "C" bool system_update_cpu_freq(uint8_t freq);
#endif

/** Runs the CPU at 160 MHz while alive. ESP8266 built for 80 MHz only; elsewhere it compiles to nothing.
 *
 * The core resets the clock before every loop() pass, so a scope must stay within one pass, must not nest and
 * must not yield to the main loop. Peripheral clocks are unchanged, but the cycle counter runs twice as fast, so
 * code that times itself against F_CPU, including ISRs that fire while a scope is open, must read CPU2X.
 */
class CpuFrequencyBoost {
 public:
  CpuFrequencyBoost(const CpuFrequencyBoost &) = delete;
  CpuFrequencyBoost &operator=(const CpuFrequencyBoost &) = delete;
#if defined(USE_ESP8266) && F_CPU != 160000000L
  CpuFrequencyBoost() { system_update_cpu_freq(160); }
  ~CpuFrequencyBoost() { system_update_cpu_freq(80); }
#else
  // Not = default, so clang-tidy does not flag unused variables at call sites
  CpuFrequencyBoost() {}
  ~CpuFrequencyBoost() {}
#endif
};

/** Helper class to request `loop()` to be called as fast as possible.
 *
 * Usually the ESPHome main loop runs at 60 Hz, sleeping in between invocations of `loop()` if necessary. When a higher
 * execution frequency is necessary, you can use this class to make the loop run continuously without waiting.
 */
class HighFrequencyLoopRequester {
 public:
  /// Run the loop continuously while \p active is true. Repeating the current value does nothing.
  void set(bool active);
  /// Start running the loop continuously.
  void start() { this->set(true); }
  /// Stop running the loop continuously.
  void stop() { this->set(false); }

  /// Check whether the loop is running continuously.
  static bool is_high_frequency() { return num_requests > 0; }

 protected:
  bool started_{false};
  static uint8_t num_requests;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
};

/// Get the device MAC address as raw bytes, written into the provided byte array (6 bytes).
void get_mac_address_raw(uint8_t *mac);  // NOLINT(readability-non-const-parameter)

/// Get the device MAC address into the given buffer, in lowercase hex notation.
/// Assumes buffer length is MAC_ADDRESS_BUFFER_SIZE (12 digits for hexadecimal representation followed by null
/// terminator).
void get_mac_address_into_buffer(std::span<char, MAC_ADDRESS_BUFFER_SIZE> buf);

/// Get the device MAC address into the given buffer, in colon-separated uppercase hex notation.
/// Buffer must be exactly MAC_ADDRESS_PRETTY_BUFFER_SIZE bytes (17 for "XX:XX:XX:XX:XX:XX" + null terminator).
/// Returns pointer to the buffer for convenience.
const char *get_mac_address_pretty_into_buffer(std::span<char, MAC_ADDRESS_PRETTY_BUFFER_SIZE> buf);

#ifdef USE_ESP32
/// Set the MAC address to use from the provided byte array (6 bytes).
void set_mac_address(uint8_t *mac);

/// Read the custom MAC address from eFuse into the provided byte array (6 bytes).
/// Must not use the ESPHome logger (may run before it is initialized); IDF itself may still log.
/// @return True if a valid custom MAC address was read; on false, the contents of mac are undefined.
bool get_custom_mac_address(uint8_t *mac);
#endif

/// Check if a custom MAC address is set (ESP32 & variants)
/// @return True if a custom MAC address is set (ESP32 & variants), else false
bool has_custom_mac_address();

/// Check if the MAC address is not all zeros or all ones
/// @return True if MAC is valid, else false
bool mac_address_is_valid(const uint8_t *mac);

/// Delay for the given amount of microseconds, possibly yielding to other processes during the wait.
void delay_microseconds_safe(uint32_t us);

///@}

/// @name Memory management
///@{

template<typename T> struct RAMDeleter;
/// unique_ptr over RAMAllocator storage
template<typename T> using RAMUniquePtr = std::unique_ptr<T, RAMDeleter<T>>;

/** An STL allocator that uses SPI or internal RAM.
 * Returns `nullptr` in case no memory is available.
 *
 * By setting flags, it can be configured to:
 * - perform external allocation falling back to internal memory if SPI RAM is full or unavailable (default)
 * - perform internal allocation falling back to external memory (with PREFER_INTERNAL)
 * - perform external allocation only
 * - perform internal allocation only
 */
template<class T> class RAMAllocator {
 public:
  using value_type = T;

  enum Flags {
    NONE = 0,                  // Perform external allocation and fall back to internal memory
    ALLOC_EXTERNAL = 1 << 0,   // Perform external allocation only.
    ALLOC_INTERNAL = 1 << 1,   // Perform internal allocation only.
    ALLOW_FAILURE = 1 << 2,    // Does nothing. Kept for compatibility.
    PREFER_INTERNAL = 1 << 3,  // Perform internal allocation and fall back to external memory
  };

  constexpr RAMAllocator() = default;
  constexpr RAMAllocator(uint8_t flags) {
    if (flags & PREFER_INTERNAL) {
      this->flags_ = ALLOC_INTERNAL | ALLOC_EXTERNAL | PREFER_INTERNAL;
      return;
    }
    const uint8_t alloc_bits = flags & (ALLOC_INTERNAL | ALLOC_EXTERNAL);
    if (alloc_bits != 0) {
      this->flags_ = alloc_bits;
      return;
    }
    this->flags_ = ALLOC_INTERNAL | ALLOC_EXTERNAL;
  }
  template<class U> constexpr RAMAllocator(const RAMAllocator<U> &other) : flags_{other.flags_} {}

  T *allocate(size_t n) { return this->allocate(n, sizeof(T)); }

  T *allocate(size_t n, size_t manual_size) {
    size_t size = n * manual_size;
    T *ptr = nullptr;
#ifdef USE_ESP32
    const auto caps = this->get_caps_();
    ptr = static_cast<T *>(heap_caps_malloc_prefer(size, caps.num, caps.primary, caps.fallback));
#else
    // Ignore ALLOC_EXTERNAL/ALLOC_INTERNAL flags if external allocation is not supported
    ptr = static_cast<T *>(malloc(size));  // NOLINT(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
#endif
    return ptr;
  }

  T *reallocate(T *p, size_t n) { return this->reallocate(p, n, sizeof(T)); }

  T *reallocate(T *p, size_t n, size_t manual_size) {
    size_t size = n * manual_size;
    T *ptr = nullptr;
#ifdef USE_ESP32
    const auto caps = this->get_caps_();
    ptr = static_cast<T *>(heap_caps_realloc_prefer(p, size, caps.num, caps.primary, caps.fallback));
#else
    // Ignore ALLOC_EXTERNAL/ALLOC_INTERNAL flags if external allocation is not supported
    ptr = static_cast<T *>(realloc(p, size));  // NOLINT(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
#endif
    return ptr;
  }

  void deallocate(T *p, size_t n) {
    free(p);  // NOLINT(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
  }

  /// Value initialize one T; empty on exhaustion. new (std::nothrow) aborts on ESP-IDF instead.
  /// Default flags prefer PSRAM; pass PREFER_INTERNAL to keep an object where plain new put it.
  template<typename... Args> RAMUniquePtr<T> make_unique(Args &&...args) {
    static_assert(alignof(T) <= alignof(std::max_align_t), "malloc storage cannot hold an over aligned type");
    T *p = this->allocate(1);
    if (p == nullptr)
      return {};
    // ::new so a class scoped operator new cannot hide the global placement form
    return RAMUniquePtr<T>(::new (p) T(std::forward<Args>(args)...));
  }

  /// n elements left uninitialized, as std::make_unique_for_overwrite does; empty on exhaustion, overflow, and n == 0
  RAMUniquePtr<T[]> make_unique_array_for_overwrite(size_t n) {
    static_assert(std::is_trivially_default_constructible_v<T>, "elements are left unconstructed");
    static_assert(alignof(T) <= alignof(std::max_align_t), "malloc storage cannot hold an over aligned type");
    if (n == 0 || n > SIZE_MAX / sizeof(T))
      return {};
    return RAMUniquePtr<T[]>(this->allocate(n));
  }

  /**
   * Return the total heap space available via this allocator
   */
  size_t get_free_heap_size() const {
#ifdef USE_ESP8266
    return ESP.getFreeHeap();  // NOLINT(readability-static-accessed-through-instance)
#elif defined(USE_ESP32)
    auto max_internal =
        this->flags_ & ALLOC_INTERNAL ? heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL) : 0;
    auto max_external =
        this->flags_ & ALLOC_EXTERNAL ? heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM) : 0;
    return max_internal + max_external;
#elif defined(USE_RP2)
    return ::rp2040.getFreeHeap();
#elif defined(USE_LIBRETINY)
    return lt_heap_get_free();
#else
    return 100000;
#endif
  }

  /**
   * Return the maximum size block this allocator could allocate. This may be an approximation on some platforms
   */
  size_t get_max_free_block_size() const {
#ifdef USE_ESP8266
    return ESP.getMaxFreeBlockSize();  // NOLINT(readability-static-accessed-through-instance)
#elif defined(USE_ESP32)
    auto max_internal =
        this->flags_ & ALLOC_INTERNAL ? heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL) : 0;
    auto max_external =
        this->flags_ & ALLOC_EXTERNAL ? heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM) : 0;
    return std::max(max_internal, max_external);
#else
    return this->get_free_heap_size();
#endif
  }

 private:
#ifdef USE_ESP32
  struct Caps {
    uint32_t primary;
    uint32_t fallback;
    uint8_t num;  // distinct capability sets to hand to heap_caps_*_prefer
    constexpr Caps(uint32_t primary_caps, uint32_t fallback_caps)
        : primary(primary_caps), fallback(fallback_caps), num(primary_caps == fallback_caps ? 1 : 2) {}
  };

  /// Returns the capability sets for heap_caps_*_prefer based on the configured flags.
  /// PREFER_INTERNAL implies both regions are enabled (enforced by the constructor), so when it is set
  /// the primary is internal and the fallback is external. Otherwise the primary is whichever region
  /// is enabled (external preferred when both are enabled), and the fallback is the other region (or the
  /// same region when only one is enabled). With a single region enabled num is 1, so the duplicate
  /// fallback is never searched.
  constexpr Caps get_caps_() const {
    constexpr uint32_t external_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    constexpr uint32_t internal_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    if (this->flags_ & PREFER_INTERNAL) {
      return {internal_caps, external_caps};
    }
    const uint32_t primary = (this->flags_ & ALLOC_EXTERNAL) ? external_caps : internal_caps;
    const uint32_t fallback = (this->flags_ & ALLOC_INTERNAL) ? internal_caps : external_caps;
    return {primary, fallback};
  }
#endif

  uint8_t flags_{ALLOC_INTERNAL | ALLOC_EXTERNAL};
};

/// `count` zeroed elements from RAMAllocator, so they may live in PSRAM; nullptr if allocation fails.
/// What `cg.static_buffer(..., psram=True)` emits in place of a static array when the build has PSRAM.
template<class T> T *psram_buffer(size_t count) {
  T *buffer = RAMAllocator<T>().make_unique_array_for_overwrite(count).release();
  if (buffer != nullptr)
    memset(buffer, 0, count * sizeof(T));
  return buffer;
}

template<class T> using ExternalRAMAllocator = RAMAllocator<T>;

/// Destroys and frees RAMAllocator storage. Not convertible: free() needs the address malloc returned
template<typename T> struct RAMDeleter {
  void operator()(T *p) const {
    p->~T();
    RAMAllocator<T>().deallocate(p, 1);
  }
};
/// Array form: elements must be trivial, the count is not stored so only the storage is freed
template<typename T> struct RAMDeleter<T[]> {
  static_assert(std::is_trivially_destructible_v<T>, "RAMUniquePtr<T[]> is for trivially destructible elements");
  void operator()(T *p) const { RAMAllocator<T>().deallocate(p, 1); }
};

/**
 * Functions to constrain the range of arithmetic values.
 */

template<typename T, typename U>
concept comparable_with = requires(T a, U b) {
  { a > b } -> std::convertible_to<bool>;
  { a < b } -> std::convertible_to<bool>;
};

template<std::totally_ordered T, comparable_with<T> U> T clamp_at_least(T value, U min) {
  if (value < min)
    return min;
  return value;
}
template<std::totally_ordered T, comparable_with<T> U> T clamp_at_most(T value, U max) {
  if (value > max)
    return max;
  return value;
}

/// @name Internal functions
///@{

/** Helper function to make `id(var)` known from lambdas work in custom components.
 *
 * This function is not called from lambdas, the code generator replaces calls to it with the appropriate variable.
 */
template<typename T, enable_if_t<!std::is_pointer<T>::value, int> = 0> T id(T value) { return value; }
/** Helper function to make `id(var)` known from lambdas work in custom components.
 *
 * This function is not called from lambdas, the code generator replaces calls to it with the appropriate variable.
 */
template<typename T, enable_if_t<std::is_pointer<T *>::value, int> = 0> T &id(T *value) { return *value; }

///@}

}  // namespace esphome
