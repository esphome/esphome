#pragma once

#include <array>
#include <cstdint>

namespace esphome::zigbee {

/// Places the block answers of a Zigbee OTA download and says where the OTA
/// client's FileOffset attribute has to point.
///
/// The stack's client does not look at the offset of a block answer
/// (espressif/esp-zigbee-sdk#934). It adds every answer's length to FileOffset,
/// then asks for the next block from there or, once FileOffset reaches the file
/// size, ends the download. Only after that does the application see the
/// answer. Two things break that:
///
///  - A repeat: the answer to a request came after the stack's retry, so both
///    answers arrive. FileOffset runs a block ahead with two requests in
///    flight. ZHA answers both, so the data still comes in order.
///  - A gap: Zigbee2MQTT takes one request at a time and drops a request that
///    comes while it answers another. After a repeat one of the two requests
///    goes unanswered, so a block from beyond the data arrives.
///
/// An answer that does not continue the data is skipped. The requests the stack
/// sends are recorded (FileOffset at the callback is the offset just asked
/// for). Answers come in the order of their requests, so a gap whose request
/// went out after the last open request for the missing block means that
/// request got lost: FileOffset then goes one block behind the data, and the
/// next answer makes the stack ask for the missing block again. Near the end
/// FileOffset stays a block behind the data while data is missing, so no answer
/// can end the download early.
///
/// Algorithm by jabla (github.com/jabla/esphome-hiflow-zigbee, MIT).
class OTABlockTracker {
 public:
  /// Answers in a row that do not continue the data before the download gives up.
  static constexpr uint32_t MAX_MISSES = 32;

  struct Step {
    uint32_t skip{0};        ///< leading bytes of the answer that were taken before
    uint32_t take{0};        ///< bytes that continue the data; 0: answer skipped
    uint32_t offset{0};      ///< new FileOffset, when set_offset
    bool gap{false};         ///< the answer lies beyond the data
    bool expected{false};    ///< skipped, but not a surprise: an older request's answer, or one after the end
    bool set_offset{false};  ///< FileOffset has to become `offset`
    bool give_up{false};     ///< MAX_MISSES exceeded
  };

  /// @param max_len the MaximumDataSize of the block requests
  void start(uint32_t file_size, uint32_t max_len);

  /// One block answer: `len` bytes from `offset` of the file. `file_offset` is
  /// FileOffset as the stack left it, after counting this answer (UINT32_MAX if
  /// it cannot be read). Counts `take` bytes as written; the caller writes them.
  Step on_block(uint32_t offset, uint32_t len, uint32_t file_offset);

  /// Bytes of the file taken so far, in order.
  uint32_t written() const { return this->written_; }

 protected:
  static constexpr uint32_t TRACKED = 128;
  static constexpr uint32_t ANSWERED = UINT32_MAX;
  static constexpr uint32_t NO_REQUEST = UINT32_MAX;

  /// Number of the oldest (or newest) open request for `offset`, or NO_REQUEST.
  uint32_t find_open_(uint32_t offset, bool newest) const;

  uint32_t file_size_{0};
  uint32_t max_len_{0};
  uint32_t written_{0};
  uint32_t block_len_{0};  // longest answer so far: the server's block size
  uint32_t misses_{0};
  // Request number n is in sent_[n % TRACKED]; ANSWERED once its answer came.
  std::array<uint32_t, TRACKED> sent_{};
  uint32_t sent_count_{0};
};

}  // namespace esphome::zigbee
