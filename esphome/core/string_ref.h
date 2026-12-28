#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include "esphome/core/defines.h"

#ifdef USE_JSON
#include "esphome/components/json/json_util.h"
#endif  // USE_JSON

#ifdef USE_ESP8266
#include <pgmspace.h>
#endif  // USE_ESP8266

namespace esphome {

/**
 * StringRef is a reference to a string owned by something else.  So it behaves like simple string, but it does not own
 * pointer.  When it is default constructed, it has empty string.  You can freely copy or move around this struct, but
 * never free its pointer.  str() function can be used to export the content as std::string. StringRef is adopted from
 * <https://github.com/nghttp2/nghttp2/blob/29cbf8b83ff78faf405d1086b16adc09a8772eca/src/template.h#L376>
 *
 * A StringRef may carry a null pointer while its length is zero (the generated api messages start their encode only
 * string fields that way). Every member treats that as the empty string: the iterators form an empty range, and
 * c_str(), data() and byte() return the null pointer, so callers that print or copy through those must check empty()
 * first.
 */
class StringRef {
 public:
  using traits_type = std::char_traits<char>;
  using value_type = traits_type::char_type;
  using allocator_type = std::allocator<char>;
  using size_type = std::allocator_traits<allocator_type>::size_type;
  using difference_type = std::allocator_traits<allocator_type>::difference_type;
  using const_reference = const value_type &;
  using const_pointer = const value_type *;
  using const_iterator = const_pointer;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;

  constexpr StringRef() : base_(""), len_(0) {}
  explicit StringRef(const std::string &s) : base_(s.c_str()), len_(s.size()) {}
  explicit StringRef(const char *s) : base_(s), len_(strlen(s)) {}
  constexpr StringRef(const char *s, size_t n) : base_(s), len_(n) {}
  template<typename CharT>
  constexpr StringRef(const CharT *s, size_t n) : base_(reinterpret_cast<const char *>(s)), len_(n) {}
  template<typename InputIt>
  StringRef(InputIt first, InputIt last)
      : base_(reinterpret_cast<const char *>(&*first)), len_(std::distance(first, last)) {}
  template<typename InputIt>
  StringRef(InputIt *first, InputIt *last)
      : base_(reinterpret_cast<const char *>(first)), len_(std::distance(first, last)) {}
  template<typename CharT, size_t N> constexpr static StringRef from_lit(const CharT (&s)[N]) {
    return StringRef{s, N - 1};
  }
  static StringRef from_maybe_nullptr(const char *s) {
    if (s == nullptr) {
      return StringRef();
    }

    return StringRef(s);
  }

  constexpr const_iterator begin() const { return base_; };
  constexpr const_iterator cbegin() const { return base_; };

  constexpr const_iterator end() const { return base_ + len_; };
  constexpr const_iterator cend() const { return base_ + len_; };

  const_reverse_iterator rbegin() const { return const_reverse_iterator{base_ + len_}; }
  const_reverse_iterator crbegin() const { return const_reverse_iterator{base_ + len_}; }

  const_reverse_iterator rend() const { return const_reverse_iterator{base_}; }
  const_reverse_iterator crend() const { return const_reverse_iterator{base_}; }

  constexpr const char *c_str() const { return base_; }
  constexpr const char *data() const { return base_; }
  constexpr size_type size() const { return len_; }
  constexpr size_type length() const { return len_; }
  constexpr bool empty() const { return len_ == 0; }
  constexpr const_reference operator[](size_type pos) const { return *(base_ + pos); }
  /// Not bounds checked: exceptions are off, so like FixedVector::at() the caller keeps pos < size()
  constexpr const_reference at(size_type pos) const { return *(base_ + pos); }
  /// Undefined on an empty view, as for std::string
  constexpr const_reference front() const { return *base_; }
  constexpr const_reference back() const { return *(base_ + len_ - 1); }

  /// True if the view begins with the given prefix (std::string::starts_with-like)
  bool starts_with(const StringRef &prefix) const {
    return len_ >= prefix.len_ && (prefix.len_ == 0 || std::memcmp(base_, prefix.base_, prefix.len_) == 0);
  }
  bool starts_with(const char *prefix) const { return this->starts_with(StringRef(prefix)); }
  bool starts_with(const std::string &prefix) const { return this->starts_with(StringRef(prefix)); }
  bool starts_with(char c) const { return len_ != 0 && *base_ == c; }

