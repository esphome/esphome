#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

#include "esphome/components/gt9895/touchscreen/gt9895_touchscreen.h"
#include "esphome/core/helpers.h"

namespace esphome::gt9895::testing {

static constexpr uint32_t TOUCH_ADDRESS = 0x00010308;

struct Contact {
  uint8_t id;
  uint16_t x;
  uint16_t y;
  uint16_t pressure;
};

// Memory addressed by 32-bit big-endian addresses. A plain write stores its data at its address.
class MemoryBus final : public i2c::I2CBus {
 public:
  std::map<uint32_t, std::vector<uint8_t>> blocks;
  std::vector<std::vector<uint8_t>> writes;
  bool fail_reads{false};
  bool fail_writes{false};
  size_t max_read{SIZE_MAX};

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (size < 4)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    const uint32_t addr = encode_uint32(data[0], data[1], data[2], data[3]);
    if (out_size == 0) {
      if (this->fail_writes)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      this->writes.emplace_back(data, data + size);
      for (size_t i = 4; i != size; i++)
        *this->byte_(addr + i - 4) = data[i];
      return i2c::ERROR_OK;
    }
    if (this->fail_reads)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (out_size > this->max_read)
      return i2c::ERROR_TOO_LARGE;
    for (size_t i = 0; i != out_size; i++) {
      uint8_t *b = this->byte_(addr + i);
      out[i] = b == nullptr ? 0 : *b;
    }
    return i2c::ERROR_OK;
  }

  void set_firmware(uint32_t version) {
    std::vector<uint8_t> fw(GT9895_FW_VERSION_SIZE);
    std::memcpy(&fw[10], "GT9895\0\0", 8);
    put_le32(&fw[18], version);
    put_checksum(fw, 0, fw.size() - GT9895_CHECKSUM_SIZE);
    this->blocks[GT9895_REG_FW_VERSION] = fw;
  }

  // Five arrays with the given lengths, then the miscellaneous part that holds the touch report address
  void set_runtime_info(std::vector<uint8_t> array_lengths, uint32_t touch_address = TOUCH_ADDRESS) {
    std::vector<uint8_t> info(32);
    for (uint8_t n : array_lengths) {
      info.push_back(n);
      info.resize(info.size() + n * 2);
    }
    const size_t misc = info.size();
    info.resize(misc + 48 + GT9895_CHECKSUM_SIZE);
    put_le32(&info[misc + 44], touch_address);
    put_le16(&info[0], info.size());
    put_checksum(info, 0, info.size() - GT9895_CHECKSUM_SIZE);
    this->blocks[GT9895_REG_RUNTIME_INFO] = info;
  }

  // Returns the report so a test can corrupt it before it is read
  std::vector<uint8_t> &set_report(uint8_t status, const std::vector<Contact> &contacts) {
    std::vector<uint8_t> r(GT9895_HEADER_SIZE + GT9895_MAX_TOUCHES * GT9895_CONTACT_SIZE + GT9895_CHECKSUM_SIZE);
    r[0] = status;
    r[2] = contacts.size();
    put_checksum(r, 0, GT9895_HEADER_SIZE - GT9895_CHECKSUM_SIZE);
    uint8_t *p = &r[GT9895_HEADER_SIZE];
    for (const auto &c : contacts) {
      p[0] = c.id << 4;
      put_le16(p + 2, c.x);
      put_le16(p + 4, c.y);
      put_le16(p + 6, c.pressure);
      p += GT9895_CONTACT_SIZE;
    }
    put_checksum(r, GT9895_HEADER_SIZE, contacts.size() * GT9895_CONTACT_SIZE);
    return this->blocks[TOUCH_ADDRESS] = r;
  }

  static void put_checksum(std::vector<uint8_t> &data, size_t start, size_t body) {
    put_le16(&data[start + body], sum16_bytes(&data[start], body));
  }

 protected:
  uint8_t *byte_(uint32_t addr) {
    auto it = this->blocks.upper_bound(addr);
    if (it == this->blocks.begin())
      return nullptr;
    --it;
    if (addr - it->first >= it->second.size())
      return nullptr;
    return &it->second[addr - it->first];
  }
};

}  // namespace esphome::gt9895::testing
