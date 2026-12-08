#pragma once
// Test hook: feed a frame to the protected receive handler, as if it came off the wire
#include "esphome/components/hdmi_cec/hdmi_cec.h"
namespace cec_test {
using esphome::hdmi_cec::Frame;
using esphome::hdmi_cec::HDMICEC;
using HandleFn = void (HDMICEC::*)(const Frame *);
HandleFn get_handle();
template<HandleFn F> struct Thief {
  friend HandleFn get_handle() { return F; }
};
template struct Thief<&HDMICEC::handle_received_message_>;
inline void inject(HDMICEC *c, uint8_t src, uint8_t dst, std::initializer_list<uint8_t> p) {
  Frame f(src, dst, std::span<const uint8_t>(p.begin(), p.size()));
  (c->*get_handle())(&f);
}
inline uint32_t t_call = 0;
inline uint32_t lat_us = 0;
inline uint32_t lat_n = 0, lat_sum = 0, lat_max = 0;
}  // namespace cec_test
