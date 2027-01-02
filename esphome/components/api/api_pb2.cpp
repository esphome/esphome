// This file was automatically generated with a tool.
// See script/api_protobuf/api_protobuf.py
#include "api_pb2.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"
#include <cstring>

namespace esphome::api {

void HelloRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<HelloRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.client_info = StringRef(value.data(), value.size());
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.api_version_major = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.api_version_minor = value.as_varint();
      break;
#ifdef USE_API_OUTGOING_CONNECTION
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.outgoing_connection_target = value.as_bool();
      break;
#endif
#ifdef USE_UPDATE_CLIENT_CHECK
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.client_features = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
uint8_t *HelloResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const HelloResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.api_version_major);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.api_version_minor);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.server_info);
  pos = ProtoEncode::encode_short_string_force(pos PROTO_ENCODE_DEBUG_ARG, 34, msg.name);
#ifdef USE_API_KEEPALIVE_INTERVAL
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.keepalive_interval);
#endif
  return pos;
}
uint32_t HelloResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const HelloResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.api_version_major);
  size += ProtoSize::calc_uint32(1, msg.api_version_minor);
  size += 2 + msg.server_info.size();
  size += 2 + msg.name.size();
#ifdef USE_API_KEEPALIVE_INTERVAL
  size += ProtoSize::calc_uint32(1, msg.keepalive_interval);
#endif
  return size;
}
void DisconnectRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<DisconnectRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.reason = static_cast<enums::DisconnectReason>(value.as_varint());
      break;
    default:
      break;
  }
}
uint8_t *DisconnectRequest::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const DisconnectRequest *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, static_cast<uint32_t>(msg.reason));
  return pos;
}
uint32_t DisconnectRequest::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const DisconnectRequest *>(self);
  uint32_t size = 0;
  size += msg.reason ? 2 : 0;
  return size;
}
#ifdef USE_AREAS
uint8_t *AreaInfo::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const AreaInfo *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.area_id);
  pos = ProtoEncode::encode_short_string_force(pos PROTO_ENCODE_DEBUG_ARG, 18, msg.name);
  return pos;
}
uint32_t AreaInfo::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const AreaInfo *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.area_id);
  size += 2 + msg.name.size();
  return size;
}
#endif
#ifdef USE_DEVICES
uint8_t *DeviceInfo::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const DeviceInfo *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.device_id);
  pos = ProtoEncode::encode_short_string_force(pos PROTO_ENCODE_DEBUG_ARG, 18, msg.name);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.area_id);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, static_cast<uint32_t>(msg.relation));
  return pos;
}
uint32_t DeviceInfo::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const DeviceInfo *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.device_id);
  size += 2 + msg.name.size();
  size += ProtoSize::calc_uint32(1, msg.area_id);
  size += msg.relation ? 2 : 0;
  return size;
}
#endif
#ifdef USE_SERIAL_PROXY
uint8_t *SerialProxyInfo::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SerialProxyInfo *>(self);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.name);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.port_type));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.configured_line_states);
  return pos;
}
uint32_t SerialProxyInfo::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SerialProxyInfo *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.name.size());
  size += msg.port_type ? 2 : 0;
  size += ProtoSize::calc_uint32(1, msg.configured_line_states);
  return size;
}
#endif
uint8_t *DeviceInfoResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const DeviceInfoResponse *>(self);
  pos = ProtoEncode::encode_short_string_force(pos PROTO_ENCODE_DEBUG_ARG, 18, msg.name);
  pos = ProtoEncode::encode_short_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.mac_address);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 34, msg.esphome_version);
  pos = ProtoEncode::encode_short_string_force(pos PROTO_ENCODE_DEBUG_ARG, 42, msg.compilation_time);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 50, msg.model);
#ifdef USE_DEEP_SLEEP
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.has_deep_sleep);
#endif
#ifdef ESPHOME_PROJECT_NAME
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 66, msg.project_name);
#endif
#ifdef ESPHOME_PROJECT_NAME
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 74, msg.project_version);
#endif
#ifdef USE_WEBSERVER
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.webserver_port);
#endif
#ifdef USE_BLUETOOTH_PROXY
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 15, msg.bluetooth_proxy_feature_flags);
#endif
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 98, msg.manufacturer);
  pos = ProtoEncode::encode_short_string_force(pos PROTO_ENCODE_DEBUG_ARG, 106, msg.friendly_name);
#ifdef USE_VOICE_ASSISTANT
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 17, msg.voice_assistant_feature_flags);
#endif
#ifdef USE_AREAS
  pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 16, msg.suggested_area);
#endif
#ifdef USE_BLUETOOTH_PROXY
  pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 18, msg.bluetooth_mac_address);
#endif
#ifdef USE_API_NOISE
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 19, msg.api_encryption_supported);
#endif
#ifdef USE_DEVICES
  for (const auto &it : msg.devices) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 20, it);
  }
#endif
#ifdef USE_AREAS
  for (const auto &it : msg.areas) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 21, it);
  }
#endif
#ifdef USE_AREAS
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 22, msg.area);
#endif
#ifdef USE_ZWAVE_PROXY
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 23, msg.zwave_proxy_feature_flags);
#endif
#ifdef USE_ZWAVE_PROXY
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 24, msg.zwave_home_id);
#endif
#ifdef USE_SERIAL_PROXY
  for (const auto &it : msg.serial_proxies) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 25, it);
  }
#endif
#ifdef USE_API_NOISE
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.api_encryption_provisionable);
#endif
#ifdef USE_API_OUTGOING_CONNECTION
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 27, msg.api_outgoing_connection_supported);
#endif
  return pos;
}
uint32_t DeviceInfoResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const DeviceInfoResponse *>(self);
  uint32_t size = 0;
  size += 2 + msg.name.size();
  size += 2 + msg.mac_address.size();
  size += 2 + msg.esphome_version.size();
  size += 2 + msg.compilation_time.size();
  size += 2 + msg.model.size();
#ifdef USE_DEEP_SLEEP
  size += ProtoSize::calc_bool(1, msg.has_deep_sleep);
#endif
#ifdef ESPHOME_PROJECT_NAME
  size += 2 + msg.project_name.size();
#endif
#ifdef ESPHOME_PROJECT_NAME
  size += 2 + msg.project_version.size();
#endif
#ifdef USE_WEBSERVER
  size += ProtoSize::calc_uint32(1, msg.webserver_port);
#endif
#ifdef USE_BLUETOOTH_PROXY
  size += ProtoSize::calc_uint32(1, msg.bluetooth_proxy_feature_flags);
#endif
  size += 2 + msg.manufacturer.size();
  size += 2 + msg.friendly_name.size();
#ifdef USE_VOICE_ASSISTANT
  size += ProtoSize::calc_uint32(2, msg.voice_assistant_feature_flags);
#endif
#ifdef USE_AREAS
  size += 3 + msg.suggested_area.size();
#endif
#ifdef USE_BLUETOOTH_PROXY
  size += 3 + msg.bluetooth_mac_address.size();
#endif
#ifdef USE_API_NOISE
  size += ProtoSize::calc_bool(2, msg.api_encryption_supported);
#endif
#ifdef USE_DEVICES
  for (const auto &it : msg.devices) {
    size += ProtoSize::calc_message_force(2, it.calculate_size());
  }
#endif
#ifdef USE_AREAS
  for (const auto &it : msg.areas) {
    size += ProtoSize::calc_message_force(2, it.calculate_size());
  }
#endif
#ifdef USE_AREAS
  size += ProtoSize::calc_message(2, msg.area.calculate_size());
#endif
#ifdef USE_ZWAVE_PROXY
  size += ProtoSize::calc_uint32(2, msg.zwave_proxy_feature_flags);
#endif
#ifdef USE_ZWAVE_PROXY
  size += ProtoSize::calc_uint32(2, msg.zwave_home_id);
#endif
#ifdef USE_SERIAL_PROXY
  for (const auto &it : msg.serial_proxies) {
    size += ProtoSize::calc_message_force(2, it.calculate_size());
  }
#endif
#ifdef USE_API_NOISE
  size += ProtoSize::calc_bool(2, msg.api_encryption_provisionable);
#endif
#ifdef USE_API_OUTGOING_CONNECTION
  size += ProtoSize::calc_bool(2, msg.api_outgoing_connection_supported);
#endif
  return size;
}
#ifdef USE_BLUETOOTH_PROXY
uint8_t *BluetoothProxyCapabilities::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothProxyCapabilities *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.feature_flags);
  pos = ProtoEncode::encode_short_string_force(pos PROTO_ENCODE_DEBUG_ARG, 18, msg.mac_address);
  return pos;
}
uint32_t BluetoothProxyCapabilities::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothProxyCapabilities *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.feature_flags);
  size += 2 + msg.mac_address.size();
  return size;
}
#endif
#ifdef USE_VOICE_ASSISTANT
uint8_t *VoiceAssistantCapabilities::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const VoiceAssistantCapabilities *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.feature_flags);
  return pos;
}
uint32_t VoiceAssistantCapabilities::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const VoiceAssistantCapabilities *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.feature_flags);
  return size;
}
#endif
#ifdef USE_ZWAVE_PROXY
uint8_t *ZWaveProxyCapabilities::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ZWaveProxyCapabilities *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.feature_flags);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.home_id);
  return pos;
}
uint32_t ZWaveProxyCapabilities::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ZWaveProxyCapabilities *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.feature_flags);
  size += ProtoSize::calc_uint32(1, msg.home_id);
  return size;
}
#endif
#ifdef USE_STORE_YAML
uint8_t *StoreYamlCapabilities::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const StoreYamlCapabilities *>(self);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.supported);
  return pos;
}
uint32_t StoreYamlCapabilities::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const StoreYamlCapabilities *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_bool(1, msg.supported);
  return size;
}
#endif
#ifdef USE_API_WIZARD
uint8_t *WizardCapabilities::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const WizardCapabilities *>(self);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.configured);
  return pos;
}
uint32_t WizardCapabilities::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const WizardCapabilities *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_bool(1, msg.configured);
  return size;
}
#endif
#ifdef USE_SENDSPIN
uint8_t *SendspinCapabilities::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SendspinCapabilities *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.feature_flags);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.client_id);
  return pos;
}
uint32_t SendspinCapabilities::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SendspinCapabilities *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.feature_flags);
  size += !msg.client_id.empty() ? 2 + msg.client_id.size() : 0;
  return size;
}
#endif
#ifdef USE_CRASH_REPORT
uint8_t *CrashReportCapabilities::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const CrashReportCapabilities *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.flags);
  return pos;
}
uint32_t CrashReportCapabilities::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const CrashReportCapabilities *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.flags);
  return size;
}
#endif
uint8_t *DeviceCapabilitiesResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const DeviceCapabilitiesResponse *>(self);
#ifdef USE_BLUETOOTH_PROXY
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.bluetooth_proxy);
#endif
#ifdef USE_VOICE_ASSISTANT
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.voice_assistant);
#endif
#ifdef USE_ZWAVE_PROXY
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.zwave_proxy);
#endif
#ifdef USE_SERIAL_PROXY
  for (const auto &it : msg.serial_proxies) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 4, it);
  }
#endif
#ifdef USE_API_WIZARD
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.wizard);
#endif
#ifdef USE_SENDSPIN
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.sendspin);
#endif
#ifdef USE_STORE_YAML
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.store_yaml);
#endif
#ifdef USE_CRASH_REPORT
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.crash_report);
#endif
  return pos;
}
uint32_t DeviceCapabilitiesResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const DeviceCapabilitiesResponse *>(self);
  uint32_t size = 0;
#ifdef USE_BLUETOOTH_PROXY
  size += ProtoSize::calc_message(1, msg.bluetooth_proxy.calculate_size());
#endif
#ifdef USE_VOICE_ASSISTANT
  size += ProtoSize::calc_message(1, msg.voice_assistant.calculate_size());
#endif
#ifdef USE_ZWAVE_PROXY
  size += ProtoSize::calc_message(1, msg.zwave_proxy.calculate_size());
#endif
#ifdef USE_SERIAL_PROXY
  for (const auto &it : msg.serial_proxies) {
    size += ProtoSize::calc_message_force(1, it.calculate_size());
  }
#endif
#ifdef USE_API_WIZARD
  size += ProtoSize::calc_message(1, msg.wizard.calculate_size());
#endif
#ifdef USE_SENDSPIN
  size += ProtoSize::calc_message(1, msg.sendspin.calculate_size());
#endif
#ifdef USE_STORE_YAML
  size += ProtoSize::calc_message(1, msg.store_yaml.calculate_size());
#endif
#ifdef USE_CRASH_REPORT
  size += ProtoSize::calc_message(1, msg.crash_report.calculate_size());
