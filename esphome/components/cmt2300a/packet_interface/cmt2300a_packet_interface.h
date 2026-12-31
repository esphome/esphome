#pragma once

#include "esphome/components/cmt2300a/cmt2300a.h"
#include "esphome/components/packet_interface/radio_link.h"

namespace esphome::cmt2300a {

using CMT2300APacketInterface =
    packet_interface::RadioLink<CMT2300A, CMT2300AListener, CMT2300AError, CMT2300A_MAX_PACKET_SIZE>;

}  // namespace esphome::cmt2300a
