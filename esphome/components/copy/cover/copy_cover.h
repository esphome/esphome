#pragma once

#include "esphome/core/component.h"
#include "esphome/components/cover/cover.h"

namespace esphome::copy {

class CopyCover final : public cover::Cover, public Component {
 public:
  void set_source(cover::Cover *source) { source_ = source; }
  void setup() override { this->copy_source_state_(); }
  void dump_config() override;
  /// From the source's listener block, which also runs before setup().
  void on_source_state() {
    if (this->is_ready())
      this->copy_source_state_();
  }

  cover::CoverTraits get_traits() override;

 protected:
  void control(const cover::CoverCall &call) override;
  void copy_source_state_();

  cover::Cover *source_;
};

}  // namespace esphome::copy