#endif
  return size;
}
#ifdef USE_API_WIZARD
uint8_t *DeviceWizardResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const DeviceWizardResponse *>(self);
  pos = ProtoEncode::encode_progmem_bytes(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.data, msg.data_len);
  return pos;
}
uint32_t DeviceWizardResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const DeviceWizardResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.data_len);
  return size;
}
#endif
#ifdef USE_API_WIZARD_INPUTS
void WizardInputSetRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<WizardInputSetRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.entity_id = StringRef(value.data(), value.size());
      break;
    default:
      break;
  }
}
#endif
#ifdef USE_CRASH_REPORT
uint8_t *CrashReportCore::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const CrashReportCore *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.core);
  for (uint16_t i = 0; i < msg.backtrace_len; i++) {
    pos = ProtoEncode::encode_uint32_force(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.backtrace[i]);
  }
  return pos;
}
uint32_t CrashReportCore::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const CrashReportCore *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.core);
  for (uint16_t i = 0; i < msg.backtrace_len; i++) {
    size += ProtoSize::calc_uint32_force(1, msg.backtrace[i]);
  }
  return size;
}
uint8_t *CrashReportResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const CrashReportResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.flags);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.reason);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.pc);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.cause);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.fault_address);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.build_time);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.crashed_core);
  for (uint16_t i = 0; i < msg.cores_len; i++) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.cores[i]);
  }
  return pos;
}
uint32_t CrashReportResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const CrashReportResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.flags);
  size += ProtoSize::calc_uint32(1, msg.reason);
  size += ProtoSize::calc_uint32(1, msg.pc);
  size += ProtoSize::calc_uint32(1, msg.cause);
  size += ProtoSize::calc_uint32(1, msg.fault_address);
  size += ProtoSize::calc_uint32(1, msg.build_time);
  size += ProtoSize::calc_uint32(1, msg.crashed_core);
  for (uint16_t i = 0; i < msg.cores_len; i++) {
    size += ProtoSize::calc_message_force(1, msg.cores[i].calculate_size());
  }
  return size;
}
#endif
#ifdef USE_BINARY_SENSOR
uint8_t *ListEntitiesBinarySensorResponse::encode_msg(const void *self,
                                                      uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesBinarySensorResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.device_class);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.is_status_binary_sensor);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.icon);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesBinarySensorResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesBinarySensorResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
  size += ProtoSize::calc_bool(1, msg.is_status_binary_sensor);
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *BinarySensorStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BinarySensorStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.missing_state);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
uint32_t BinarySensorStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BinarySensorStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.state);
  size += ProtoSize::calc_bool(1, msg.missing_state);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
#endif
#ifdef USE_COVER
uint8_t *ListEntitiesCoverResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesCoverResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.assumed_state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.supports_position);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.supports_tilt);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_class);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.icon);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 12, msg.supports_stop);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.device_id);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 14, msg.supports_stop_tilt);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 15, msg.supports_toggle);
  return pos;
}
uint32_t ListEntitiesCoverResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesCoverResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
  size += ProtoSize::calc_bool(1, msg.assumed_state);
  size += ProtoSize::calc_bool(1, msg.supports_position);
  size += ProtoSize::calc_bool(1, msg.supports_tilt);
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += msg.entity_category ? 2 : 0;
  size += ProtoSize::calc_bool(1, msg.supports_stop);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_bool(1, msg.supports_stop_tilt);
  size += ProtoSize::calc_bool(1, msg.supports_toggle);
  return size;
}
uint8_t *CoverStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const CoverStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  if (uint32_t raw = float_to_raw(msg.position); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 29, raw);
  }
  if (uint32_t raw = float_to_raw(msg.tilt); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 37, raw);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, static_cast<uint32_t>(msg.current_operation));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.device_id);
#endif
  return pos;
}
uint32_t CoverStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const CoverStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_float(1, msg.position);
  size += ProtoSize::calc_float(1, msg.tilt);
  size += msg.current_operation ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void CoverCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<CoverCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.has_position = value.as_bool();
      break;
    case proto_tag(5, WIRE_TYPE_FIXED32):
      msg.position = value.as_float();
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.has_tilt = value.as_bool();
      break;
    case proto_tag(7, WIRE_TYPE_FIXED32):
      msg.tilt = value.as_float();
      break;
    case proto_tag(8, WIRE_TYPE_VARINT):
      msg.stop = value.as_bool();
      break;
#ifdef USE_DEVICES
    case proto_tag(9, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    case proto_tag(10, WIRE_TYPE_VARINT):
      msg.stop_tilt = value.as_bool();
      break;
    case proto_tag(11, WIRE_TYPE_VARINT):
      msg.toggle = value.as_bool();
      break;
    default:
      break;
  }
}
#endif
#ifdef USE_FAN
uint8_t *ListEntitiesFanResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesFanResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.supports_oscillation);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.supports_speed);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.supports_direction);
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.supported_speed_count);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.icon);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, static_cast<uint32_t>(msg.entity_category));
  for (const char *it : *msg.supported_preset_modes) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 12, it, strlen(it));
  }
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesFanResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesFanResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
  size += ProtoSize::calc_bool(1, msg.supports_oscillation);
  size += ProtoSize::calc_bool(1, msg.supports_speed);
  size += ProtoSize::calc_bool(1, msg.supports_direction);
  size += ProtoSize::calc_int32(1, msg.supported_speed_count);
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += msg.entity_category ? 2 : 0;
  if (!msg.supported_preset_modes->empty()) {
    for (const char *it : *msg.supported_preset_modes) {
      size += ProtoSize::calc_length_force(1, strlen(it));
    }
  }
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *FanStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const FanStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.oscillating);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, static_cast<uint32_t>(msg.direction));
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.speed_level);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.preset_mode);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_id);
#endif
  return pos;
}
uint32_t FanStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const FanStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.state);
  size += ProtoSize::calc_bool(1, msg.oscillating);
  size += msg.direction ? 2 : 0;
  size += ProtoSize::calc_int32(1, msg.speed_level);
  size += ProtoSize::calc_length(1, msg.preset_mode.size());
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void FanCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<FanCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.has_state = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.state = value.as_bool();
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.has_oscillating = value.as_bool();
      break;
    case proto_tag(7, WIRE_TYPE_VARINT):
      msg.oscillating = value.as_bool();
      break;
    case proto_tag(8, WIRE_TYPE_VARINT):
      msg.has_direction = value.as_bool();
      break;
    case proto_tag(9, WIRE_TYPE_VARINT):
      msg.direction = static_cast<enums::FanDirection>(value.as_varint());
      break;
    case proto_tag(10, WIRE_TYPE_VARINT):
      msg.has_speed_level = value.as_bool();
      break;
    case proto_tag(11, WIRE_TYPE_VARINT):
      msg.speed_level = static_cast<int32_t>(value.as_varint());
      break;
    case proto_tag(12, WIRE_TYPE_VARINT):
      msg.has_preset_mode = value.as_bool();
      break;
    case proto_tag(13, WIRE_TYPE_LENGTH_DELIMITED):
      msg.preset_mode = StringRef(value.data(), value.size());
      break;
#ifdef USE_DEVICES
    case proto_tag(14, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_LIGHT
uint8_t *ListEntitiesLightResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesLightResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
  for (const auto &it : *msg.supported_color_modes) {
    pos = ProtoEncode::encode_uint32_force(pos PROTO_ENCODE_DEBUG_ARG, 12, static_cast<uint32_t>(it));
  }
#ifdef USE_LIGHT_BRIGHTNESS
  if (uint32_t raw = float_to_raw(msg.min_mireds); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 77, raw);
  }
#endif
#ifdef USE_LIGHT_BRIGHTNESS
  if (uint32_t raw = float_to_raw(msg.max_mireds); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 85, raw);
  }
#endif
#ifdef USE_LIGHT_EFFECTS
  for (const auto &it : *msg.effects) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 11, it);
  }
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 14, msg.icon);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 15, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 16, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesLightResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesLightResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
  if (!msg.supported_color_modes->empty()) {
    size += msg.supported_color_modes->size() * 2;
  }
#ifdef USE_LIGHT_BRIGHTNESS
  size += ProtoSize::calc_float(1, msg.min_mireds);
#endif
#ifdef USE_LIGHT_BRIGHTNESS
  size += ProtoSize::calc_float(1, msg.max_mireds);
#endif
#ifdef USE_LIGHT_EFFECTS
  if (!msg.effects->empty()) {
    for (const auto &it : *msg.effects) {
      size += ProtoSize::calc_length_force(1, it.size());
    }
  }
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(2, msg.device_id);
#endif
  return size;
}
uint8_t *LightStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const LightStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
  if (uint32_t raw = float_to_raw(msg.brightness); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 29, raw);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, static_cast<uint32_t>(msg.color_mode));
  if (uint32_t raw = float_to_raw(msg.color_brightness); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 85, raw);
  }
  if (uint32_t raw = float_to_raw(msg.red); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 37, raw);
  }
  if (uint32_t raw = float_to_raw(msg.green); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 45, raw);
  }
  if (uint32_t raw = float_to_raw(msg.blue); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 53, raw);
  }
  if (uint32_t raw = float_to_raw(msg.white); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 61, raw);
  }
#ifdef USE_LIGHT_BRIGHTNESS
  if (uint32_t raw = float_to_raw(msg.color_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 69, raw);
  }
#endif
  if (uint32_t raw = float_to_raw(msg.cold_white); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 101, raw);
  }
  if (uint32_t raw = float_to_raw(msg.warm_white); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 109, raw);
  }
#ifdef USE_LIGHT_EFFECTS
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.effect);
#endif
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 14, msg.device_id);
#endif
  return pos;
}
uint32_t LightStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const LightStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.state);
  size += ProtoSize::calc_float(1, msg.brightness);
  size += msg.color_mode ? 2 : 0;
  size += ProtoSize::calc_float(1, msg.color_brightness);
  size += ProtoSize::calc_float(1, msg.red);
  size += ProtoSize::calc_float(1, msg.green);
  size += ProtoSize::calc_float(1, msg.blue);
  size += ProtoSize::calc_float(1, msg.white);
#ifdef USE_LIGHT_BRIGHTNESS
  size += ProtoSize::calc_float(1, msg.color_temperature);
#endif
  size += ProtoSize::calc_float(1, msg.cold_white);
  size += ProtoSize::calc_float(1, msg.warm_white);
#ifdef USE_LIGHT_EFFECTS
  size += ProtoSize::calc_length(1, msg.effect.size());
#endif
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void LightCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<LightCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.has_state = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.state = value.as_bool();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.has_brightness = value.as_bool();
      break;
    case proto_tag(5, WIRE_TYPE_FIXED32):
      msg.brightness = value.as_float();
      break;
    case proto_tag(22, WIRE_TYPE_VARINT):
      msg.has_color_mode = value.as_bool();
      break;
    case proto_tag(23, WIRE_TYPE_VARINT):
      msg.color_mode = static_cast<enums::ColorMode>(value.as_varint());
      break;
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(20, WIRE_TYPE_VARINT):
      msg.has_color_brightness = value.as_bool();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(21, WIRE_TYPE_FIXED32):
      msg.color_brightness = value.as_float();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.has_rgb = value.as_bool();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(7, WIRE_TYPE_FIXED32):
      msg.red = value.as_float();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(8, WIRE_TYPE_FIXED32):
      msg.green = value.as_float();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(9, WIRE_TYPE_FIXED32):
      msg.blue = value.as_float();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(10, WIRE_TYPE_VARINT):
      msg.has_white = value.as_bool();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(11, WIRE_TYPE_FIXED32):
      msg.white = value.as_float();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(12, WIRE_TYPE_VARINT):
      msg.has_color_temperature = value.as_bool();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(13, WIRE_TYPE_FIXED32):
      msg.color_temperature = value.as_float();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(24, WIRE_TYPE_VARINT):
      msg.has_cold_white = value.as_bool();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(25, WIRE_TYPE_FIXED32):
      msg.cold_white = value.as_float();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(26, WIRE_TYPE_VARINT):
      msg.has_warm_white = value.as_bool();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(27, WIRE_TYPE_FIXED32):
      msg.warm_white = value.as_float();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(14, WIRE_TYPE_VARINT):
      msg.has_transition_length = value.as_bool();
      break;
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    case proto_tag(15, WIRE_TYPE_VARINT):
      msg.transition_length = value.as_varint();
      break;
#endif
    case proto_tag(16, WIRE_TYPE_VARINT):
      msg.has_flash_length = value.as_bool();
      break;
    case proto_tag(17, WIRE_TYPE_VARINT):
      msg.flash_length = value.as_varint();
      break;
#ifdef USE_LIGHT_EFFECTS
    case proto_tag(18, WIRE_TYPE_VARINT):
      msg.has_effect = value.as_bool();
      break;
#endif
#ifdef USE_LIGHT_EFFECTS
    case proto_tag(19, WIRE_TYPE_LENGTH_DELIMITED):
      msg.effect = StringRef(value.data(), value.size());
      break;
#endif
#ifdef USE_DEVICES
    case proto_tag(28, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_SENSOR
uint8_t *ListEntitiesSensorResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesSensorResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.unit_of_measurement);
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.accuracy_decimals);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.force_update);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.device_class);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, static_cast<uint32_t>(msg.state_class));
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 12, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 13, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 14, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesSensorResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesSensorResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += !msg.unit_of_measurement.empty() ? 2 + msg.unit_of_measurement.size() : 0;
  size += ProtoSize::calc_int32(1, msg.accuracy_decimals);
  size += ProtoSize::calc_bool(1, msg.force_update);
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
  size += msg.state_class ? 2 : 0;
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint8_t *SensorStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SensorStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  if (uint32_t raw = float_to_raw(msg.state); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, raw);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.missing_state);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint32_t SensorStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SensorStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_float(1, msg.state);
  size += ProtoSize::calc_bool(1, msg.missing_state);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
#endif
#ifdef USE_SWITCH
uint8_t *ListEntitiesSwitchResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesSwitchResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.assumed_state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.device_class);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesSwitchResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesSwitchResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.assumed_state);
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *SwitchStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SwitchStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.device_id);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.missing_state);
  return pos;
}
uint32_t SwitchStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SwitchStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.state);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_bool(1, msg.missing_state);
  return size;
}
void SwitchCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<SwitchCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.state = value.as_bool();
      break;
