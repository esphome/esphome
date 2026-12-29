#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/api/api_buffer.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/proto.h"

namespace esphome::api {

using Bytes = std::vector<uint8_t>;

static constexpr uint64_t ADDRESS = 0x112233445566ULL;

static Bytes encode(const BluetoothReadRSSIResponse &msg) {
  APIBuffer buffer;
  uint32_t size = msg.calculate_size();
  EXPECT_TRUE(buffer.resize(size));
#ifdef ESPHOME_DEBUG_API
  uint8_t *proto_debug_end_ = buffer.data() + buffer.size();
#endif
  uint8_t *end = BluetoothReadRSSIResponse::encode_msg(&msg, buffer.data() PROTO_ENCODE_DEBUG_ARG);
  EXPECT_EQ(static_cast<size_t>(end - buffer.data()), size);
  return Bytes(buffer.data(), buffer.data() + size);
}

TEST(BluetoothReadRSSI, RequestDecodesTheAddress) {
  const Bytes data{0x08, 0xe6, 0xaa, 0x91, 0x9a, 0xa3, 0xa4, 0x04};
  BluetoothReadRSSIRequest request;
  request.decode(data.data(), data.size());
  EXPECT_EQ(request.address, ADDRESS);
}

struct ResponseCase {
  int32_t rssi;
  int32_t error;
  Bytes tail;  // What follows the address
};

TEST(BluetoothReadRSSI, ResponseEncodesTheReadingAndError) {
  const ResponseCase cases[] = {
      {-67, 0, {0x10, 0x85, 0x01}},
      {-128, 0, {0x10, 0xff, 0x01}},
      {127, 0, {0x10, 0xfe, 0x01}},
      {0, 7, {0x18, 0x07}},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.rssi);
    BluetoothReadRSSIResponse resp;
    resp.address = ADDRESS;
    resp.rssi = c.rssi;
    resp.error = c.error;

    Bytes expected{0x08, 0xe6, 0xaa, 0x91, 0x9a, 0xa3, 0xa4, 0x04};
    expected.insert(expected.end(), c.tail.begin(), c.tail.end());
    EXPECT_EQ(encode(resp), expected);
  }
}

}  // namespace esphome::api
