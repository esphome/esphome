#pragma once

#include "remote_base.h"

namespace esphome::remote_base {

struct SofucorData {
  uint16_t address;
  uint8_t command;

  bool operator==(const SofucorData &rhs) const { return address == rhs.address && command == rhs.command; }
};

class SofucorProtocol : public RemoteProtocol<SofucorData> {
 public:
  void encode(RemoteTransmitData *dst, const SofucorData &data);
  optional<SofucorData> decode(RemoteReceiveData src);
  void dump(const SofucorData &data);
};

DECLARE_REMOTE_PROTOCOL(Sofucor)

}  // namespace esphome::remote_base