#ifdef USE_DEVICES
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_TEXT_SENSOR
uint8_t *ListEntitiesTextSensorResponse::encode_msg(const void *self,
                                                    uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesTextSensorResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_class);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesTextSensorResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesTextSensorResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *TextSensorStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const TextSensorStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.missing_state);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
uint32_t TextSensorStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const TextSensorStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_length(1, msg.state.size());
  size += ProtoSize::calc_bool(1, msg.missing_state);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
#endif
void SubscribeLogsRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<SubscribeLogsRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.level = static_cast<enums::LogLevel>(value.as_varint());
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.dump_config = value.as_bool();
      break;
    default:
      break;
  }
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint8_t *SubscribeLogsResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SubscribeLogsResponse *>(self);
  pos = ProtoEncode::encode_uint32_force(pos PROTO_ENCODE_DEBUG_ARG, 1, static_cast<uint32_t>(msg.level));
  pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 26);
  pos = ProtoEncode::encode_varint_raw(pos PROTO_ENCODE_DEBUG_ARG, msg.message_len_);
  pos = ProtoEncode::encode_raw(pos PROTO_ENCODE_DEBUG_ARG, msg.message_ptr_, msg.message_len_);
  return pos;
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint32_t SubscribeLogsResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SubscribeLogsResponse *>(self);
  uint32_t size = 0;
  size += 2;
  size += ProtoSize::calc_length_force(1, msg.message_len_);
  return size;
}
#ifdef USE_API_NOISE
void NoiseEncryptionSetKeyRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                proto_varint_value_t scalar) {
  auto &msg = *static_cast<NoiseEncryptionSetKeyRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.key = value.data();
      msg.key_len = value.size();
      break;
    default:
      break;
  }
}
uint8_t *NoiseEncryptionSetKeyResponse::encode_msg(const void *self,
                                                   uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const NoiseEncryptionSetKeyResponse *>(self);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.success);
  return pos;
}
uint32_t NoiseEncryptionSetKeyResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const NoiseEncryptionSetKeyResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_bool(1, msg.success);
  return size;
}
#endif
#ifdef USE_API_HOMEASSISTANT_SERVICES
uint8_t *HomeassistantServiceMap::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const HomeassistantServiceMap *>(self);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.key);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.value);
  return pos;
}
uint32_t HomeassistantServiceMap::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const HomeassistantServiceMap *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.key.size());
  size += ProtoSize::calc_length(1, msg.value.size());
  return size;
}
uint8_t *HomeassistantActionRequest::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const HomeassistantActionRequest *>(self);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.service);
  for (auto &it : msg.data) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 2, it);
  }
  for (auto &it : msg.data_template) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 3, it);
  }
  for (auto &it : msg.variables) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 4, it);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.is_event);
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.call_id);
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.wants_response);
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.response_template);
#endif
  return pos;
}
uint32_t HomeassistantActionRequest::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const HomeassistantActionRequest *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.service.size());
  if (!msg.data.empty()) {
    for (const auto &it : msg.data) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
  if (!msg.data_template.empty()) {
    for (const auto &it : msg.data_template) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
  if (!msg.variables.empty()) {
    for (const auto &it : msg.variables) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
  size += ProtoSize::calc_bool(1, msg.is_event);
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  size += ProtoSize::calc_uint32(1, msg.call_id);
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
  size += ProtoSize::calc_bool(1, msg.wants_response);
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
  size += ProtoSize::calc_length(1, msg.response_template.size());
#endif
  return size;
}
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
void HomeassistantActionResponse::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                               proto_varint_value_t scalar) {
  auto &msg = *static_cast<HomeassistantActionResponse *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.call_id = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.success = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.error_message = StringRef(value.data(), value.size());
      break;
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES_JSON
    case proto_tag(4, WIRE_TYPE_LENGTH_DELIMITED):
      msg.response_data = value.data();
      msg.response_data_len = value.size();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_API_HOMEASSISTANT_STATES
uint8_t *SubscribeHomeAssistantStateResponse::encode_msg(const void *self,
                                                         uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SubscribeHomeAssistantStateResponse *>(self);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.entity_id);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.attribute);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.once);
  return pos;
}
uint32_t SubscribeHomeAssistantStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SubscribeHomeAssistantStateResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.entity_id.size());
  size += ProtoSize::calc_length(1, msg.attribute.size());
  size += ProtoSize::calc_bool(1, msg.once);
  return size;
}
void HomeAssistantStateResponse::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                              proto_varint_value_t scalar) {
  auto &msg = *static_cast<HomeAssistantStateResponse *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.entity_id = StringRef(value.data(), value.size());
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.state = StringRef(value.data(), value.size());
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.attribute = StringRef(value.data(), value.size());
      break;
    default:
      break;
  }
}
#endif
void DSTRule::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<DSTRule *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.time_seconds = decode_zigzag32(static_cast<uint32_t>(value.as_varint()));
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.day = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.type = static_cast<enums::DSTRuleType>(value.as_varint());
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.month = value.as_varint();
      break;
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.week = value.as_varint();
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.day_of_week = value.as_varint();
      break;
    default:
      break;
  }
}
void ParsedTimezone::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<ParsedTimezone *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.std_offset_seconds = decode_zigzag32(static_cast<uint32_t>(value.as_varint()));
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.dst_offset_seconds = decode_zigzag32(static_cast<uint32_t>(value.as_varint()));
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      value.decode_to_message(msg.dst_start);
      break;
    case proto_tag(4, WIRE_TYPE_LENGTH_DELIMITED):
      value.decode_to_message(msg.dst_end);
      break;
    default:
      break;
  }
}
void GetTimeResponse::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<GetTimeResponse *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.epoch_seconds = value.as_fixed32();
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      value.decode_to_message(msg.parsed_timezone);
      msg.has_parsed_timezone = true;
      break;
    default:
      break;
  }
}
#ifdef USE_API_USER_DEFINED_ACTIONS
uint8_t *ListEntitiesServicesArgument::encode_msg(const void *self,
                                                  uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesServicesArgument *>(self);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.name);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.type));
#ifdef USE_API_USER_DEFINED_ACTION_METADATA
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.description);
#endif
#ifdef USE_API_USER_DEFINED_ACTION_METADATA
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.example);
#endif
#ifdef USE_API_USER_DEFINED_ACTION_OPTIONAL_ARGS
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.optional);
#endif
#ifdef USE_API_USER_DEFINED_ACTION_OPTIONAL_ARGS
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.default_value);
#endif
  return pos;
}
uint32_t ListEntitiesServicesArgument::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesServicesArgument *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.name.size());
  size += msg.type ? 2 : 0;
#ifdef USE_API_USER_DEFINED_ACTION_METADATA
  size += ProtoSize::calc_length(1, msg.description.size());
#endif
#ifdef USE_API_USER_DEFINED_ACTION_METADATA
  size += ProtoSize::calc_length(1, msg.example.size());
#endif
#ifdef USE_API_USER_DEFINED_ACTION_OPTIONAL_ARGS
  size += ProtoSize::calc_bool(1, msg.optional);
#endif
#ifdef USE_API_USER_DEFINED_ACTION_OPTIONAL_ARGS
  size += ProtoSize::calc_length(1, msg.default_value.size());
#endif
  return size;
}
uint8_t *ListEntitiesServicesResponse::encode_msg(const void *self,
                                                  uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesServicesResponse *>(self);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.name);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  for (auto &it : msg.args) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 3, it);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, static_cast<uint32_t>(msg.supports_response));
#ifdef USE_API_USER_DEFINED_ACTION_METADATA
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.description);
#endif
  return pos;
}
uint32_t ListEntitiesServicesResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesServicesResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.name.size());
  size += 5;
  if (!msg.args.empty()) {
    for (const auto &it : msg.args) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
  size += msg.supports_response ? 2 : 0;
#ifdef USE_API_USER_DEFINED_ACTION_METADATA
  size += ProtoSize::calc_length(1, msg.description.size());
#endif
  return size;
}
void ExecuteServiceArgument::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<ExecuteServiceArgument *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.bool_ = value.as_bool();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.legacy_int = static_cast<int32_t>(value.as_varint());
      break;
    case proto_tag(3, WIRE_TYPE_FIXED32):
      msg.float_ = value.as_float();
      break;
    case proto_tag(4, WIRE_TYPE_LENGTH_DELIMITED):
      msg.string_ = StringRef(value.data(), value.size());
      break;
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.int_ = decode_zigzag32(static_cast<uint32_t>(value.as_varint()));
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.bool_array.push_back(value.as_bool());
      break;
    case proto_tag(7, WIRE_TYPE_VARINT):
      msg.int_array.push_back(decode_zigzag32(static_cast<uint32_t>(value.as_varint())));
      break;
    case proto_tag(8, WIRE_TYPE_FIXED32):
      msg.float_array.push_back(value.as_float());
      break;
    case proto_tag(9, WIRE_TYPE_LENGTH_DELIMITED):
      msg.string_array.push_back(value.as_string());
      break;
    default:
      break;
  }
}
void ExecuteServiceArgument::decode(const uint8_t *buffer, size_t length) {
  static constexpr uint16_t TAGS[] PROGMEM = {proto_tag(6, WIRE_TYPE_VARINT), proto_tag(7, WIRE_TYPE_VARINT),
                                              proto_tag(8, WIRE_TYPE_FIXED32),
                                              proto_tag(9, WIRE_TYPE_LENGTH_DELIMITED)};
  uint32_t counts[4];
  ProtoDecodableMessage::count_repeated_fields(buffer, length, TAGS, counts, 4);
  this->bool_array.init(counts[0]);
  this->int_array.init(counts[1]);
  this->float_array.init(counts[2]);
  this->string_array.init(counts[3]);
  ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);
}
void ExecuteServiceRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<ExecuteServiceRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      value.decode_to_message(msg.args.emplace_back());
      break;
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.call_id = value.as_varint();
      break;
#endif
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.return_response = value.as_bool();
      break;
#endif
    default:
      break;
  }
}
void ExecuteServiceRequest::decode(const uint8_t *buffer, size_t length) {
  static constexpr uint16_t TAGS[] PROGMEM = {proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED)};
  uint32_t counts[1];
  ProtoDecodableMessage::count_repeated_fields(buffer, length, TAGS, counts, 1);
  this->args.init(counts[0]);
  ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);
}
#endif
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
uint8_t *ExecuteServiceResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ExecuteServiceResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.call_id);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.success);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.error_message);
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.response_data, msg.response_data_len);
#endif
  return pos;
}
uint32_t ExecuteServiceResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ExecuteServiceResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.call_id);
  size += ProtoSize::calc_bool(1, msg.success);
  size += ProtoSize::calc_length(1, msg.error_message.size());
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
  size += ProtoSize::calc_length(1, msg.response_data_len);
#endif
  return size;
}
#endif
#ifdef USE_CAMERA
uint8_t *ListEntitiesCameraResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesCameraResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.icon);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesCameraResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesCameraResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *CameraImageResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const CameraImageResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.data_ptr_, msg.data_len_);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.done);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
uint32_t CameraImageResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const CameraImageResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_length(1, msg.data_len_);
  size += ProtoSize::calc_bool(1, msg.done);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void CameraImageRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<CameraImageRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.single = value.as_bool();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.stream = value.as_bool();
      break;
    default:
      break;
  }
}
#endif
#ifdef USE_CLIMATE
uint8_t *ListEntitiesClimateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesClimateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.supports_current_temperature);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.supports_two_point_target_temperature);
  for (const auto &it : *msg.supported_modes) {
    pos = ProtoEncode::encode_uint32_force(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(it));
  }
  if (uint32_t raw = float_to_raw(msg.visual_min_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 69, raw);
  }
  if (uint32_t raw = float_to_raw(msg.visual_max_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 77, raw);
  }
  if (uint32_t raw = float_to_raw(msg.visual_target_temperature_step); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 85, raw);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 12, msg.supports_action);
  for (const auto &it : *msg.supported_fan_modes) {
    pos = ProtoEncode::encode_uint32_force(pos PROTO_ENCODE_DEBUG_ARG, 13, static_cast<uint32_t>(it));
  }
  for (const auto &it : *msg.supported_swing_modes) {
    pos = ProtoEncode::encode_uint32_force(pos PROTO_ENCODE_DEBUG_ARG, 14, static_cast<uint32_t>(it));
  }
  for (const char *it : *msg.supported_custom_fan_modes) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 15, it, strlen(it));
  }
  for (const auto &it : *msg.supported_presets) {
    pos = ProtoEncode::encode_uint32_force(pos PROTO_ENCODE_DEBUG_ARG, 16, static_cast<uint32_t>(it));
  }
  for (const char *it : *msg.supported_custom_presets) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 17, it, strlen(it));
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 18, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 19, msg.icon);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 20, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_float(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.visual_current_temperature_step);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 22, msg.supports_current_humidity);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 23, msg.supports_target_humidity);
  pos = ProtoEncode::encode_float(pos PROTO_ENCODE_DEBUG_ARG, 24, msg.visual_min_humidity);
  pos = ProtoEncode::encode_float(pos PROTO_ENCODE_DEBUG_ARG, 25, msg.visual_max_humidity);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.device_id);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 27, msg.feature_flags);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 28, static_cast<uint32_t>(msg.temperature_unit));
  return pos;
}
uint32_t ListEntitiesClimateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesClimateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
  size += ProtoSize::calc_bool(1, msg.supports_current_temperature);
  size += ProtoSize::calc_bool(1, msg.supports_two_point_target_temperature);
  if (!msg.supported_modes->empty()) {
    size += msg.supported_modes->size() * 2;
  }
  size += ProtoSize::calc_float(1, msg.visual_min_temperature);
  size += ProtoSize::calc_float(1, msg.visual_max_temperature);
  size += ProtoSize::calc_float(1, msg.visual_target_temperature_step);
  size += ProtoSize::calc_bool(1, msg.supports_action);
  if (!msg.supported_fan_modes->empty()) {
    size += msg.supported_fan_modes->size() * 2;
  }
  if (!msg.supported_swing_modes->empty()) {
    size += msg.supported_swing_modes->size() * 2;
  }
  if (!msg.supported_custom_fan_modes->empty()) {
    for (const char *it : *msg.supported_custom_fan_modes) {
      size += ProtoSize::calc_length_force(1, strlen(it));
    }
  }
  if (!msg.supported_presets->empty()) {
    size += msg.supported_presets->size() * 3;
  }
  if (!msg.supported_custom_presets->empty()) {
    for (const char *it : *msg.supported_custom_presets) {
      size += ProtoSize::calc_length_force(2, strlen(it));
    }
  }
  size += ProtoSize::calc_bool(2, msg.disabled_by_default);
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 3 + msg.icon.size() : 0;
#endif
  size += msg.entity_category ? 3 : 0;
  size += ProtoSize::calc_float(2, msg.visual_current_temperature_step);
  size += ProtoSize::calc_bool(2, msg.supports_current_humidity);
  size += ProtoSize::calc_bool(2, msg.supports_target_humidity);
  size += ProtoSize::calc_float(2, msg.visual_min_humidity);
  size += ProtoSize::calc_float(2, msg.visual_max_humidity);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(2, msg.device_id);
