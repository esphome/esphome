#pragma once

#include <cstdint>

using esp_http_client_handle_t = void *;

struct esp_http_client_event_t {
  int event_id;
  void *user_data;
};
