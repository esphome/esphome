// X-macro include file for the entity types the native API sends.
//
// Both macros must be defined before including this file:
//
//   API_ENTITY_TYPE_(type, name, info)
//     — listed but no state message (button, camera, event, ...); info is the ListEntities*Response
//
//   API_STATE_ENTITY_TYPE_(type, name, info, state, callback)
//     — also sends the *StateResponse state; callback names the APIServer::on_<callback>() method
//
// name is the snake-case type used in on_<name>() and try_send_<name>_info/_state().
// Included inside namespace esphome::api.

#ifndef API_ENTITY_TYPE_
#error "API_ENTITY_TYPE_(type, name, info) must be defined before including api_entity_types.h"
#endif
#ifndef API_STATE_ENTITY_TYPE_
#error "API_STATE_ENTITY_TYPE_(type, name, info, state, callback) must be defined before including api_entity_types.h"
#endif

// The .cpp files that include this expand handler definitions from these lines
// NOLINTBEGIN(misc-definitions-in-headers)

#ifdef USE_BINARY_SENSOR
API_STATE_ENTITY_TYPE_(binary_sensor::BinarySensor, binary_sensor, ListEntitiesBinarySensorResponse,
                       BinarySensorStateResponse, binary_sensor_update)
#endif
#ifdef USE_COVER
API_STATE_ENTITY_TYPE_(cover::Cover, cover, ListEntitiesCoverResponse, CoverStateResponse, cover_update)
#endif
#ifdef USE_FAN
API_STATE_ENTITY_TYPE_(fan::Fan, fan, ListEntitiesFanResponse, FanStateResponse, fan_update)
#endif
#ifdef USE_LIGHT
API_STATE_ENTITY_TYPE_(light::LightState, light, ListEntitiesLightResponse, LightStateResponse, light_update)
#endif
#ifdef USE_SENSOR
API_STATE_ENTITY_TYPE_(sensor::Sensor, sensor, ListEntitiesSensorResponse, SensorStateResponse, sensor_update)
#endif
#ifdef USE_SWITCH
API_STATE_ENTITY_TYPE_(switch_::Switch, switch, ListEntitiesSwitchResponse, SwitchStateResponse, switch_update)
#endif
#ifdef USE_BUTTON
API_ENTITY_TYPE_(button::Button, button, ListEntitiesButtonResponse)
#endif
#ifdef USE_TEXT_SENSOR
API_STATE_ENTITY_TYPE_(text_sensor::TextSensor, text_sensor, ListEntitiesTextSensorResponse, TextSensorStateResponse,
                       text_sensor_update)
#endif
#ifdef USE_CLIMATE
API_STATE_ENTITY_TYPE_(climate::Climate, climate, ListEntitiesClimateResponse, ClimateStateResponse, climate_update)
#endif
#ifdef USE_NUMBER
API_STATE_ENTITY_TYPE_(number::Number, number, ListEntitiesNumberResponse, NumberStateResponse, number_update)
#endif
#ifdef USE_DATETIME_DATE
API_STATE_ENTITY_TYPE_(datetime::DateEntity, date, ListEntitiesDateResponse, DateStateResponse, date_update)
#endif
#ifdef USE_DATETIME_TIME
API_STATE_ENTITY_TYPE_(datetime::TimeEntity, time, ListEntitiesTimeResponse, TimeStateResponse, time_update)
#endif
#ifdef USE_DATETIME_DATETIME
API_STATE_ENTITY_TYPE_(datetime::DateTimeEntity, datetime, ListEntitiesDateTimeResponse, DateTimeStateResponse,
                       datetime_update)
#endif
#ifdef USE_TEXT
API_STATE_ENTITY_TYPE_(text::Text, text, ListEntitiesTextResponse, TextStateResponse, text_update)
#endif
#ifdef USE_SELECT
API_STATE_ENTITY_TYPE_(select::Select, select, ListEntitiesSelectResponse, SelectStateResponse, select_update)
#endif
#ifdef USE_LOCK
API_STATE_ENTITY_TYPE_(lock::Lock, lock, ListEntitiesLockResponse, LockStateResponse, lock_update)
#endif
#ifdef USE_HUMIDIFIER
API_STATE_ENTITY_TYPE_(humidifier::Humidifier, humidifier, ListEntitiesHumidifierResponse, HumidifierStateResponse,
                       humidifier_update)
#endif
#ifdef USE_VALVE
API_STATE_ENTITY_TYPE_(valve::Valve, valve, ListEntitiesValveResponse, ValveStateResponse, valve_update)
#endif
#ifdef USE_MEDIA_PLAYER
API_STATE_ENTITY_TYPE_(media_player::MediaPlayer, media_player, ListEntitiesMediaPlayerResponse,
                       MediaPlayerStateResponse, media_player_update)
#endif
#ifdef USE_ALARM_CONTROL_PANEL
API_STATE_ENTITY_TYPE_(alarm_control_panel::AlarmControlPanel, alarm_control_panel,
                       ListEntitiesAlarmControlPanelResponse, AlarmControlPanelStateResponse,
                       alarm_control_panel_update)
#endif
#ifdef USE_WATER_HEATER
API_STATE_ENTITY_TYPE_(water_heater::WaterHeater, water_heater, ListEntitiesWaterHeaterResponse,
                       WaterHeaterStateResponse, water_heater_update)
#endif
#ifdef USE_CAMERA
API_ENTITY_TYPE_(camera::Camera, camera, ListEntitiesCameraResponse)
#endif
#ifdef USE_INFRARED
API_ENTITY_TYPE_(infrared::Infrared, infrared, ListEntitiesInfraredResponse)
#endif
#ifdef USE_RADIO_FREQUENCY
API_ENTITY_TYPE_(radio_frequency::RadioFrequency, radio_frequency, ListEntitiesRadioFrequencyResponse)
#endif
#ifdef USE_EVENT
// Event states carry an event type, so dispatch and APIServer::on_event() are hand-written
API_ENTITY_TYPE_(event::Event, event, ListEntitiesEventResponse)
#endif
#ifdef USE_UPDATE
API_STATE_ENTITY_TYPE_(update::UpdateEntity, update, ListEntitiesUpdateResponse, UpdateStateResponse, update)
#endif
// NOLINTEND(misc-definitions-in-headers)