#endif
  size += ProtoSize::calc_uint32(2, msg.feature_flags);
  size += msg.temperature_unit ? 3 : 0;
  return size;
}
uint8_t *ClimateStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ClimateStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.mode));
  if (uint32_t raw = float_to_raw(msg.current_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 29, raw);
  }
  if (uint32_t raw = float_to_raw(msg.target_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 37, raw);
  }
  if (uint32_t raw = float_to_raw(msg.target_temperature_low); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 45, raw);
  }
  if (uint32_t raw = float_to_raw(msg.target_temperature_high); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 53, raw);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, static_cast<uint32_t>(msg.action));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, static_cast<uint32_t>(msg.fan_mode));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, static_cast<uint32_t>(msg.swing_mode));
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.custom_fan_mode);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 12, static_cast<uint32_t>(msg.preset));
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.custom_preset);
  if (uint32_t raw = float_to_raw(msg.current_humidity); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 117, raw);
  }
  if (uint32_t raw = float_to_raw(msg.target_humidity); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 125, raw);
  }
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 16, msg.device_id);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 17, msg.missing_state);
  return pos;
}
uint32_t ClimateStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ClimateStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += msg.mode ? 2 : 0;
  size += ProtoSize::calc_float(1, msg.current_temperature);
  size += ProtoSize::calc_float(1, msg.target_temperature);
  size += ProtoSize::calc_float(1, msg.target_temperature_low);
  size += ProtoSize::calc_float(1, msg.target_temperature_high);
  size += msg.action ? 2 : 0;
  size += msg.fan_mode ? 2 : 0;
  size += msg.swing_mode ? 2 : 0;
  size += ProtoSize::calc_length(1, msg.custom_fan_mode.size());
  size += msg.preset ? 2 : 0;
  size += ProtoSize::calc_length(1, msg.custom_preset.size());
  size += ProtoSize::calc_float(1, msg.current_humidity);
  size += ProtoSize::calc_float(1, msg.target_humidity);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(2, msg.device_id);
#endif
  size += ProtoSize::calc_bool(2, msg.missing_state);
  return size;
}
void ClimateCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<ClimateCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.has_mode = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.mode = static_cast<enums::ClimateMode>(value.as_varint());
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.has_target_temperature = value.as_bool();
      break;
    case proto_tag(5, WIRE_TYPE_FIXED32):
      msg.target_temperature = value.as_float();
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.has_target_temperature_low = value.as_bool();
      break;
    case proto_tag(7, WIRE_TYPE_FIXED32):
      msg.target_temperature_low = value.as_float();
      break;
    case proto_tag(8, WIRE_TYPE_VARINT):
      msg.has_target_temperature_high = value.as_bool();
      break;
    case proto_tag(9, WIRE_TYPE_FIXED32):
      msg.target_temperature_high = value.as_float();
      break;
    case proto_tag(12, WIRE_TYPE_VARINT):
      msg.has_fan_mode = value.as_bool();
      break;
    case proto_tag(13, WIRE_TYPE_VARINT):
      msg.fan_mode = static_cast<enums::ClimateFanMode>(value.as_varint());
      break;
    case proto_tag(14, WIRE_TYPE_VARINT):
      msg.has_swing_mode = value.as_bool();
      break;
    case proto_tag(15, WIRE_TYPE_VARINT):
      msg.swing_mode = static_cast<enums::ClimateSwingMode>(value.as_varint());
      break;
    case proto_tag(16, WIRE_TYPE_VARINT):
      msg.has_custom_fan_mode = value.as_bool();
      break;
    case proto_tag(17, WIRE_TYPE_LENGTH_DELIMITED):
      msg.custom_fan_mode = StringRef(value.data(), value.size());
      break;
    case proto_tag(18, WIRE_TYPE_VARINT):
      msg.has_preset = value.as_bool();
      break;
    case proto_tag(19, WIRE_TYPE_VARINT):
      msg.preset = static_cast<enums::ClimatePreset>(value.as_varint());
      break;
    case proto_tag(20, WIRE_TYPE_VARINT):
      msg.has_custom_preset = value.as_bool();
      break;
    case proto_tag(21, WIRE_TYPE_LENGTH_DELIMITED):
      msg.custom_preset = StringRef(value.data(), value.size());
      break;
    case proto_tag(22, WIRE_TYPE_VARINT):
      msg.has_target_humidity = value.as_bool();
      break;
    case proto_tag(23, WIRE_TYPE_FIXED32):
      msg.target_humidity = value.as_float();
      break;
#ifdef USE_DEVICES
    case proto_tag(24, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_WATER_HEATER
uint8_t *ListEntitiesWaterHeaterResponse::encode_msg(const void *self,
                                                     uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesWaterHeaterResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.device_id);
#endif
  if (uint32_t raw = float_to_raw(msg.min_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 69, raw);
  }
  if (uint32_t raw = float_to_raw(msg.max_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 77, raw);
  }
  if (uint32_t raw = float_to_raw(msg.target_temperature_step); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 85, raw);
  }
  for (const auto &it : *msg.supported_modes) {
    pos = ProtoEncode::encode_uint32_force(pos PROTO_ENCODE_DEBUG_ARG, 11, static_cast<uint32_t>(it));
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 12, msg.supported_features);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 13, static_cast<uint32_t>(msg.temperature_unit));
  return pos;
}
uint32_t ListEntitiesWaterHeaterResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesWaterHeaterResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_float(1, msg.min_temperature);
  size += ProtoSize::calc_float(1, msg.max_temperature);
  size += ProtoSize::calc_float(1, msg.target_temperature_step);
  if (!msg.supported_modes->empty()) {
    size += msg.supported_modes->size() * 2;
  }
  size += ProtoSize::calc_uint32(1, msg.supported_features);
  size += msg.temperature_unit ? 2 : 0;
  return size;
}
uint8_t *WaterHeaterStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const WaterHeaterStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  if (uint32_t raw = float_to_raw(msg.current_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, raw);
  }
  if (uint32_t raw = float_to_raw(msg.target_temperature); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 29, raw);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, static_cast<uint32_t>(msg.mode));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.device_id);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.state);
  if (uint32_t raw = float_to_raw(msg.target_temperature_low); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 61, raw);
  }
  if (uint32_t raw = float_to_raw(msg.target_temperature_high); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 69, raw);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.missing_state);
  return pos;
}
uint32_t WaterHeaterStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const WaterHeaterStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_float(1, msg.current_temperature);
  size += ProtoSize::calc_float(1, msg.target_temperature);
  size += msg.mode ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_uint32(1, msg.state);
  size += ProtoSize::calc_float(1, msg.target_temperature_low);
  size += ProtoSize::calc_float(1, msg.target_temperature_high);
  size += ProtoSize::calc_bool(1, msg.missing_state);
  return size;
}
void WaterHeaterCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                             proto_varint_value_t scalar) {
  auto &msg = *static_cast<WaterHeaterCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.has_fields = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.mode = static_cast<enums::WaterHeaterMode>(value.as_varint());
      break;
    case proto_tag(4, WIRE_TYPE_FIXED32):
      msg.target_temperature = value.as_float();
      break;
#ifdef USE_DEVICES
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.state = value.as_varint();
      break;
    case proto_tag(7, WIRE_TYPE_FIXED32):
      msg.target_temperature_low = value.as_float();
      break;
    case proto_tag(8, WIRE_TYPE_FIXED32):
      msg.target_temperature_high = value.as_float();
      break;
    default:
      break;
  }
}
#endif
#ifdef USE_NUMBER
uint8_t *ListEntitiesNumberResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesNumberResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  if (uint32_t raw = float_to_raw(msg.min_value); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 53, raw);
  }
  if (uint32_t raw = float_to_raw(msg.max_value); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 61, raw);
  }
  if (uint32_t raw = float_to_raw(msg.step); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 69, raw);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.unit_of_measurement);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 12, static_cast<uint32_t>(msg.mode));
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.device_class);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 14, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesNumberResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesNumberResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_float(1, msg.min_value);
  size += ProtoSize::calc_float(1, msg.max_value);
  size += ProtoSize::calc_float(1, msg.step);
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += !msg.unit_of_measurement.empty() ? 2 + msg.unit_of_measurement.size() : 0;
  size += msg.mode ? 2 : 0;
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *NumberStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const NumberStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  if (uint32_t raw = float_to_raw(msg.state); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, raw);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.missing_state);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
uint32_t NumberStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const NumberStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_float(1, msg.state);
  size += ProtoSize::calc_bool(1, msg.missing_state);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void NumberCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<NumberCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_FIXED32):
      msg.state = value.as_float();
      break;
#ifdef USE_DEVICES
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_SELECT
uint8_t *ListEntitiesSelectResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesSelectResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  for (const char *it : *msg.options) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 6, it, strlen(it));
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesSelectResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesSelectResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  if (!msg.options->empty()) {
    for (const char *it : *msg.options) {
      size += ProtoSize::calc_length_force(1, strlen(it));
    }
  }
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *SelectStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SelectStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.missing_state);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
uint32_t SelectStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SelectStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_length(1, msg.state.size());
  size += ProtoSize::calc_bool(1, msg.missing_state);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void SelectCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<SelectCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.state = StringRef(value.data(), value.size());
      break;
#ifdef USE_DEVICES
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_SIREN
uint8_t *ListEntitiesSirenResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesSirenResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  for (const char *it : *msg.tones) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 7, it, strlen(it));
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.supports_duration);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.supports_volume);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesSirenResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesSirenResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  if (!msg.tones->empty()) {
    for (const char *it : *msg.tones) {
      size += ProtoSize::calc_length_force(1, strlen(it));
    }
  }
  size += ProtoSize::calc_bool(1, msg.supports_duration);
  size += ProtoSize::calc_bool(1, msg.supports_volume);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *SirenStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SirenStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.device_id);
#endif
  return pos;
}
uint32_t SirenStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SirenStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.state);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void SirenCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<SirenCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.has_state = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.state = value.as_bool();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.has_tone = value.as_bool();
      break;
    case proto_tag(5, WIRE_TYPE_LENGTH_DELIMITED):
      msg.tone = StringRef(value.data(), value.size());
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.has_duration = value.as_bool();
      break;
    case proto_tag(7, WIRE_TYPE_VARINT):
      msg.duration = value.as_varint();
      break;
    case proto_tag(8, WIRE_TYPE_VARINT):
      msg.has_volume = value.as_bool();
      break;
    case proto_tag(9, WIRE_TYPE_FIXED32):
      msg.volume = value.as_float();
      break;
#ifdef USE_DEVICES
    case proto_tag(10, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_LOCK
uint8_t *ListEntitiesLockResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesLockResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.assumed_state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.supports_open);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.requires_code);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.code_format);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 12, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesLockResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesLockResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += ProtoSize::calc_bool(1, msg.assumed_state);
  size += ProtoSize::calc_bool(1, msg.supports_open);
  size += ProtoSize::calc_bool(1, msg.requires_code);
  size += ProtoSize::calc_length(1, msg.code_format.size());
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *LockStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const LockStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.state));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.device_id);
#endif
  return pos;
}
uint32_t LockStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const LockStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += msg.state ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void LockCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<LockCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.command = static_cast<enums::LockCommand>(value.as_varint());
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.has_code = value.as_bool();
      break;
    case proto_tag(4, WIRE_TYPE_LENGTH_DELIMITED):
      msg.code = StringRef(value.data(), value.size());
      break;
