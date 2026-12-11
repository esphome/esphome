#pragma once

#include "esphome/components/packet_interface/radio_link.h"
#include "esphome/components/lr2021/lr2021.h"

namespace esphome::lr2021 {

using LR2021PacketInterface = packet_interface::RadioLink<LR2021, LR2021Listener, LR2021Error, LR2021_MAX_PACKET_SIZE>;

}  // namespace esphome::lr2021
