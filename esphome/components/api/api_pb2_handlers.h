// This file was automatically generated with a tool.
// See script/api_protobuf/api_protobuf.py
// Included in a public section of the APIConnection class body, inside namespace esphome::api.
#pragma once

void on_hello_request(const HelloRequest &msg);
void on_disconnect_request(const DisconnectRequest &msg, DisconnectResponse &resp);
void on_disconnect_response();
void on_ping_request();
void on_ping_response();
void on_device_info_request();
void on_device_capabilities_request();
#ifdef USE_API_WIZARD
void on_device_wizard_request(DeviceWizardResponse &resp);
#endif
#ifdef USE_API_WIZARD_INPUTS
void on_wizard_input_set_request(const WizardInputSetRequest &msg);
#endif
void on_list_entities_request();
void on_subscribe_states_request();
#ifdef USE_CRASH_REPORT
void on_crash_report_request();
#endif
#ifdef USE_COVER
void on_cover_command_request(const CoverCommandRequest &msg);
#endif
#ifdef USE_FAN
void on_fan_command_request(const FanCommandRequest &msg);
#endif
#ifdef USE_LIGHT
void on_light_command_request(const LightCommandRequest &msg);
#endif
#ifdef USE_SWITCH
void on_switch_command_request(const SwitchCommandRequest &msg);
#endif
void on_subscribe_logs_request(const SubscribeLogsRequest &msg);
#ifdef USE_API_NOISE
void on_noise_encryption_set_key_request(const NoiseEncryptionSetKeyRequest &msg, NoiseEncryptionSetKeyResponse &resp);
#endif
#ifdef USE_API_HOMEASSISTANT_SERVICES
void on_subscribe_homeassistant_services_request();
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
void on_homeassistant_action_response(const HomeassistantActionResponse &msg);
#endif
#ifdef USE_API_HOMEASSISTANT_STATES
void on_subscribe_home_assistant_states_request();
#endif
#ifdef USE_API_HOMEASSISTANT_STATES
void on_home_assistant_state_response(const HomeAssistantStateResponse &msg);
#endif
void on_get_time_response(const GetTimeResponse &msg);
#ifdef USE_API_USER_DEFINED_ACTIONS
void on_execute_service_request(const ExecuteServiceRequest &msg);
#endif
#ifdef USE_CAMERA
void on_camera_image_request(const CameraImageRequest &msg);
#endif
#ifdef USE_CLIMATE
void on_climate_command_request(const ClimateCommandRequest &msg);
#endif
#ifdef USE_WATER_HEATER
void on_water_heater_command_request(const WaterHeaterCommandRequest &msg);
#endif
#ifdef USE_NUMBER
void on_number_command_request(const NumberCommandRequest &msg);
#endif
#ifdef USE_SELECT
void on_select_command_request(const SelectCommandRequest &msg);
#endif
#ifdef USE_SIREN
void on_siren_command_request(const SirenCommandRequest &msg);
#endif
#ifdef USE_LOCK
void on_lock_command_request(const LockCommandRequest &msg);
#endif
#ifdef USE_BUTTON
void on_button_command_request(const ButtonCommandRequest &msg);
#endif
#ifdef USE_MEDIA_PLAYER
void on_media_player_command_request(const MediaPlayerCommandRequest &msg);
#endif
#ifdef USE_BLUETOOTH_PROXY
void on_subscribe_bluetooth_le_advertisements_request(const SubscribeBluetoothLEAdvertisementsRequest &msg);
#endif
#if defined(USE_BLUETOOTH_PROXY) && defined(USE_BLUETOOTH_PROXY_CONNECTIONS)
void on_subscribe_bluetooth_connections_free_request();
#endif
#ifdef USE_BLUETOOTH_PROXY
void on_unsubscribe_bluetooth_le_advertisements_request();
#endif
#ifdef USE_BLUETOOTH_PROXY
void on_bluetooth_scanner_set_mode_request(const BluetoothScannerSetModeRequest &msg);
#endif
#ifdef USE_VOICE_ASSISTANT
void on_subscribe_voice_assistant_request(const SubscribeVoiceAssistantRequest &msg);
#endif
#ifdef USE_VOICE_ASSISTANT
void on_voice_assistant_response(const VoiceAssistantResponse &msg);
#endif
#ifdef USE_VOICE_ASSISTANT
void on_voice_assistant_event_response(const VoiceAssistantEventResponse &msg);
#endif
#ifdef USE_VOICE_ASSISTANT
void on_voice_assistant_audio(const VoiceAssistantAudio &msg);
#endif
#ifdef USE_VOICE_ASSISTANT
void on_voice_assistant_timer_event_response(const VoiceAssistantTimerEventResponse &msg);
#endif
#ifdef USE_VOICE_ASSISTANT
void on_voice_assistant_announce_request(const VoiceAssistantAnnounceRequest &msg);
#endif
#ifdef USE_VOICE_ASSISTANT
void on_voice_assistant_configuration_request(const VoiceAssistantConfigurationRequest &msg);
#endif
#ifdef USE_VOICE_ASSISTANT
void on_voice_assistant_set_configuration(const VoiceAssistantSetConfiguration &msg);
#endif
#ifdef USE_ALARM_CONTROL_PANEL
void on_alarm_control_panel_command_request(const AlarmControlPanelCommandRequest &msg);
#endif
#ifdef USE_TEXT
void on_text_command_request(const TextCommandRequest &msg);
#endif
#ifdef USE_DATETIME_DATE
void on_date_command_request(const DateCommandRequest &msg);
#endif
#ifdef USE_DATETIME_TIME
void on_time_command_request(const TimeCommandRequest &msg);
#endif
#ifdef USE_HUMIDIFIER
void on_humidifier_command_request(const HumidifierCommandRequest &msg);
#endif
#ifdef USE_VALVE
void on_valve_command_request(const ValveCommandRequest &msg);
#endif
#ifdef USE_DATETIME_DATETIME
void on_date_time_command_request(const DateTimeCommandRequest &msg);
#endif
#ifdef USE_UPDATE
void on_update_command_request(const UpdateCommandRequest &msg);
#endif
#ifdef USE_UPDATE_CLIENT_CHECK
void on_update_check_result_request(const UpdateCheckResultRequest &msg);
#endif
#ifdef USE_ZWAVE_PROXY
void on_z_wave_proxy_frame(const ZWaveProxyFrame &msg);
#endif
#ifdef USE_ZWAVE_PROXY
void on_z_wave_proxy_request(const ZWaveProxyRequest &msg);
#endif
#ifdef USE_IR_RF
void on_infrared_rf_transmit_raw_timings_request(const InfraredRFTransmitRawTimingsRequest &msg);
#endif
#ifdef USE_SERIAL_PROXY
void on_serial_proxy_configure_request(const SerialProxyConfigureRequest &msg);
#endif
#ifdef USE_SERIAL_PROXY
void on_serial_proxy_write_request(const SerialProxyWriteRequest &msg);
#endif
#ifdef USE_SERIAL_PROXY
void on_serial_proxy_set_modem_pins_request(const SerialProxySetModemPinsRequest &msg);
#endif
#ifdef USE_SERIAL_PROXY
void on_serial_proxy_get_modem_pins_request(const SerialProxyGetModemPinsRequest &msg);
#endif
#ifdef USE_SERIAL_PROXY
void on_serial_proxy_request(const SerialProxyRequest &msg);
#endif
#ifdef USE_SERIAL_PROXY
void on_serial_proxy_set_mode_request(const SerialProxySetModeRequest &msg);
#endif
#ifdef USE_SERIAL_PROXY
void on_subscribe_serial_proxy_identity_request();
#endif
#ifdef USE_SENDSPIN
void on_sendspin_pairing_token_request();
#endif
#ifdef USE_STORE_YAML
void on_get_yaml_request();
#endif