#ifdef USE_DEVICES
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_BUTTON
uint8_t *ListEntitiesButtonResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesButtonResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_class);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesButtonResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesButtonResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void ButtonCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<ButtonCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
#ifdef USE_DEVICES
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_MEDIA_PLAYER
uint8_t *MediaPlayerSupportedFormat::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const MediaPlayerSupportedFormat *>(self);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.format);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.sample_rate);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.num_channels);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, static_cast<uint32_t>(msg.purpose));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.sample_bytes);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.bitrate);
  return pos;
}
uint32_t MediaPlayerSupportedFormat::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const MediaPlayerSupportedFormat *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.format.size());
  size += ProtoSize::calc_uint32(1, msg.sample_rate);
  size += ProtoSize::calc_uint32(1, msg.num_channels);
  size += msg.purpose ? 2 : 0;
  size += ProtoSize::calc_uint32(1, msg.sample_bytes);
  size += ProtoSize::calc_uint32(1, msg.bitrate);
  return size;
}
uint8_t *ListEntitiesMediaPlayerResponse::encode_msg(const void *self,
                                                     uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesMediaPlayerResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  for (auto &it : msg.supported_formats) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 9, it);
  }
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.device_id);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.feature_flags);
  return pos;
}
uint32_t ListEntitiesMediaPlayerResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesMediaPlayerResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  if (!msg.supported_formats.empty()) {
    for (const auto &it : msg.supported_formats) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_uint32(1, msg.feature_flags);
  return size;
}
uint8_t *MediaPlayerStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const MediaPlayerStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.state));
  if (uint32_t raw = float_to_raw(msg.volume); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 29, raw);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.muted);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.device_id);
#endif
  return pos;
}
uint32_t MediaPlayerStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const MediaPlayerStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += msg.state ? 2 : 0;
  size += ProtoSize::calc_float(1, msg.volume);
  size += ProtoSize::calc_bool(1, msg.muted);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void MediaPlayerCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                             proto_varint_value_t scalar) {
  auto &msg = *static_cast<MediaPlayerCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.has_command = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.command = static_cast<enums::MediaPlayerCommand>(value.as_varint());
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.has_volume = value.as_bool();
      break;
    case proto_tag(5, WIRE_TYPE_FIXED32):
      msg.volume = value.as_float();
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.has_media_url = value.as_bool();
      break;
    case proto_tag(7, WIRE_TYPE_LENGTH_DELIMITED):
      msg.media_url = StringRef(value.data(), value.size());
      break;
    case proto_tag(8, WIRE_TYPE_VARINT):
      msg.has_announcement = value.as_bool();
      break;
    case proto_tag(9, WIRE_TYPE_VARINT):
      msg.announcement = value.as_bool();
      break;
#ifdef USE_DEVICES
    case proto_tag(10, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_BLUETOOTH_PROXY
void SubscribeBluetoothLEAdvertisementsRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                             proto_varint_value_t scalar) {
  auto &msg = *static_cast<SubscribeBluetoothLEAdvertisementsRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.flags = value.as_varint();
      break;
    default:
      break;
  }
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint8_t *BluetoothLERawAdvertisementsResponse::encode_msg(const void *self,
                                                          uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothLERawAdvertisementsResponse *>(self);
  for (uint16_t i = 0; i < msg.advertisements_len; i++) {
    auto &sub_msg = msg.advertisements[i];
    pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 10);
    uint8_t *len_pos = pos;
    pos = ProtoEncode::reserve_byte(pos PROTO_ENCODE_DEBUG_ARG);
    pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 8);
    pos = ProtoEncode::encode_varint_raw_48bit(pos PROTO_ENCODE_DEBUG_ARG, sub_msg.address);
    pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 16);
    pos = ProtoEncode::encode_varint_raw_short(pos PROTO_ENCODE_DEBUG_ARG, encode_zigzag32(sub_msg.rssi));
    if (sub_msg.address_type) {
      pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 24);
      pos = ProtoEncode::encode_varint_raw(pos PROTO_ENCODE_DEBUG_ARG, sub_msg.address_type);
    }
    pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 34);
    pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, static_cast<uint8_t>(sub_msg.data_len));
    pos = ProtoEncode::encode_raw(pos PROTO_ENCODE_DEBUG_ARG, sub_msg.data, sub_msg.data_len);
    *len_pos = static_cast<uint8_t>(pos - len_pos - 1);
  }
  return pos;
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint32_t BluetoothLERawAdvertisementsResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothLERawAdvertisementsResponse *>(self);
  uint32_t size = 0;
  for (uint16_t i = 0; i < msg.advertisements_len; i++) {
    auto &sub_msg = msg.advertisements[i];
    size += 2;
    size += ProtoSize::calc_uint64_48bit_force(1, sub_msg.address);
    size += ProtoSize::calc_sint32_force(1, sub_msg.rssi);
    size += sub_msg.address_type ? 2 : 0;
    size += 2 + sub_msg.data_len;
  }
  return size;
}
#endif
#ifdef USE_BLUETOOTH_PROXY_CONNECTIONS
void BluetoothDeviceRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothDeviceRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.address = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.request_type = static_cast<enums::BluetoothDeviceRequestType>(value.as_varint());
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.has_address_type = value.as_bool();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.address_type = value.as_varint();
      break;
    default:
      break;
  }
}
uint8_t *BluetoothDeviceConnectionResponse::encode_msg(const void *self,
                                                       uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothDeviceConnectionResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.connected);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.mtu);
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.error);
  return pos;
}
uint32_t BluetoothDeviceConnectionResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothDeviceConnectionResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_bool(1, msg.connected);
  size += ProtoSize::calc_uint32(1, msg.mtu);
  size += ProtoSize::calc_int32(1, msg.error);
  return size;
}
void BluetoothGATTGetServicesRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                   proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothGATTGetServicesRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.address = value.as_varint();
      break;
    default:
      break;
  }
}
uint8_t *BluetoothGATTDescriptor::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTDescriptor *>(self);
  if (msg.uuid[0] != 0 || msg.uuid[1] != 0) {
    pos = ProtoEncode::encode_uint64_force(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.uuid[0]);
    pos = ProtoEncode::encode_uint64_force(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.uuid[1]);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.handle);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.short_uuid);
  return pos;
}
uint32_t BluetoothGATTDescriptor::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTDescriptor *>(self);
  uint32_t size = 0;
  if (msg.uuid[0] != 0 || msg.uuid[1] != 0) {
    size += ProtoSize::calc_uint64_force(1, msg.uuid[0]);
    size += ProtoSize::calc_uint64_force(1, msg.uuid[1]);
  }
  size += ProtoSize::calc_uint32(1, msg.handle);
  size += ProtoSize::calc_uint32(1, msg.short_uuid);
  return size;
}
uint8_t *BluetoothGATTCharacteristic::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTCharacteristic *>(self);
  if (msg.uuid[0] != 0 || msg.uuid[1] != 0) {
    pos = ProtoEncode::encode_uint64_force(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.uuid[0]);
    pos = ProtoEncode::encode_uint64_force(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.uuid[1]);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.handle);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.properties);
  for (auto &it : msg.descriptors) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 4, it);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.short_uuid);
  return pos;
}
uint32_t BluetoothGATTCharacteristic::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTCharacteristic *>(self);
  uint32_t size = 0;
  if (msg.uuid[0] != 0 || msg.uuid[1] != 0) {
    size += ProtoSize::calc_uint64_force(1, msg.uuid[0]);
    size += ProtoSize::calc_uint64_force(1, msg.uuid[1]);
  }
  size += ProtoSize::calc_uint32(1, msg.handle);
  size += ProtoSize::calc_uint32(1, msg.properties);
  if (!msg.descriptors.empty()) {
    for (const auto &it : msg.descriptors) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
  size += ProtoSize::calc_uint32(1, msg.short_uuid);
  return size;
}
uint8_t *BluetoothGATTService::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTService *>(self);
  if (msg.uuid[0] != 0 || msg.uuid[1] != 0) {
    pos = ProtoEncode::encode_uint64_force(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.uuid[0]);
    pos = ProtoEncode::encode_uint64_force(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.uuid[1]);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.handle);
  for (auto &it : msg.characteristics) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 3, it);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.short_uuid);
  return pos;
}
uint32_t BluetoothGATTService::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTService *>(self);
  uint32_t size = 0;
  if (msg.uuid[0] != 0 || msg.uuid[1] != 0) {
    size += ProtoSize::calc_uint64_force(1, msg.uuid[0]);
    size += ProtoSize::calc_uint64_force(1, msg.uuid[1]);
  }
  size += ProtoSize::calc_uint32(1, msg.handle);
  if (!msg.characteristics.empty()) {
    for (const auto &it : msg.characteristics) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
  size += ProtoSize::calc_uint32(1, msg.short_uuid);
  return size;
}
uint8_t *BluetoothGATTGetServicesResponse::encode_msg(const void *self,
                                                      uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTGetServicesResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  for (auto &it : msg.services) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 2, it);
  }
  return pos;
}
uint32_t BluetoothGATTGetServicesResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTGetServicesResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  if (!msg.services.empty()) {
    for (const auto &it : msg.services) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
  return size;
}
uint8_t *BluetoothGATTGetServicesDoneResponse::encode_msg(const void *self,
                                                          uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTGetServicesDoneResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  return pos;
}
uint32_t BluetoothGATTGetServicesDoneResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTGetServicesDoneResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  return size;
}
void BluetoothGATTReadRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                            proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothGATTReadRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.address = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.handle = value.as_varint();
      break;
    default:
      break;
  }
}
uint8_t *BluetoothGATTReadResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTReadResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.handle);
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.data_ptr_, msg.data_len_);
  return pos;
}
uint32_t BluetoothGATTReadResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTReadResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_uint32(1, msg.handle);
  size += ProtoSize::calc_length(1, msg.data_len_);
  return size;
}
void BluetoothGATTWriteRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                             proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothGATTWriteRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.address = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.handle = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.response = value.as_bool();
      break;
    case proto_tag(4, WIRE_TYPE_LENGTH_DELIMITED):
      msg.data = value.data();
      msg.data_len = value.size();
      break;
    default:
      break;
  }
}
void BluetoothGATTReadDescriptorRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                      proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothGATTReadDescriptorRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.address = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.handle = value.as_varint();
      break;
    default:
      break;
  }
}
void BluetoothGATTWriteDescriptorRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                       proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothGATTWriteDescriptorRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.address = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.handle = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.data = value.data();
      msg.data_len = value.size();
      break;
    default:
      break;
  }
}
void BluetoothGATTNotifyRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                              proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothGATTNotifyRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.address = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.handle = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.enable = value.as_bool();
      break;
    default:
      break;
  }
}
uint8_t *BluetoothGATTNotifyDataResponse::encode_msg(const void *self,
                                                     uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTNotifyDataResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.handle);
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.data_ptr_, msg.data_len_);
  return pos;
}
uint32_t BluetoothGATTNotifyDataResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTNotifyDataResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_uint32(1, msg.handle);
  size += ProtoSize::calc_length(1, msg.data_len_);
  return size;
}
uint8_t *BluetoothConnectionsFreeResponse::encode_msg(const void *self,
                                                      uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothConnectionsFreeResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.free);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.limit);
  for (const auto &it : msg.allocated) {
    if (it != 0) {
      pos = ProtoEncode::encode_uint64_force(pos PROTO_ENCODE_DEBUG_ARG, 3, it);
    }
  }
  return pos;
}
uint32_t BluetoothConnectionsFreeResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothConnectionsFreeResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.free);
  size += ProtoSize::calc_uint32(1, msg.limit);
  for (const auto &it : msg.allocated) {
    if (it != 0) {
      size += ProtoSize::calc_uint64_force(1, it);
    }
  }
  return size;
}
uint8_t *BluetoothGATTErrorResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTErrorResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.handle);
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.error);
  return pos;
}
uint32_t BluetoothGATTErrorResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTErrorResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_uint32(1, msg.handle);
  size += ProtoSize::calc_int32(1, msg.error);
  return size;
}
uint8_t *BluetoothGATTWriteResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTWriteResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.handle);
  return pos;
}
uint32_t BluetoothGATTWriteResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTWriteResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_uint32(1, msg.handle);
  return size;
}
uint8_t *BluetoothGATTNotifyResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothGATTNotifyResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.handle);
  return pos;
}
uint32_t BluetoothGATTNotifyResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothGATTNotifyResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_uint32(1, msg.handle);
  return size;
}
uint8_t *BluetoothDevicePairingResponse::encode_msg(const void *self,
                                                    uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothDevicePairingResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.paired);
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.error);
  return pos;
}
uint32_t BluetoothDevicePairingResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothDevicePairingResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_bool(1, msg.paired);
  size += ProtoSize::calc_int32(1, msg.error);
  return size;
}
uint8_t *BluetoothDeviceUnpairingResponse::encode_msg(const void *self,
                                                      uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothDeviceUnpairingResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.success);
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.error);
  return pos;
}
uint32_t BluetoothDeviceUnpairingResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothDeviceUnpairingResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_bool(1, msg.success);
  size += ProtoSize::calc_int32(1, msg.error);
  return size;
}
uint8_t *BluetoothDeviceClearCacheResponse::encode_msg(const void *self,
                                                       uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothDeviceClearCacheResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.success);
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.error);
  return pos;
}
uint32_t BluetoothDeviceClearCacheResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothDeviceClearCacheResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_bool(1, msg.success);
  size += ProtoSize::calc_int32(1, msg.error);
  return size;
}
#endif
#ifdef USE_BLUETOOTH_PROXY
uint8_t *BluetoothScannerStateResponse::encode_msg(const void *self,
                                                   uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothScannerStateResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, static_cast<uint32_t>(msg.state));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.mode));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, static_cast<uint32_t>(msg.configured_mode));
  return pos;
}
uint32_t BluetoothScannerStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothScannerStateResponse *>(self);
  uint32_t size = 0;
  size += msg.state ? 2 : 0;
  size += msg.mode ? 2 : 0;
  size += msg.configured_mode ? 2 : 0;
  return size;
}
void BluetoothScannerSetModeRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                  proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothScannerSetModeRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.mode = static_cast<enums::BluetoothScannerMode>(value.as_varint());
      break;
    default:
      break;
  }
}
#endif
#ifdef USE_VOICE_ASSISTANT
void SubscribeVoiceAssistantRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                  proto_varint_value_t scalar) {
  auto &msg = *static_cast<SubscribeVoiceAssistantRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.subscribe = value.as_bool();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.flags = value.as_varint();
      break;
    default:
      break;
  }
}
uint8_t *VoiceAssistantAudioSettings::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const VoiceAssistantAudioSettings *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.noise_suppression_level);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.auto_gain);
  if (uint32_t raw = float_to_raw(msg.volume_multiplier); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 29, raw);
  }
  return pos;
}
uint32_t VoiceAssistantAudioSettings::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const VoiceAssistantAudioSettings *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.noise_suppression_level);
  size += ProtoSize::calc_uint32(1, msg.auto_gain);
  size += ProtoSize::calc_float(1, msg.volume_multiplier);
  return size;
}
uint8_t *VoiceAssistantRequest::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const VoiceAssistantRequest *>(self);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.start);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.conversation_id);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.flags);
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.audio_settings);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.wake_word_phrase);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.wake_word_id);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.wake_word_audio_bytes);
  if (uint32_t raw = float_to_raw(msg.wake_word_probability); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 69, raw);
  }
  if (uint32_t raw = float_to_raw(msg.wake_word_probability_cutoff); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 77, raw);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.wake_word_audio_bytes2);
  return pos;
}
uint32_t VoiceAssistantRequest::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const VoiceAssistantRequest *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_bool(1, msg.start);
  size += ProtoSize::calc_length(1, msg.conversation_id.size());
  size += ProtoSize::calc_uint32(1, msg.flags);
  size += ProtoSize::calc_message(1, msg.audio_settings.calculate_size());
  size += ProtoSize::calc_length(1, msg.wake_word_phrase.size());
  size += ProtoSize::calc_length(1, msg.wake_word_id.size());
  size += ProtoSize::calc_uint32(1, msg.wake_word_audio_bytes);
  size += ProtoSize::calc_float(1, msg.wake_word_probability);
  size += ProtoSize::calc_float(1, msg.wake_word_probability_cutoff);
  size += ProtoSize::calc_uint32(1, msg.wake_word_audio_bytes2);
  return size;
}
void VoiceAssistantResponse::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantResponse *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.port = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.error = value.as_bool();
      break;
    default:
      break;
  }
}
void VoiceAssistantEventData::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantEventData *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.name = StringRef(value.data(), value.size());
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.value = StringRef(value.data(), value.size());
      break;
    default:
      break;
  }
}
void VoiceAssistantEventResponse::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                               proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantEventResponse *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.event_type = static_cast<enums::VoiceAssistantEvent>(value.as_varint());
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      value.decode_to_message(msg.data.emplace_back());
      break;
    default:
      break;
  }
}
void VoiceAssistantEventResponse::decode(const uint8_t *buffer, size_t length) {
  static constexpr uint16_t TAGS[] PROGMEM = {proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED)};
  uint32_t counts[1];
  ProtoDecodableMessage::count_repeated_fields(buffer, length, TAGS, counts, 1);
  this->data.init(counts[0]);
  ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);
}
void VoiceAssistantAudio::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantAudio *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.data = value.data();
      msg.data_len = value.size();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.end = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.data2 = value.data();
      msg.data2_len = value.size();
      break;
    default:
      break;
  }
}
uint8_t *VoiceAssistantAudio::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const VoiceAssistantAudio *>(self);
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.data, msg.data_len);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.end);
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.data2, msg.data2_len);
  return pos;
}
uint32_t VoiceAssistantAudio::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const VoiceAssistantAudio *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.data_len);
  size += ProtoSize::calc_bool(1, msg.end);
  size += ProtoSize::calc_length(1, msg.data2_len);
  return size;
}
void VoiceAssistantTimerEventResponse::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                    proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantTimerEventResponse *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.event_type = static_cast<enums::VoiceAssistantTimerEvent>(value.as_varint());
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.timer_id = StringRef(value.data(), value.size());
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.name = StringRef(value.data(), value.size());
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.total_seconds = value.as_varint();
      break;
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.seconds_left = value.as_varint();
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.is_active = value.as_bool();
      break;
    default:
      break;
  }
}
void VoiceAssistantAnnounceRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                 proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantAnnounceRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.media_id = StringRef(value.data(), value.size());
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.text = StringRef(value.data(), value.size());
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.preannounce_media_id = StringRef(value.data(), value.size());
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.start_conversation = value.as_bool();
      break;
    default:
      break;
  }
}
uint8_t *VoiceAssistantAnnounceFinished::encode_msg(const void *self,
                                                    uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const VoiceAssistantAnnounceFinished *>(self);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.success);
  return pos;
}
uint32_t VoiceAssistantAnnounceFinished::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const VoiceAssistantAnnounceFinished *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_bool(1, msg.success);
  return size;
}
uint8_t *VoiceAssistantWakeWord::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const VoiceAssistantWakeWord *>(self);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.id);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.wake_word);
  for (const auto &it : *msg.trained_languages) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 3, it);
  }
  return pos;
}
uint32_t VoiceAssistantWakeWord::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const VoiceAssistantWakeWord *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.id.size());
  size += ProtoSize::calc_length(1, msg.wake_word.size());
  if (!msg.trained_languages->empty()) {
    for (const auto &it : *msg.trained_languages) {
      size += ProtoSize::calc_length_force(1, it.size());
    }
  }
  return size;
}
void VoiceAssistantExternalWakeWord::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                  proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantExternalWakeWord *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.id = StringRef(value.data(), value.size());
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.wake_word = StringRef(value.data(), value.size());
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.trained_languages.push_back(value.as_string());
      break;
    case proto_tag(4, WIRE_TYPE_LENGTH_DELIMITED):
      msg.model_type = StringRef(value.data(), value.size());
      break;
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.model_size = value.as_varint();
      break;
    case proto_tag(6, WIRE_TYPE_LENGTH_DELIMITED):
      msg.model_hash = StringRef(value.data(), value.size());
      break;
    case proto_tag(7, WIRE_TYPE_LENGTH_DELIMITED):
      msg.url = StringRef(value.data(), value.size());
      break;
    default:
      break;
  }
}
void VoiceAssistantExternalWakeWord::decode(const uint8_t *buffer, size_t length) {
  static constexpr uint16_t TAGS[] PROGMEM = {proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED)};
  uint32_t counts[1];
  ProtoDecodableMessage::count_repeated_fields(buffer, length, TAGS, counts, 1);
  this->trained_languages.init(counts[0]);
  ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);
}
void VoiceAssistantConfigurationRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                      proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantConfigurationRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      value.decode_to_message(msg.external_wake_words.emplace_back());
      break;
    default:
      break;
  }
}
void VoiceAssistantConfigurationRequest::decode(const uint8_t *buffer, size_t length) {
  static constexpr uint16_t TAGS[] PROGMEM = {proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED)};
  uint32_t counts[1];
  ProtoDecodableMessage::count_repeated_fields(buffer, length, TAGS, counts, 1);
  this->external_wake_words.init(counts[0]);
  ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);
}
uint8_t *VoiceAssistantConfigurationResponse::encode_msg(const void *self,
                                                         uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const VoiceAssistantConfigurationResponse *>(self);
  for (auto &it : msg.available_wake_words) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 1, it);
  }
  for (const auto &it : *msg.active_wake_words) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 2, it);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.max_active_wake_words);
  return pos;
}
uint32_t VoiceAssistantConfigurationResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const VoiceAssistantConfigurationResponse *>(self);
  uint32_t size = 0;
  if (!msg.available_wake_words.empty()) {
    for (const auto &it : msg.available_wake_words) {
      size += ProtoSize::calc_message_force(1, it.calculate_size());
    }
  }
  if (!msg.active_wake_words->empty()) {
    for (const auto &it : *msg.active_wake_words) {
      size += ProtoSize::calc_length_force(1, it.size());
    }
  }
  size += ProtoSize::calc_uint32(1, msg.max_active_wake_words);
  return size;
}
void VoiceAssistantSetConfiguration::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                  proto_varint_value_t scalar) {
  auto &msg = *static_cast<VoiceAssistantSetConfiguration *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.active_wake_words.push_back(value.as_string());
      break;
    default:
      break;
  }
}
void VoiceAssistantSetConfiguration::decode(const uint8_t *buffer, size_t length) {
  static constexpr uint16_t TAGS[] PROGMEM = {proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED)};
  uint32_t counts[1];
  ProtoDecodableMessage::count_repeated_fields(buffer, length, TAGS, counts, 1);
  this->active_wake_words.init(counts[0]);
  ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);
}
#endif
#ifdef USE_ALARM_CONTROL_PANEL
uint8_t *ListEntitiesAlarmControlPanelResponse::encode_msg(const void *self,
                                                           uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesAlarmControlPanelResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.supported_features);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.requires_code);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.requires_code_to_arm);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesAlarmControlPanelResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesAlarmControlPanelResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += ProtoSize::calc_uint32(1, msg.supported_features);
  size += ProtoSize::calc_bool(1, msg.requires_code);
  size += ProtoSize::calc_bool(1, msg.requires_code_to_arm);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *AlarmControlPanelStateResponse::encode_msg(const void *self,
                                                    uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const AlarmControlPanelStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.state));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.device_id);
