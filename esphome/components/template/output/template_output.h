#pragma once

#include "esphome/components/output/binary_output.h"
#include "esphome/components/output/float_output.h"

namespace esphome::template_ {

class TemplateBinaryOutput final : public output::BinaryOutput {
 public:
  void set_write_action(void (*callback)(const bool &)) { this->write_action_ = callback; }

 protected:
  void write_state(bool state) override { this->write_action_(state); }

  void (*write_action_)(const bool &){nullptr};
};

class TemplateFloatOutput final : public output::FloatOutput {
 public:
  void set_write_action(void (*callback)(const float &)) { this->write_action_ = callback; }

 protected:
  void write_state(float state) override { this->write_action_(state); }

  void (*write_action_)(const float &){nullptr};
};

}  // namespace esphome::template_
