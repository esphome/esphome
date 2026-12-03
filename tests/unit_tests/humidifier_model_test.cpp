#include "esphome/components/humidifier/humidifier_model.h"
#include <cassert>
#include <limits>

using namespace esphome::humidifier;

int main() {
  HumidifierModel h({"Silent", "Turbo"});
  assert(!h.is_on() && !h.is_active());
  HumidifierCommand cmd;
  cmd.on = true;
  assert(h.apply(cmd));
  assert(h.is_on() && !h.is_active());  // power and activity are independent
  h.set_active(true);
  cmd = {};
  cmd.target_humidity = 0;
  assert(h.apply(cmd));
  assert(h.target_humidity() == 0 && h.is_on() && h.is_active());
  cmd = {};
  cmd.target_humidity = 100;
  cmd.mode = "Silent";
  assert(h.apply(cmd));
  assert(h.target_humidity() == 100 && h.mode() == "Silent");
  cmd = {};
  cmd.on = false;
  cmd.mode = "invalid";
  assert(!h.apply(cmd));  // invalid combined commands must not partially apply
  assert(h.is_on() && h.mode() == "Silent");
  cmd = {};
  cmd.target_humidity = 101;
  assert(!h.apply(cmd));
  cmd.target_humidity = -1;
  assert(!h.apply(cmd));
  cmd.target_humidity = std::numeric_limits<float>::quiet_NaN();
  assert(!h.apply(cmd));
  assert(!h.set_current_humidity(101));
  assert(h.set_current_humidity(45));
  assert(h.current_humidity() == 45);
  assert(!h.set_current_humidity(std::numeric_limits<float>::quiet_NaN()));
  assert(std::isnan(h.current_humidity()));
  assert(h.set_current_humidity(45));
  assert(!h.set_current_humidity(101));
  assert(std::isnan(h.current_humidity()));
  cmd = {};
  cmd.on = false;
  cmd.mode = "Turbo";
  assert(h.apply(cmd));
  assert(!h.is_on() && h.is_active() && h.mode() == "Turbo");
  cmd = {};
  cmd.target_humidity = std::numeric_limits<float>::infinity();
  assert(!h.apply(cmd));
  assert(h.target_humidity() == 100);
  h.set_humidity_range(30, 70, 2.5);
  assert(h.min_humidity() == 30 && h.max_humidity() == 70 && h.humidity_step() == 2.5);
  cmd = {};
  cmd.target_humidity = 32.5;
  assert(h.apply(cmd));
  cmd.on = true;
  cmd.target_humidity = 33;
  assert(!h.apply(cmd) && !h.is_on() && h.target_humidity() == 32.5);
  cmd.target_humidity = 29;
  assert(!h.apply(cmd));
  cmd.target_humidity = 71;
  assert(!h.apply(cmd));
  assert(h.set_current_humidity(10));  // sensor readings need not respect target limits
}