#endif
  return pos;
}
uint32_t AlarmControlPanelStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const AlarmControlPanelStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += msg.state ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void AlarmControlPanelCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                   proto_varint_value_t scalar) {
  auto &msg = *static_cast<AlarmControlPanelCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.command = static_cast<enums::AlarmControlPanelStateCommand>(value.as_varint());
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.code = StringRef(value.data(), value.size());
      break;
#ifdef USE_DEVICES
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_TEXT
uint8_t *ListEntitiesTextResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesTextResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.min_length);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.max_length);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.pattern);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, static_cast<uint32_t>(msg.mode));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 12, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesTextResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesTextResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += ProtoSize::calc_uint32(1, msg.min_length);
  size += ProtoSize::calc_uint32(1, msg.max_length);
  size += ProtoSize::calc_length(1, msg.pattern.size());
  size += msg.mode ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *TextStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const TextStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.missing_state);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
uint32_t TextStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const TextStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_length(1, msg.state.size());
  size += ProtoSize::calc_bool(1, msg.missing_state);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void TextCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<TextCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.state = StringRef(value.data(), value.size());
      break;
#ifdef USE_DEVICES
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_DATETIME_DATE
uint8_t *ListEntitiesDateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesDateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesDateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesDateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *DateStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const DateStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.missing_state);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.year);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.month);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.day);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.device_id);
#endif
  return pos;
}
uint32_t DateStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const DateStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.missing_state);
  size += ProtoSize::calc_uint32(1, msg.year);
  size += ProtoSize::calc_uint32(1, msg.month);
  size += ProtoSize::calc_uint32(1, msg.day);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void DateCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<DateCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.year = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.month = value.as_varint();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.day = value.as_varint();
      break;
#ifdef USE_DEVICES
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_DATETIME_TIME
uint8_t *ListEntitiesTimeResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesTimeResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesTimeResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesTimeResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *TimeStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const TimeStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.missing_state);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.hour);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.minute);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.second);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.device_id);
#endif
  return pos;
}
uint32_t TimeStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const TimeStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.missing_state);
  size += ProtoSize::calc_uint32(1, msg.hour);
  size += ProtoSize::calc_uint32(1, msg.minute);
  size += ProtoSize::calc_uint32(1, msg.second);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void TimeCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<TimeCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.hour = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.minute = value.as_varint();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.second = value.as_varint();
      break;
#ifdef USE_DEVICES
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_EVENT_DATA
uint8_t *ListEntitiesEventVariable::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesEventVariable *>(self);
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.name);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.type));
  return pos;
}
uint32_t ListEntitiesEventVariable::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesEventVariable *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.name.size());
  size += msg.type ? 2 : 0;
  return size;
}
uint8_t *EventVariableValue::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const EventVariableValue *>(self);
  if (msg.index) {
    pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 8);
    pos = ProtoEncode::encode_varint_raw(pos PROTO_ENCODE_DEBUG_ARG, msg.index);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.bool_);
  pos = ProtoEncode::encode_sint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.int_);
  if (uint32_t raw = float_to_raw(msg.float_); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 37, raw);
  }
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.string_);
  return pos;
}
uint32_t EventVariableValue::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const EventVariableValue *>(self);
  uint32_t size = 0;
  size += msg.index ? 2 : 0;
  size += ProtoSize::calc_bool(1, msg.bool_);
  size += ProtoSize::calc_sint32(1, msg.int_);
  size += ProtoSize::calc_float(1, msg.float_);
  size += !msg.string_.empty() ? 2 + msg.string_.size() : 0;
  return size;
}
#endif
#ifdef USE_EVENT
uint8_t *ListEntitiesEventResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesEventResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_class);
  for (const char *it : *msg.event_types) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 9, it, strlen(it));
  }
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.device_id);
#endif
#ifdef USE_EVENT_DATA
  for (uint16_t i = 0; i < msg.variables_len; i++) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.variables[i]);
  }
