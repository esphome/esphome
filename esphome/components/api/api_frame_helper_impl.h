#pragma once
// Shared by the frame helper .cpp files only; HELPER_LOG logs with the including file's TAG.
#include "api_frame_helper.h"
#ifdef USE_API
#include "esphome/core/log.h"

namespace esphome::api {

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE
#define HELPER_LOG(msg, ...) \
  do { \
    char peername_buf[socket::SOCKADDR_STR_LEN]; \
    this->get_peername_to(peername_buf); \
    ESP_LOGVV(TAG, "%s (%s): " msg, this->client_name_, peername_buf, ##__VA_ARGS__); \
  } while (0)
#else
#define HELPER_LOG(msg, ...) ((void) 0)
#endif

// With both helpers compiled, one out-of-line copy serves both (the linker keeps a single
// copy of an inline function); with one helper it is inlined into its only caller.
#if defined(USE_API_NOISE) && defined(USE_API_PLAINTEXT)
#define API_FRAME_BODY_INLINE __attribute__((noinline))
#else
#define API_FRAME_BODY_INLINE ESPHOME_ALWAYS_INLINE
#endif
inline APIError API_FRAME_BODY_INLINE APIFrameHelper::read_frame_body_(uint16_t msg_size, bool null_terminate) {
  if (!this->rx_buf_.resize(msg_size + (null_terminate ? RX_BUF_NULL_TERMINATOR : 0))) [[unlikely]] {
    this->state_ = State::FAILED;
    return APIError::OUT_OF_MEMORY;
  }
  if (this->rx_buf_len_ < msg_size) {
    uint16_t to_read = msg_size - this->rx_buf_len_;
    ssize_t received = this->socket_->read(&this->rx_buf_[this->rx_buf_len_], to_read);
    APIError err = this->handle_socket_read_result_(received);
    if (err != APIError::OK)
      return err;
    this->rx_buf_len_ += static_cast<uint16_t>(received);
    if (static_cast<uint16_t>(received) != to_read)
      return APIError::WOULD_BLOCK;
  }
#ifdef HELPER_LOG_PACKETS
  this->log_packet_received_();
#endif
  this->rx_buf_len_ = 0;
  return APIError::OK;
}
#undef API_FRAME_BODY_INLINE

}  // namespace esphome::api
#endif  // USE_API
