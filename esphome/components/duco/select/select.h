#pragma once

#include "esphome/components/select/select.h"

#include "../duco.h"

namespace esphome::duco {

class DucoSelect : public DucoDevice, public select::Select {
 public:
  void set_address(uint8_t address) { this->address_ = address; }
  void update() override;
  void receive_response(const DucoMessage &message) override;

 protected:
  void control(size_t index) override;
  uint8_t address_{1};
};

class DucoParameterSelect final : public DucoDevice, public select::Select {
 public:
  explicit DucoParameterSelect(uint8_t parameter);
  void update() override;
  void receive_response(const DucoMessage &message) override;

 protected:
  void control(size_t index) override;
  void read_();
  const uint8_t *const codes_;
  const uint8_t parameter_;
  const uint8_t code_count_;
  bool write_pending_{false};
};

}  // namespace esphome::duco