#endif
  return pos;
}
uint32_t ListEntitiesEventResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesEventResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
  if (!msg.event_types->empty()) {
    for (const char *it : *msg.event_types) {
      size += ProtoSize::calc_length_force(1, strlen(it));
    }
  }
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
#ifdef USE_EVENT_DATA
  for (uint16_t i = 0; i < msg.variables_len; i++) {
    size += ProtoSize::calc_message_force(1, msg.variables[i].calculate_size());
  }
#endif
  return size;
}
uint8_t *EventResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const EventResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.event_type);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.device_id);
#endif
#ifdef USE_EVENT_DATA
  for (uint16_t i = 0; i < msg.values_len; i++) {
    pos = ProtoEncode::encode_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.values[i]);
  }
#endif
#ifdef USE_EVENT_DATA
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.values_dropped);
#endif
  return pos;
}
uint32_t EventResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const EventResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_length(1, msg.event_type.size());
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
#ifdef USE_EVENT_DATA
  for (uint16_t i = 0; i < msg.values_len; i++) {
    size += ProtoSize::calc_message_force(1, msg.values[i].calculate_size());
  }
#endif
#ifdef USE_EVENT_DATA
  size += ProtoSize::calc_bool(1, msg.values_dropped);
#endif
  return size;
}
#endif
#ifdef USE_HUMIDIFIER
uint8_t *ListEntitiesHumidifierResponse::encode_msg(const void *self,
                                                    uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesHumidifierResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_class);
  if (uint32_t raw = float_to_raw(msg.min_humidity); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 77, raw);
  }
  if (uint32_t raw = float_to_raw(msg.max_humidity); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 85, raw);
  }
  for (const char *it : *msg.supported_modes) {
    pos = ProtoEncode::encode_string_force(pos PROTO_ENCODE_DEBUG_ARG, 11, it, strlen(it));
  }
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 12, msg.device_id);
#endif
  if (uint32_t raw = float_to_raw(msg.humidity_step); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 109, raw);
  }
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 14, msg.supports_active);
  return pos;
}
uint32_t ListEntitiesHumidifierResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesHumidifierResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
  size += ProtoSize::calc_float(1, msg.min_humidity);
  size += ProtoSize::calc_float(1, msg.max_humidity);
  if (!msg.supported_modes->empty()) {
    for (const char *it : *msg.supported_modes) {
      size += ProtoSize::calc_length_force(1, strlen(it));
    }
  }
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_float(1, msg.humidity_step);
  size += ProtoSize::calc_bool(1, msg.supports_active);
  return size;
}
uint8_t *HumidifierStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const HumidifierStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.state);
  if (uint32_t raw = float_to_raw(msg.current_humidity); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 29, raw);
  }
  if (uint32_t raw = float_to_raw(msg.target_humidity); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 37, raw);
  }
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.mode);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.active);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.device_id);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.missing_state);
  return pos;
}
uint32_t HumidifierStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const HumidifierStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.state);
  size += ProtoSize::calc_float(1, msg.current_humidity);
  size += ProtoSize::calc_float(1, msg.target_humidity);
  size += ProtoSize::calc_length(1, msg.mode.size());
  size += ProtoSize::calc_bool(1, msg.active);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_bool(1, msg.missing_state);
  return size;
}
void HumidifierCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                            proto_varint_value_t scalar) {
  auto &msg = *static_cast<HumidifierCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.has_state = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.state = value.as_bool();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.has_target_humidity = value.as_bool();
      break;
    case proto_tag(5, WIRE_TYPE_FIXED32):
      msg.target_humidity = value.as_float();
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.has_mode = value.as_bool();
      break;
    case proto_tag(7, WIRE_TYPE_LENGTH_DELIMITED):
      msg.mode = StringRef(value.data(), value.size());
      break;
#ifdef USE_DEVICES
    case proto_tag(8, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_VALVE
uint8_t *ListEntitiesValveResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesValveResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_class);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.assumed_state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.supports_position);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.supports_stop);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 12, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesValveResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesValveResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
  size += ProtoSize::calc_bool(1, msg.assumed_state);
  size += ProtoSize::calc_bool(1, msg.supports_position);
  size += ProtoSize::calc_bool(1, msg.supports_stop);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *ValveStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ValveStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  if (uint32_t raw = float_to_raw(msg.position); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, raw);
  }
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, static_cast<uint32_t>(msg.current_operation));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
uint32_t ValveStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ValveStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_float(1, msg.position);
  size += msg.current_operation ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void ValveCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<ValveCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.has_position = value.as_bool();
      break;
    case proto_tag(3, WIRE_TYPE_FIXED32):
      msg.position = value.as_float();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.stop = value.as_bool();
      break;
#ifdef USE_DEVICES
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_DATETIME_DATETIME
uint8_t *ListEntitiesDateTimeResponse::encode_msg(const void *self,
                                                  uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesDateTimeResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesDateTimeResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesDateTimeResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *DateTimeStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const DateTimeStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.missing_state);
  if (uint32_t raw = msg.epoch_seconds; raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 29, raw);
  }
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.device_id);
#endif
  return pos;
}
uint32_t DateTimeStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const DateTimeStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.missing_state);
  size += ProtoSize::calc_fixed32(1, msg.epoch_seconds);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void DateTimeCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<DateTimeCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_FIXED32):
      msg.epoch_seconds = value.as_fixed32();
      break;
#ifdef USE_DEVICES
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_UPDATE
uint8_t *ListEntitiesUpdateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesUpdateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, static_cast<uint32_t>(msg.entity_category));
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.device_class);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.device_id);
#endif
  return pos;
}
uint32_t ListEntitiesUpdateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesUpdateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
  size += !msg.device_class.empty() ? 2 + msg.device_class.size() : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
uint8_t *UpdateStateResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const UpdateStateResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.missing_state);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.in_progress);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.has_progress);
  if (uint32_t raw = float_to_raw(msg.progress); raw != 0) [[likely]] {
    pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 45, raw);
  }
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.current_version);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.latest_version);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.title);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.release_summary);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.release_url);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.device_id);
#endif
  return pos;
}
uint32_t UpdateStateResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const UpdateStateResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_bool(1, msg.missing_state);
  size += ProtoSize::calc_bool(1, msg.in_progress);
  size += ProtoSize::calc_bool(1, msg.has_progress);
  size += ProtoSize::calc_float(1, msg.progress);
  size += ProtoSize::calc_length(1, msg.current_version.size());
  size += ProtoSize::calc_length(1, msg.latest_version.size());
  size += ProtoSize::calc_length(1, msg.title.size());
  size += ProtoSize::calc_length(1, msg.release_summary.size());
  size += ProtoSize::calc_length(1, msg.release_url.size());
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  return size;
}
void UpdateCommandRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<UpdateCommandRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.command = static_cast<enums::UpdateCommand>(value.as_varint());
      break;
#ifdef USE_DEVICES
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    default:
      break;
  }
}
#endif
#ifdef USE_UPDATE_CLIENT_CHECK
uint8_t *UpdateCheckRequest::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const UpdateCheckRequest *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 13, msg.key);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.manifest_url);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.chip_family);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.want_summary);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.device_id);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.request_id);
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.max_version);
#endif
  return pos;
}
uint32_t UpdateCheckRequest::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const UpdateCheckRequest *>(self);
  uint32_t size = 0;
  size += 5;
  size += ProtoSize::calc_length(1, msg.manifest_url.size());
  size += 2 + msg.chip_family.size();
  size += ProtoSize::calc_bool(1, msg.want_summary);
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_uint32(1, msg.request_id);
#ifdef USE_UPDATE_CLIENT_CHECK_MAX_VERSION
  size += ProtoSize::calc_length(1, msg.max_version.size());
#endif
  return size;
}
void UpdateCheckResultRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                            proto_varint_value_t scalar) {
  auto &msg = *static_cast<UpdateCheckResultRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.latest_version = StringRef(value.data(), value.size());
      break;
    case proto_tag(3, WIRE_TYPE_LENGTH_DELIMITED):
      msg.title = StringRef(value.data(), value.size());
      break;
    case proto_tag(4, WIRE_TYPE_LENGTH_DELIMITED):
      msg.release_url = StringRef(value.data(), value.size());
      break;
    case proto_tag(5, WIRE_TYPE_LENGTH_DELIMITED):
      msg.release_summary = StringRef(value.data(), value.size());
      break;
#ifdef USE_DEVICES
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    case proto_tag(7, WIRE_TYPE_VARINT):
      msg.request_id = value.as_varint();
      break;
    case proto_tag(8, WIRE_TYPE_LENGTH_DELIMITED):
      msg.firmware_path = StringRef(value.data(), value.size());
      break;
    default:
      break;
  }
}
#endif
#ifdef USE_ZWAVE_PROXY
void ZWaveProxyFrame::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<ZWaveProxyFrame *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):
      msg.data = value.data();
      msg.data_len = value.size();
      break;
    default:
      break;
  }
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint8_t *ZWaveProxyFrame::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ZWaveProxyFrame *>(self);
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.data, msg.data_len);
  return pos;
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint32_t ZWaveProxyFrame::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ZWaveProxyFrame *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length(1, msg.data_len);
  return size;
}
void ZWaveProxyRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<ZWaveProxyRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.type = static_cast<enums::ZWaveProxyRequestType>(value.as_varint());
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.data = value.data();
      msg.data_len = value.size();
      break;
    default:
      break;
  }
}
uint8_t *ZWaveProxyRequest::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ZWaveProxyRequest *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, static_cast<uint32_t>(msg.type));
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.data, msg.data_len);
  return pos;
}
uint32_t ZWaveProxyRequest::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ZWaveProxyRequest *>(self);
  uint32_t size = 0;
  size += msg.type ? 2 : 0;
  size += ProtoSize::calc_length(1, msg.data_len);
  return size;
}
uint8_t *ZWaveProxyRequestResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ZWaveProxyRequestResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, static_cast<uint32_t>(msg.type));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.status));
  return pos;
}
uint32_t ZWaveProxyRequestResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ZWaveProxyRequestResponse *>(self);
  uint32_t size = 0;
  size += msg.type ? 2 : 0;
  size += msg.status ? 2 : 0;
  return size;
}
#endif
#ifdef USE_INFRARED
uint8_t *ListEntitiesInfraredResponse::encode_msg(const void *self,
                                                  uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesInfraredResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.device_id);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.capabilities);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.receiver_frequency);
  return pos;
}
uint32_t ListEntitiesInfraredResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesInfraredResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_uint32(1, msg.capabilities);
  size += ProtoSize::calc_uint32(1, msg.receiver_frequency);
  return size;
}
#endif
#ifdef USE_IR_RF
void InfraredRFTransmitRawTimingsRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                       proto_varint_value_t scalar) {
  auto &msg = *static_cast<InfraredRFTransmitRawTimingsRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
#ifdef USE_DEVICES
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.device_id = value.as_varint();
      break;
#endif
    case proto_tag(2, WIRE_TYPE_FIXED32):
      msg.key = value.as_fixed32();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.carrier_frequency = value.as_varint();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.repeat_count = value.as_varint();
      break;
    case proto_tag(5, WIRE_TYPE_LENGTH_DELIMITED):
      msg.timings_data_ = value.data();
      msg.timings_length_ = value.size();
      msg.timings_count_ = count_packed_varints(value.data(), value.size());
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.modulation = value.as_varint();
      break;
    default:
      break;
  }
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint8_t *InfraredRFReceiveEvent::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const InfraredRFReceiveEvent *>(self);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.device_id);
#endif
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  for (const auto &it : *msg.timings) {
    pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 24);
    pos = ProtoEncode::encode_varint_raw_short(pos PROTO_ENCODE_DEBUG_ARG, encode_zigzag32(it));
  }
  return pos;
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint32_t InfraredRFReceiveEvent::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const InfraredRFReceiveEvent *>(self);
  uint32_t size = 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += 5;
  if (!msg.timings->empty()) {
    for (const auto &it : *msg.timings) {
      size += ProtoSize::calc_sint32_force(1, it);
    }
  }
  return size;
}
uint8_t *InfraredRFTransmitCompleteResponse::encode_msg(const void *self,
                                                        uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const InfraredRFTransmitCompleteResponse *>(self);
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.device_id);
#endif
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.success);
  return pos;
}
uint32_t InfraredRFTransmitCompleteResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const InfraredRFTransmitCompleteResponse *>(self);
  uint32_t size = 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += 5;
  size += ProtoSize::calc_bool(1, msg.success);
  return size;
}
#endif
#ifdef USE_RADIO_FREQUENCY
uint8_t *ListEntitiesRadioFrequencyResponse::encode_msg(const void *self,
                                                        uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const ListEntitiesRadioFrequencyResponse *>(self);
  pos = ProtoEncode::write_tag_and_fixed32(pos PROTO_ENCODE_DEBUG_ARG, 21, msg.key);
  pos = ProtoEncode::encode_short_progmem_string_force(pos PROTO_ENCODE_DEBUG_ARG, 26, msg.name);
#ifdef USE_ENTITY_ICON
  pos = ProtoEncode::encode_progmem_string(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.icon);
#endif
  pos = ProtoEncode::encode_bool(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.disabled_by_default);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, static_cast<uint32_t>(msg.entity_category));
#ifdef USE_DEVICES
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.device_id);
#endif
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 8, msg.capabilities);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 9, msg.frequency_min);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 10, msg.frequency_max);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 11, msg.supported_modulations);
  return pos;
}
uint32_t ListEntitiesRadioFrequencyResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const ListEntitiesRadioFrequencyResponse *>(self);
  uint32_t size = 0;
  size += 5;
  size += 2 + msg.name.size();
