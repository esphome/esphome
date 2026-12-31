#pragma once

#include <cstddef>
#include <cstdint>

#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"

namespace esphome::web_server {

/// Whether a part of a URL, still encoded as the client sent it, stands for `text` ("%20" and "+" are a space).
/// Decodes like url_decode() in web_server_idf. Comparing in place saves a decoded copy of the URL on the small stack
/// of the server task.
inline bool encoded_url_equals(const StringRef &encoded, const StringRef &text) {
  const char *pos = encoded.c_str();
  const char *end = pos + encoded.size();
  for (const char expected : text) {
    if (pos == end)
      return false;
    char actual = *pos++;
    uint8_t decoded;
    if (actual == '+') {
      actual = ' ';
    } else if (actual == '%' && end - pos >= 2 && parse_hex(pos, 2, &decoded, 1) == 2) {
      actual = static_cast<char>(decoded);
      pos += 2;
    }
    if (actual != expected)
      return false;
  }
  return pos == end;
}

}  // namespace esphome::web_server
