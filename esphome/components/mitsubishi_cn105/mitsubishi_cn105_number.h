#pragma once

#include "esphome/core/defines.h"
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
#include "esphome/components/number/number.h"
#include "mitsubishi_cn105_component.h"

namespace esphome::mitsubishi_cn105 {

class InstallerNumber final : public number::Number {
 public:
  InstallerNumber(MitsubishiCN105Component *parent, uint8_t code) : parent_(parent), code_(code) {}
  void publish_installer_setting();
  void dump_config(const char *tag);

 protected:
  void control(float value) override;
  MitsubishiCN105Component *parent_;
  uint8_t code_;
};

}  // namespace esphome::mitsubishi_cn105
#endif