  /// True if the view ends with the given suffix (std::string::ends_with-like)
  bool ends_with(const StringRef &suffix) const {
    return len_ >= suffix.len_ &&
           (suffix.len_ == 0 || std::memcmp(base_ + len_ - suffix.len_, suffix.base_, suffix.len_) == 0);
  }
  bool ends_with(const char *suffix) const { return this->ends_with(StringRef(suffix)); }
  bool ends_with(const std::string &suffix) const { return this->ends_with(StringRef(suffix)); }
  bool ends_with(char c) const { return len_ != 0 && base_[len_ - 1] == c; }

  /// Copy characters to destination buffer (std::string::copy-like, but returns 0 instead of throwing on out-of-range)
  size_type copy(char *dest, size_type count, size_type pos = 0) const {
    if (pos >= len_)
      return 0;
    size_type actual = (count > len_ - pos) ? len_ - pos : count;
    std::memcpy(dest, base_ + pos, actual);
    return actual;
  }

  std::string str() const { return std::string(base_, len_); }  // fine for {nullptr, 0}: nothing is read
  const uint8_t *byte() const { return reinterpret_cast<const uint8_t *>(base_); }

  operator std::string() const { return str(); }
  constexpr operator std::string_view() const { return {base_, len_}; }  // NOLINT

  /// Compare (compatible with std::string::compare)
  int compare(const StringRef &other) const {
    size_type common = std::min(len_, other.len_);
    int result = common == 0 ? 0 : std::memcmp(base_, other.base_, common);
    if (result != 0)
      return result;
    if (len_ < other.len_)
      return -1;
    if (len_ > other.len_)
      return 1;
    return 0;
  }
  int compare(const char *s) const { return compare(StringRef(s)); }
  int compare(const std::string &s) const { return compare(StringRef(s)); }
  /// Compare [pos, pos + count) of this view; a pos past the end compares an empty string instead of throwing
  int compare(size_type pos, size_type count, const StringRef &s) const { return this->sub_(pos, count).compare(s); }
  int compare(size_type pos, size_type count, const char *s) const {
    return this->sub_(pos, count).compare(StringRef(s));
  }
  int compare(size_type pos, size_type count, const std::string &s) const {
    return this->sub_(pos, count).compare(StringRef(s));
  }
  int compare(size_type pos1, size_type count1, const StringRef &s, size_type pos2,
              size_type count2 = std::string::npos) const {
    return this->sub_(pos1, count1).compare(s.sub_(pos2, count2));
  }
  int compare(size_type pos1, size_type count1, const std::string &s, size_type pos2,
              size_type count2 = std::string::npos) const {
    return this->compare(pos1, count1, StringRef(s), pos2, count2);
  }
  int compare(size_type pos1, size_type count1, const char *s, size_type count2) const {
    return this->sub_(pos1, count1).compare(StringRef(s, count2));
  }

  /// Find first occurrence of a substring, returns std::string::npos if not found.
  /// Bounded by the lengths, so the view does not need a null terminator.
  size_type find(const StringRef &s, size_type pos = 0) const {
    if (pos > len_)
      return std::string::npos;
    if (s.len_ == 0)
      return pos;
    if (s.len_ > len_ - pos)
      return std::string::npos;
    for (size_type i = pos, last = len_ - s.len_; i <= last; i++) {
      if (std::memcmp(base_ + i, s.base_, s.len_) == 0)
        return i;
    }
    return std::string::npos;
  }
  size_type find(const char *s, size_type pos = 0) const { return this->find(StringRef(s), pos); }
  size_type find(const std::string &s, size_type pos = 0) const { return this->find(StringRef(s), pos); }
  size_type find(char c, size_type pos = 0) const {
    if (pos >= len_)
      return std::string::npos;
    const void *result = std::memchr(base_ + pos, static_cast<unsigned char>(c), len_ - pos);
    return result ? static_cast<size_type>(static_cast<const char *>(result) - base_) : std::string::npos;
  }
  size_type find(const char *s, size_type pos, size_type count) const { return this->find(StringRef(s, count), pos); }

  /// Find the last occurrence of a substring starting at or before pos, std::string::npos if not found
  size_type rfind(const StringRef &s, size_type pos = std::string::npos) const {
    if (s.len_ > len_)
      return std::string::npos;
    for (size_type i = std::min(pos, len_ - s.len_);; i--) {
      if (s.len_ == 0 || std::memcmp(base_ + i, s.base_, s.len_) == 0)
        return i;
      if (i == 0)
        return std::string::npos;
    }
  }
  size_type rfind(const char *s, size_type pos = std::string::npos) const { return this->rfind(StringRef(s), pos); }
  size_type rfind(const std::string &s, size_type pos = std::string::npos) const {
    return this->rfind(StringRef(s), pos);
  }
  size_type rfind(const char *s, size_type pos, size_type count) const { return this->rfind(StringRef(s, count), pos); }
  size_type rfind(char c, size_type pos = std::string::npos) const { return this->rfind(StringRef(&c, 1), pos); }

