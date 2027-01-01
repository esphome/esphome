#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace esphome::st25r {

/// ISO 14443-4 (ISO-DEP) reader protocol: activation, block chaining, waiting time extension and
/// error recovery. The chip only has to exchange single frames.
class IsoDep {
 public:
  virtual ~IsoDep() = default;

 protected:
  /// Largest frame either side sends, including the protocol byte and the CRC
  static constexpr size_t MAX_FRAME_SIZE = 64;

  /// Send one frame (the CRC is appended by the chip) and receive the answer including its CRC.
  /// @param[out] response_len number of bytes received, 0 when the tag stayed silent
  /// @return true if anything was received
  virtual bool iso_dep_transceive(std::span<const uint8_t> frame, std::span<uint8_t> response, size_t &response_len,
                                  uint32_t timeout_ms) = 0;

  /// Send RATS and take the frame size and waiting time from the answer
  bool activate_();
  /// @return the length of the response, or 0 on failure
  size_t exchange_(std::span<const uint8_t> apdu, std::span<uint8_t> response);

 private:
  enum class Result : uint8_t { RESULT_OK, RESULT_DAMAGED, RESULT_SILENT };

  Result transceive_(std::span<const uint8_t> frame, uint32_t timeout_ms);
  bool send_block_(std::span<const uint8_t> block, uint32_t start);

  uint8_t rx_[MAX_FRAME_SIZE];
  uint8_t rx_len_{0};  // without the CRC
  uint8_t max_info_{0};
  uint8_t block_number_{0};
  uint16_t frame_wait_ms_{0};
};

}  // namespace esphome::st25r
