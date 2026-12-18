#include "sofucor_protocol.h"
#include "esphome/core/log.h"
#include <cinttypes>

namespace esphome::remote_base {

ESPHOME_LOG_TAG(TAG, "remote.sofucor");

static constexpr uint32_t HEADER_US = 4500;
static constexpr BitTimings SOFUCOR_BITS{
    .bit_mark = 560,
    .one_space = 1680,
    .zero_space = 560,
    .bit_order = BitOrder::BIT_ORDER_MSB_FIRST,
};

void SofucorProtocol::encode(RemoteTransmitData *dst, const SofucorData &data) {
  const uint8_t bytes[] = {static_cast<uint8_t>(data.address >> 8), static_cast<uint8_t>(data.address), data.command,
                           static_cast<uint8_t>(~data.command)};
  dst->reserve(68);
  dst->item(HEADER_US, HEADER_US);
  dst->item_bytes<SOFUCOR_BITS>(bytes, sizeof(bytes));
  dst->item(SOFUCOR_BITS.bit_mark, HEADER_US * 2);
}

optional<SofucorData> SofucorProtocol::decode(RemoteReceiveData src) {
  if (src.is_valid() && src.peek() > 0)
    src.advance();

  while (src.expect_space(HEADER_US)) {
    uint8_t bytes[4];
    if (src.expect_bytes<SOFUCOR_BITS>(bytes, sizeof(bytes))) {
      if ((bytes[2] ^ bytes[3]) != 0xFF)
        return {};
      return SofucorData{
          .address = static_cast<uint16_t>((uint16_t(bytes[0]) << 8) | bytes[1]),
          .command = bytes[2],
      };
    }
    // A partial frame may be followed by the header of a complete frame.
    if (!src.is_valid() || src.peek() <= 0)
      return {};
    src.advance();
  }
  return {};
}

void SofucorProtocol::dump(const SofucorData &data) {
  ESP_LOGI(TAG, "Received SofucorFan: address=0x%" PRIX16 ", command=0x%" PRIX8, data.address, data.command);
}

}  // namespace esphome::remote_base