  /// The find_*_of family, with std::string's signatures: the characters of the argument form a set
  size_type find_first_of(const StringRef &s, size_type pos = 0) const { return this->scan_forward_(s, pos, true); }
  size_type find_first_of(const char *s, size_type pos = 0) const { return this->find_first_of(StringRef(s), pos); }
  size_type find_first_of(const std::string &s, size_type pos = 0) const {
    return this->find_first_of(StringRef(s), pos);
  }
  size_type find_first_of(const char *s, size_type pos, size_type count) const {
    return this->find_first_of(StringRef(s, count), pos);
  }
  size_type find_first_of(char c, size_type pos = 0) const { return this->find(c, pos); }

  size_type find_first_not_of(const StringRef &s, size_type pos = 0) const {
    return this->scan_forward_(s, pos, false);
  }
  size_type find_first_not_of(const char *s, size_type pos = 0) const {
    return this->find_first_not_of(StringRef(s), pos);
  }
  size_type find_first_not_of(const std::string &s, size_type pos = 0) const {
    return this->find_first_not_of(StringRef(s), pos);
  }
  size_type find_first_not_of(const char *s, size_type pos, size_type count) const {
    return this->find_first_not_of(StringRef(s, count), pos);
  }
  size_type find_first_not_of(char c, size_type pos = 0) const {
    return this->find_first_not_of(StringRef(&c, 1), pos);
  }

  size_type find_last_of(const StringRef &s, size_type pos = std::string::npos) const {
    return this->scan_backward_(s, pos, true);
  }
  size_type find_last_of(const char *s, size_type pos = std::string::npos) const {
    return this->find_last_of(StringRef(s), pos);
  }
  size_type find_last_of(const std::string &s, size_type pos = std::string::npos) const {
    return this->find_last_of(StringRef(s), pos);
  }
  size_type find_last_of(const char *s, size_type pos, size_type count) const {
    return this->find_last_of(StringRef(s, count), pos);
  }
  size_type find_last_of(char c, size_type pos = std::string::npos) const { return this->rfind(c, pos); }

  size_type find_last_not_of(const StringRef &s, size_type pos = std::string::npos) const {
    return this->scan_backward_(s, pos, false);
  }
  size_type find_last_not_of(const char *s, size_type pos = std::string::npos) const {
    return this->find_last_not_of(StringRef(s), pos);
  }
  size_type find_last_not_of(const std::string &s, size_type pos = std::string::npos) const {
    return this->find_last_not_of(StringRef(s), pos);
  }
  size_type find_last_not_of(const char *s, size_type pos, size_type count) const {
    return this->find_last_not_of(StringRef(s, count), pos);
  }
  size_type find_last_not_of(char c, size_type pos = std::string::npos) const {
    return this->find_last_not_of(StringRef(&c, 1), pos);
  }

  /// Return substring as std::string
  std::string substr(size_type pos = 0, size_type count = std::string::npos) const {
    if (pos >= len_)
      return std::string();
    size_type actual_count = (count == std::string::npos || pos + count > len_) ? len_ - pos : count;
    return std::string(base_ + pos, actual_count);
  }

 private:
  /// [pos, pos + count) clamped to the view, empty when pos is past the end
  constexpr StringRef sub_(size_type pos, size_type count) const {
    return pos >= len_ ? StringRef() : StringRef(base_ + pos, std::min(count, len_ - pos));
  }
  size_type scan_forward_(const StringRef &set, size_type pos, bool in_set) const {
    for (size_type i = pos; i < len_; i++) {
      if ((set.find(base_[i]) != std::string::npos) == in_set)
        return i;
    }
    return std::string::npos;
  }
  size_type scan_backward_(const StringRef &set, size_type pos, bool in_set) const {
    if (len_ == 0)
      return std::string::npos;
    for (size_type i = std::min(pos, len_ - 1);; i--) {
      if ((set.find(base_[i]) != std::string::npos) == in_set)
        return i;
      if (i == 0)
        return std::string::npos;
    }
  }

