#pragma once

#include <cstdint>

#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"

namespace esphome::web_server_base {

/// Decode the character at pos and move pos past it; pos must be before end. "%20" and "+" are a space, and a percent
/// sign without two hex digits stands for itself. Out of line, as a copy in each caller takes more flash.
__attribute__((noinline)) inline char url_decode_char(const char *&pos, const char *end) {
  const char c = *pos++;
  if (c == '+')
    return ' ';
  uint8_t decoded;
  if (c == '%' && end - pos >= 2 && parse_hex(pos, 2, &decoded, 1) == 2) {
    pos += 2;
    return static_cast<char>(decoded);
  }
  return c;
}

/// Whether a part of a URL, still encoded as the client sent it, stands for `text`.
/// Comparing in place saves a decoded copy of the URL on the small stack of the server task.
inline bool encoded_url_equals(const StringRef &encoded, const StringRef &text) {
  const char *pos = encoded.c_str();
  const char *end = pos + encoded.size();
  for (const char expected : text) {
    if (pos == end || url_decode_char(pos, end) != expected)
      return false;
  }
  return pos == end;
}

}  // namespace esphome::web_server_base
