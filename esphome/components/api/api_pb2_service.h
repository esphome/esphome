// This file was automatically generated with a tool.
// See script/api_protobuf/api_protobuf.py
#pragma once

#include "esphome/core/defines.h"

#include "api_pb2.h"

namespace esphome::api {

class APIServerConnectionBase {
#ifdef HAS_PROTO_MESSAGE_DUMP
 protected:
  void log_send_message_(const ProtoMessage &msg);
  void log_receive_message_(const LogString *name, const ProtoMessage &msg);
  void log_receive_message_(const LogString *name);
#endif
};

}  // namespace esphome::api