  const char *base_;
  size_type len_;
};

inline bool operator==(const StringRef &lhs, const StringRef &rhs) {
  return lhs.size() == rhs.size() && std::equal(std::begin(lhs), std::end(lhs), std::begin(rhs));
}

inline bool operator==(const StringRef &lhs, const std::string &rhs) {
  return lhs.size() == rhs.size() && std::equal(std::begin(lhs), std::end(lhs), std::begin(rhs));
}

inline bool operator==(const std::string &lhs, const StringRef &rhs) { return rhs == lhs; }

inline bool operator==(const StringRef &lhs, const char *rhs) {
  return lhs.size() == strlen(rhs) && std::equal(std::begin(lhs), std::end(lhs), rhs);
}

inline bool operator==(const char *lhs, const StringRef &rhs) { return rhs == lhs; }

inline bool operator!=(const StringRef &lhs, const StringRef &rhs) { return !(lhs == rhs); }

inline bool operator!=(const StringRef &lhs, const std::string &rhs) { return !(lhs == rhs); }

inline bool operator!=(const std::string &lhs, const StringRef &rhs) { return !(rhs == lhs); }

inline bool operator!=(const StringRef &lhs, const char *rhs) { return !(lhs == rhs); }

inline bool operator!=(const char *lhs, const StringRef &rhs) { return !(rhs == lhs); }

#ifdef USE_ESP8266
inline bool operator==(const StringRef &lhs, const __FlashStringHelper *rhs) {
  PGM_P p = reinterpret_cast<PGM_P>(rhs);
  size_t rhs_len = strlen_P(p);
  if (lhs.size() != rhs_len) {
    return false;
  }
  return memcmp_P(lhs.c_str(), p, rhs_len) == 0;
}

inline bool operator==(const __FlashStringHelper *lhs, const StringRef &rhs) { return rhs == lhs; }

inline bool operator!=(const StringRef &lhs, const __FlashStringHelper *rhs) { return !(lhs == rhs); }

inline bool operator!=(const __FlashStringHelper *lhs, const StringRef &rhs) { return !(rhs == lhs); }

#endif  // USE_ESP8266

inline bool operator<(const StringRef &lhs, const StringRef &rhs) {
  return std::lexicographical_compare(std::begin(lhs), std::end(lhs), std::begin(rhs), std::end(rhs));
}

inline std::string &operator+=(std::string &lhs, const StringRef &rhs) {
  lhs.append(rhs.c_str(), rhs.size());
  return lhs;
}

inline std::string operator+(const char *lhs, const StringRef &rhs) {
  auto str = std::string(lhs);
  str.append(rhs.c_str(), rhs.size());
  return str;
}

inline std::string operator+(const StringRef &lhs, const char *rhs) {
  auto str = lhs.str();
  str.append(rhs);
  return str;
}

inline std::string operator+(const StringRef &lhs, const std::string &rhs) {
  auto str = lhs.str();
  str.append(rhs);
  return str;
}

inline std::string operator+(const std::string &lhs, const StringRef &rhs) {
  std::string str(lhs);
  str.append(rhs.c_str(), rhs.size());
  return str;
}

/// A string that may live in flash (on ESP8266): pointer and length, with no byte-reading operations.
/// progmem_ptr() is safe as a "%s" log argument; read the contents with write_to() or equals().
class ProgmemStringRef {
 public:
  constexpr ProgmemStringRef() = default;
  constexpr ProgmemStringRef(const char *s, size_t len) : ref_(s, len) {}
  constexpr explicit ProgmemStringRef(const StringRef &s) : ref_(s) {}
  /// A PROGMEM char array, with its length known at compile time
  template<size_t N> static constexpr ProgmemStringRef from_lit(const char (&s)[N]) { return {s, N - 1}; }

  constexpr const char *progmem_ptr() const { return this->ref_.c_str(); }
  constexpr size_t size() const { return this->ref_.size(); }
  constexpr bool empty() const { return this->ref_.empty(); }

  /// Copy into buf (null terminated, truncated to fit), returns the length copied.
  size_t write_to(char *buf, size_t buf_size) const {
    if (buf_size == 0)
      return 0;
    size_t len = std::min(this->ref_.size(), buf_size - 1);
#ifdef USE_ESP8266
    memcpy_P(buf, this->ref_.c_str(), len);
#else
    std::memcpy(buf, this->ref_.c_str(), len);
#endif
    buf[len] = '\0';
    return len;
  }

  bool equals(const StringRef &other) const {
#ifdef USE_ESP8266
    // A StringRef may be {nullptr, 0}, and memcmp_P with a null pointer is undefined even for 0 bytes
    return other.size() == this->ref_.size() &&
           (other.empty() || memcmp_P(other.c_str(), this->ref_.c_str(), other.size()) == 0);
#else
    return other == this->ref_;
#endif
  }

#ifndef USE_ESP8266
  /// The string is in RAM here, so it can be viewed directly.
  constexpr const StringRef &ram_ref() const { return this->ref_; }
#endif

