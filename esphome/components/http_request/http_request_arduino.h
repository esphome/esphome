#pragma once

#include "http_request.h"

#if defined(USE_ARDUINO) && !defined(USE_ESP32)

#if defined(USE_RP2) || defined(USE_LIBRETINY)
#include <HTTPClient.h>
#include <WiFiClient.h>
#endif
#ifdef USE_ESP8266
#include <ESP8266HTTPClient.h>
#ifdef USE_HTTP_REQUEST_ESP8266_HTTPS
#include <WiFiClientSecure.h>
#endif
#endif

namespace esphome::http_request {

class HttpRequestArduino;

#ifdef USE_LIBRETINY
/// LibreTiny's write() starts its 10 one-second retries again after every partial send, so a server that
/// keeps reading slowly holds the loop far past any timeout. This one waits for the socket itself, stops when
/// nothing was sent for the send timeout, and stops a slow send that still moves before the watchdog fires.
class DeadlineWiFiClient final : public WiFiClient {
 public:
  using WiFiClient::write;
  size_t write(const uint8_t *buf, size_t size) override;
  void set_send_timeout(uint32_t send_timeout_ms) { this->send_timeout_ms_ = send_timeout_ms; }

 protected:
  uint32_t send_timeout_ms_{0};
};
#endif

/// State machine for decoding chunked transfer encoding on Arduino
enum class ChunkedState : uint8_t {
  CHUNK_HEADER,      ///< Reading hex digits of chunk size
  CHUNK_HEADER_EXT,  ///< Skipping chunk extensions until \n
  CHUNK_DATA,        ///< Reading chunk data bytes
  CHUNK_DATA_TRAIL,  ///< Skipping \r\n after chunk data
  CHUNK_TRAILER,     ///< Consuming trailer headers after final 0-size chunk
  COMPLETE,          ///< Finished: final chunk and trailers consumed
};

class HttpContainerArduino : public HttpContainer {
 public:
  int read(uint8_t *buf, size_t max_len) override;
  void end() override;

 protected:
  friend class HttpRequestArduino;
#ifdef USE_LIBRETINY
  DeadlineWiFiClient tcp_client_{};  // declared first so it is destroyed after client_, whose destructor stops it
#endif
  HTTPClient client_{};

  /// Decode chunked transfer encoding from the raw stream
  int read_chunked_(uint8_t *buf, size_t max_len, WiFiClient *stream);
  /// Transition from chunk header to data or trailer based on parsed size
  void chunk_header_complete_();
  ChunkedState chunk_state_{ChunkedState::CHUNK_HEADER};
  size_t chunk_remaining_{0};  ///< Bytes remaining in current chunk
};

class HttpRequestArduino final : public HttpRequestComponent {
 public:
#ifdef USE_ESP8266
  void set_tls_buffer_size_rx(uint16_t size) { this->tls_buffer_size_rx_ = size; }
  void set_tls_buffer_size_tx(uint16_t size) { this->tls_buffer_size_tx_ = size; }
#endif

 protected:
  std::shared_ptr<HttpContainer> perform(const char *url, const char *method, const std::string &body,
                                         const std::vector<Header> &request_headers,
                                         const std::vector<std::string> &lower_case_collect_headers,
                                         uint32_t timeout_ms) override;
#ifdef USE_ESP8266
  uint16_t tls_buffer_size_rx_{512};
  uint16_t tls_buffer_size_tx_{512};
#endif
};

}  // namespace esphome::http_request

#endif  // USE_ARDUINO && !USE_ESP32
