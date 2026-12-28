#pragma once

#include "esphome/components/homematicip/pairing.h"
#include "esphome/components/homematicip/status.h"
#include "esphome/core/component.h"

namespace esphome::homematicip_test {

// Uses each message format once at setup, so the build test compiles and links them without a radio
class HomematicIPTest : public Component {
 public:
  void setup() override {
    using namespace homematicip;
    const Key key{};
    uint8_t buffer[Frame::MAX_SIZE]{};
    Frame frame;
    if (frame.decode(buffer) && frame.decrypt(key))
      this->found_ = confirms_pairing(frame) || !find_value(frame.payload(), 8, 3).empty();
    const auto label = Label::parse("");
    const auto request = PairingRequest::parse(frame);
    if (label.has_value() && request.has_value()) {
      const auto accept = make_pairing_accept(*label, *request, key, 1, 1, std::array<uint8_t, 12>{});
      frame = Frame::plain(1, 2, Content::CONTENT_NETWORK_MANAGEMENT, accept);
    }
    frame = Frame::encrypted(1, 2, Content::CONTENT_APPLICATION, frame.payload(), 1, key);
    this->size_ = frame.encode(buffer).size() + Frame::acknowledgement(frame).encode(buffer).size();
  }

 protected:
  size_t size_{0};
  bool found_{false};
};

}  // namespace esphome::homematicip_test