  // Remove before 2027.5.0
  [[deprecated(
      "May point to flash; use progmem_ptr() or the owner's accessors. Removed in 2027.5.0")]] constexpr const char *
  c_str() const {
    return this->ref_.c_str();
  }

 private:
  StringRef ref_;
};

#ifdef USE_ESP8266
inline bool operator==(const StringRef &lhs, const ProgmemStringRef &rhs) { return rhs.equals(lhs); }
inline bool operator!=(const StringRef &lhs, const ProgmemStringRef &rhs) { return !rhs.equals(lhs); }
inline bool operator==(const std::string &lhs, const ProgmemStringRef &rhs) { return rhs.equals(StringRef(lhs)); }
inline bool operator!=(const std::string &lhs, const ProgmemStringRef &rhs) { return !rhs.equals(StringRef(lhs)); }
#endif

// String conversion functions for ADL compatibility (allows stoi(x) where x is StringRef)
// Must be in esphome namespace for ADL to find them. Uses strtol/strtod directly to avoid heap allocation.
namespace internal {
// NOLINTBEGIN(google-runtime-int)
template<typename R, typename F> inline R parse_number(const StringRef &str, size_t *pos, F conv) {
  if (str.empty()) {  // nothing to parse, and a null view must not reach the C library
    if (pos)
      *pos = 0;
    return R{};
  }
  char *end;
  R result = conv(str.c_str(), &end);
  // Set pos to 0 on conversion failure (when no characters consumed), otherwise index after number
  if (pos)
    *pos = (end == str.c_str()) ? 0 : static_cast<size_t>(end - str.c_str());
  return result;
}
template<typename R, typename F> inline R parse_number(const StringRef &str, size_t *pos, int base, F conv) {
  if (str.empty()) {  // nothing to parse, and a null view must not reach the C library
    if (pos)
      *pos = 0;
    return R{};
  }
  char *end;
  R result = conv(str.c_str(), &end, base);
  // Set pos to 0 on conversion failure (when no characters consumed), otherwise index after number
  if (pos)
    *pos = (end == str.c_str()) ? 0 : static_cast<size_t>(end - str.c_str());
  return result;
}
// NOLINTEND(google-runtime-int)
}  // namespace internal
// readability-non-const-parameter: `pos` is written through by internal::parse_number, one call
// frame away; the check only inspects these bodies, so it wrongly proposes `const size_t *`.
// NOLINTBEGIN(readability-identifier-naming,google-runtime-int,readability-non-const-parameter)
inline int stoi(const StringRef &str, size_t *pos = nullptr, int base = 10) {
  return static_cast<int>(internal::parse_number<long>(str, pos, base, std::strtol));
}
inline long stol(const StringRef &str, size_t *pos = nullptr, int base = 10) {
  return internal::parse_number<long>(str, pos, base, std::strtol);
}
inline float stof(const StringRef &str, size_t *pos = nullptr) {
  return internal::parse_number<float>(str, pos, std::strtof);
}
inline double stod(const StringRef &str, size_t *pos = nullptr) {
  return internal::parse_number<double>(str, pos, std::strtod);
}
// NOLINTEND(readability-identifier-naming,google-runtime-int,readability-non-const-parameter)

#ifdef USE_JSON
// A StringRef may view a scratch buffer (mqtt topics do), so the document copies it
// NOLINTNEXTLINE(readability-identifier-naming)
inline void convertToJson(const StringRef &src, JsonVariant dst) {
  // Bounded by the view length; a null, empty view becomes "" rather than JSON null
  if (src.empty()) {
    dst.set("");
    return;
  }
  // The explicit isStatic is load bearing: without it clang-tidy reads size() as the bool of the two argument
  // constructor and asks for empty() instead
  dst.set(JsonString(src.c_str(), src.size(), /* isStatic= */ false));
}

namespace json {
// For a view that outlives the document, see json_util.h. ArduinoJson keeps a linked string as a bare
// pointer and reads it to its terminator on every platform, so the view must be a whole string, as the
// entity getters' views are. A null, empty view links "" too
inline JsonString linked(const StringRef &s) { return JsonString(s.empty() ? "" : s.c_str(), s.size(), true); }
#ifdef USE_ESP8266
// ArduinoJson copies a flash string into the document
inline ProgmemStr linked(const ProgmemStringRef &s) { return reinterpret_cast<ProgmemStr>(s.progmem_ptr()); }
#else
inline JsonString linked(const ProgmemStringRef &s) { return JsonString(s.progmem_ptr(), s.size(), true); }
#endif
}  // namespace json
#endif  // USE_JSON

}  // namespace esphome