#ifdef USE_ENTITY_ICON
  size += !msg.icon.empty() ? 2 + msg.icon.size() : 0;
#endif
  size += ProtoSize::calc_bool(1, msg.disabled_by_default);
  size += msg.entity_category ? 2 : 0;
#ifdef USE_DEVICES
  size += ProtoSize::calc_uint32(1, msg.device_id);
#endif
  size += ProtoSize::calc_uint32(1, msg.capabilities);
  size += ProtoSize::calc_uint32(1, msg.frequency_min);
  size += ProtoSize::calc_uint32(1, msg.frequency_max);
  size += ProtoSize::calc_uint32(1, msg.supported_modulations);
  return size;
}
#endif
#ifdef USE_SERIAL_PROXY
void SerialProxyConfigureRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                               proto_varint_value_t scalar) {
  auto &msg = *static_cast<SerialProxyConfigureRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.instance = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.baudrate = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.flow_control = value.as_bool();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.parity = static_cast<enums::SerialProxyParity>(value.as_varint());
      break;
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.stop_bits = value.as_varint();
      break;
    case proto_tag(6, WIRE_TYPE_VARINT):
      msg.data_size = value.as_varint();
      break;
    default:
      break;
  }
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint8_t *SerialProxyDataReceived::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SerialProxyDataReceived *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.instance);
  pos = ProtoEncode::encode_bytes(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.data_ptr_, msg.data_len_);
  return pos;
}
__attribute__((optimize("O2")))  // NOLINT(clang-diagnostic-unknown-attributes)
uint32_t SerialProxyDataReceived::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SerialProxyDataReceived *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.instance);
  size += ProtoSize::calc_length(1, msg.data_len_);
  return size;
}
void SerialProxyWriteRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<SerialProxyWriteRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.instance = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_LENGTH_DELIMITED):
      msg.data = value.data();
      msg.data_len = value.size();
      break;
    default:
      break;
  }
}
void SerialProxySetModemPinsRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                  proto_varint_value_t scalar) {
  auto &msg = *static_cast<SerialProxySetModemPinsRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.instance = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.line_states = value.as_varint();
      break;
    default:
      break;
  }
}
void SerialProxyGetModemPinsRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                  proto_varint_value_t scalar) {
  auto &msg = *static_cast<SerialProxyGetModemPinsRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.instance = value.as_varint();
      break;
    default:
      break;
  }
}
uint8_t *SerialProxyGetModemPinsResponse::encode_msg(const void *self,
                                                     uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SerialProxyGetModemPinsResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.instance);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.line_states);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, static_cast<uint32_t>(msg.status));
  return pos;
}
uint32_t SerialProxyGetModemPinsResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SerialProxyGetModemPinsResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.instance);
  size += ProtoSize::calc_uint32(1, msg.line_states);
  size += msg.status ? 2 : 0;
  return size;
}
void SerialProxyRequest::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {
  auto &msg = *static_cast<SerialProxyRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.instance = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.type = static_cast<enums::SerialProxyRequestType>(value.as_varint());
      break;
    default:
      break;
  }
}
uint8_t *SerialProxyRequestResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SerialProxyRequestResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.instance);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.type));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, static_cast<uint32_t>(msg.status));
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.error_message);
  return pos;
}
uint32_t SerialProxyRequestResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SerialProxyRequestResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.instance);
  size += msg.type ? 2 : 0;
  size += msg.status ? 2 : 0;
  size += ProtoSize::calc_length(1, msg.error_message.size());
  return size;
}
void SerialProxySetModeRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                             proto_varint_value_t scalar) {
  auto &msg = *static_cast<SerialProxySetModeRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.instance = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.mode = static_cast<enums::SerialProxyMode>(value.as_varint());
      break;
    default:
      break;
  }
}
uint8_t *UsbDeviceDescriptor::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const UsbDeviceDescriptor *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.vendor_id);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.product_id);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.bcd_device);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.interface_number);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.interface_class);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.port_number);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.interface_description);
  return pos;
}
uint32_t UsbDeviceDescriptor::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const UsbDeviceDescriptor *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.vendor_id);
  size += ProtoSize::calc_uint32(1, msg.product_id);
  size += ProtoSize::calc_uint32(1, msg.bcd_device);
  size += ProtoSize::calc_uint32(1, msg.interface_number);
  size += ProtoSize::calc_uint32(1, msg.interface_class);
  size += ProtoSize::calc_uint32(1, msg.port_number);
  size += ProtoSize::calc_length(1, msg.interface_description.size());
  return size;
}
uint8_t *SerialProxyIdentity::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SerialProxyIdentity *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.instance);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 2, static_cast<uint32_t>(msg.source));
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.flags);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 4, msg.manufacturer);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 5, msg.product);
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 6, msg.serial_number);
  pos = ProtoEncode::encode_optional_sub_message(pos PROTO_ENCODE_DEBUG_ARG, 7, msg.usb);
  return pos;
}
uint32_t SerialProxyIdentity::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SerialProxyIdentity *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint32(1, msg.instance);
  size += msg.source ? 2 : 0;
  size += ProtoSize::calc_uint32(1, msg.flags);
  size += ProtoSize::calc_length(1, msg.manufacturer.size());
  size += ProtoSize::calc_length(1, msg.product.size());
  size += ProtoSize::calc_length(1, msg.serial_number.size());
  size += ProtoSize::calc_message(1, msg.usb.calculate_size());
  return size;
}
#endif
#ifdef USE_BLUETOOTH_PROXY_CONNECTIONS
void BluetoothSetConnectionParamsRequest::decode_field(void *self, uint32_t tag, const uint8_t *data,
                                                       proto_varint_value_t scalar) {
  auto &msg = *static_cast<BluetoothSetConnectionParamsRequest *>(self);
  const ProtoFieldValue value(data, scalar);
  switch (tag) {
    case proto_tag(1, WIRE_TYPE_VARINT):
      msg.address = value.as_varint();
      break;
    case proto_tag(2, WIRE_TYPE_VARINT):
      msg.min_interval = value.as_varint();
      break;
    case proto_tag(3, WIRE_TYPE_VARINT):
      msg.max_interval = value.as_varint();
      break;
    case proto_tag(4, WIRE_TYPE_VARINT):
      msg.latency = value.as_varint();
      break;
    case proto_tag(5, WIRE_TYPE_VARINT):
      msg.timeout = value.as_varint();
      break;
    default:
      break;
  }
}
uint8_t *BluetoothSetConnectionParamsResponse::encode_msg(const void *self,
                                                          uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const BluetoothSetConnectionParamsResponse *>(self);
  pos = ProtoEncode::encode_uint64(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.address);
  pos = ProtoEncode::encode_int32(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.error);
  return pos;
}
uint32_t BluetoothSetConnectionParamsResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const BluetoothSetConnectionParamsResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_uint64(1, msg.address);
  size += ProtoSize::calc_int32(1, msg.error);
  return size;
}
#endif
#ifdef USE_SENDSPIN
uint8_t *SendspinPairingTokenResponse::encode_msg(const void *self,
                                                  uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const SendspinPairingTokenResponse *>(self);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 1, static_cast<uint32_t>(msg.status));
  pos = ProtoEncode::encode_string(pos PROTO_ENCODE_DEBUG_ARG, 2, msg.token);
  return pos;
}
uint32_t SendspinPairingTokenResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const SendspinPairingTokenResponse *>(self);
  uint32_t size = 0;
  size += msg.status ? 2 : 0;
  size += !msg.token.empty() ? 2 + msg.token.size() : 0;
  return size;
}
#endif
#ifdef USE_STORE_YAML
uint8_t *GetYamlResponse::encode_msg(const void *self, uint8_t *__restrict__ pos PROTO_ENCODE_DEBUG_PARAM) {
  const auto &msg = *static_cast<const GetYamlResponse *>(self);
  pos = ProtoEncode::encode_progmem_bytes_force(pos PROTO_ENCODE_DEBUG_ARG, 1, msg.data, msg.data_len);
  pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, 16);
  pos = ProtoEncode::write_raw_byte(pos PROTO_ENCODE_DEBUG_ARG, msg.done ? 0x01 : 0x00);
  pos = ProtoEncode::encode_uint32(pos PROTO_ENCODE_DEBUG_ARG, 3, msg.total_size);
  return pos;
}
uint32_t GetYamlResponse::calc_size_msg(const void *self) {
  const auto &msg = *static_cast<const GetYamlResponse *>(self);
  uint32_t size = 0;
  size += ProtoSize::calc_length_force(1, msg.data_len);
  size += ProtoSize::calc_bool_force(1);
  size += ProtoSize::calc_uint32(1, msg.total_size);
  return size;
}
#endif
#ifndef HAS_PROTO_MESSAGE_DUMP
static_assert(!std::is_polymorphic_v<HelloRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<DisconnectRequest>, "decodable messages carry no vtable");
#ifdef USE_API_WIZARD_INPUTS
static_assert(!std::is_polymorphic_v<WizardInputSetRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_COVER
static_assert(!std::is_polymorphic_v<CoverCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_FAN
static_assert(!std::is_polymorphic_v<FanCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_LIGHT
static_assert(!std::is_polymorphic_v<LightCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_SWITCH
static_assert(!std::is_polymorphic_v<SwitchCommandRequest>, "decodable messages carry no vtable");
#endif
static_assert(!std::is_polymorphic_v<SubscribeLogsRequest>, "decodable messages carry no vtable");
#ifdef USE_API_NOISE
static_assert(!std::is_polymorphic_v<NoiseEncryptionSetKeyRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
static_assert(!std::is_polymorphic_v<HomeassistantActionResponse>, "decodable messages carry no vtable");
#endif
#ifdef USE_API_HOMEASSISTANT_STATES
static_assert(!std::is_polymorphic_v<HomeAssistantStateResponse>, "decodable messages carry no vtable");
#endif
static_assert(!std::is_polymorphic_v<DSTRule>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<ParsedTimezone>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<GetTimeResponse>, "decodable messages carry no vtable");
#ifdef USE_API_USER_DEFINED_ACTIONS
static_assert(!std::is_polymorphic_v<ExecuteServiceArgument>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<ExecuteServiceRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_CAMERA
static_assert(!std::is_polymorphic_v<CameraImageRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_CLIMATE
static_assert(!std::is_polymorphic_v<ClimateCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_WATER_HEATER
static_assert(!std::is_polymorphic_v<WaterHeaterCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_NUMBER
static_assert(!std::is_polymorphic_v<NumberCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_SELECT
static_assert(!std::is_polymorphic_v<SelectCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_SIREN
static_assert(!std::is_polymorphic_v<SirenCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_LOCK
static_assert(!std::is_polymorphic_v<LockCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_BUTTON
static_assert(!std::is_polymorphic_v<ButtonCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_MEDIA_PLAYER
static_assert(!std::is_polymorphic_v<MediaPlayerCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_BLUETOOTH_PROXY
static_assert(!std::is_polymorphic_v<SubscribeBluetoothLEAdvertisementsRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_BLUETOOTH_PROXY_CONNECTIONS
static_assert(!std::is_polymorphic_v<BluetoothDeviceRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<BluetoothGATTGetServicesRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<BluetoothGATTReadRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<BluetoothGATTWriteRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<BluetoothGATTReadDescriptorRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<BluetoothGATTWriteDescriptorRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<BluetoothGATTNotifyRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_BLUETOOTH_PROXY
static_assert(!std::is_polymorphic_v<BluetoothScannerSetModeRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_VOICE_ASSISTANT
static_assert(!std::is_polymorphic_v<SubscribeVoiceAssistantRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantResponse>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantEventData>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantEventResponse>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantAudio>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantTimerEventResponse>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantAnnounceRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantExternalWakeWord>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantConfigurationRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<VoiceAssistantSetConfiguration>, "decodable messages carry no vtable");
#endif
#ifdef USE_ALARM_CONTROL_PANEL
static_assert(!std::is_polymorphic_v<AlarmControlPanelCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_TEXT
static_assert(!std::is_polymorphic_v<TextCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_DATETIME_DATE
static_assert(!std::is_polymorphic_v<DateCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_DATETIME_TIME
static_assert(!std::is_polymorphic_v<TimeCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_HUMIDIFIER
static_assert(!std::is_polymorphic_v<HumidifierCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_VALVE
static_assert(!std::is_polymorphic_v<ValveCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_DATETIME_DATETIME
static_assert(!std::is_polymorphic_v<DateTimeCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_UPDATE
static_assert(!std::is_polymorphic_v<UpdateCommandRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_UPDATE_CLIENT_CHECK
static_assert(!std::is_polymorphic_v<UpdateCheckResultRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_ZWAVE_PROXY
static_assert(!std::is_polymorphic_v<ZWaveProxyFrame>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<ZWaveProxyRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_IR_RF
static_assert(!std::is_polymorphic_v<InfraredRFTransmitRawTimingsRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_SERIAL_PROXY
static_assert(!std::is_polymorphic_v<SerialProxyConfigureRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<SerialProxyWriteRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<SerialProxySetModemPinsRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<SerialProxyGetModemPinsRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<SerialProxyRequest>, "decodable messages carry no vtable");
static_assert(!std::is_polymorphic_v<SerialProxySetModeRequest>, "decodable messages carry no vtable");
#endif
#ifdef USE_BLUETOOTH_PROXY_CONNECTIONS
static_assert(!std::is_polymorphic_v<BluetoothSetConnectionParamsRequest>, "decodable messages carry no vtable");
#endif
#endif

}  // namespace esphome::api
