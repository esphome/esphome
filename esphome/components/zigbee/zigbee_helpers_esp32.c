#include "esphome/core/defines.h"
#ifdef USE_ESP32
#ifdef USE_ZIGBEE

#include "zigbee_helpers_esp32.h"
#include "ezbee/zha.h"
#include "esp_log.h"
static const char *TAG = "zigbee.helpers";

static ezb_err_t check_attr_type(ezb_zcl_attr_desc_t attr_desc, uint16_t cluster_id, uint16_t attr_id,
                                 uint8_t attr_type) {
  uint8_t type = ezb_zcl_attr_desc_get_type(attr_desc);
  if (type != attr_type) {
    ESP_LOGE(TAG, "Attribute 0x%04X in cluster 0x%04X has different type (0x%04X) than specified (0x%04X)", attr_id,
             cluster_id, type, attr_type);
    return EZB_ERR_FAIL;
  }
  return EZB_ERR_NONE;
}

ezb_err_t esphome_zb_cluster_add_or_update_attr(uint16_t cluster_id, ezb_zcl_cluster_desc_t cluster_desc,
                                                uint16_t attr_id, uint8_t attr_type, uint8_t attr_access,
                                                const void *value_p) {
  ezb_zcl_attr_desc_t attr_desc = ezb_zcl_cluster_get_attr_desc(cluster_desc, attr_id, EZB_ZCL_STD_MANUF_CODE);
  ezb_err_t ret;
  if (attr_desc != NULL) {
    ret = check_attr_type(attr_desc, cluster_id, attr_id, attr_type);
    if (ret == EZB_ERR_NONE) {
      ret = ezb_zcl_attr_desc_set_value(attr_desc, value_p);
      if (ret == EZB_ERR_NONE && attr_access > 0) {
        ret = ezb_zcl_attr_desc_set_access(attr_desc, attr_access);
      }
      if (ret != EZB_ERR_NONE) {
        ESP_LOGE(TAG, "Error during setup of attribute 0x%04X in cluster 0x%04X (error %d)", attr_id, cluster_id, ret);
      }
    }
    return ret;
  }
  if (attr_access > 0) {
    ret = ezb_zcl_cluster_desc_add_manuf_attr(cluster_desc, attr_id, attr_type, attr_access, EZB_ZCL_STD_MANUF_CODE,
                                              value_p);
    if (ret != EZB_ERR_NONE) {
      ESP_LOGE(TAG, "Attribute 0x%04X not added to cluster 0x%04X (error %d)", attr_id, cluster_id, ret);
    }
    return ret;
  }
  ret = esphome_zb_cluster_add_attr(cluster_id, cluster_desc, attr_id, value_p);
  if (ret != EZB_ERR_NONE) {
    // the cluster helpers only add attributes from the ZCL definition of the cluster
    ESP_LOGE(TAG, "Attribute 0x%04X not added to cluster 0x%04X (error %d); a custom attribute needs 'access'", attr_id,
             cluster_id, ret);
  } else {
    attr_desc = ezb_zcl_cluster_get_attr_desc(cluster_desc, attr_id, EZB_ZCL_STD_MANUF_CODE);
  }

  if (attr_desc != NULL) {
    ret = check_attr_type(attr_desc, cluster_id, attr_id, attr_type);
  }
  return ret;
}

ezb_err_t esphome_zb_add_or_update_cluster(uint16_t cluster_id, ezb_af_ep_desc_t ep_desc, uint8_t role_mask) {
  if (ezb_af_endpoint_get_cluster_desc(ep_desc, cluster_id, role_mask) != NULL) {
    // Cluster already exists, nothing to do
    return EZB_ERR_NONE;
  }
  ezb_zcl_cluster_desc_t cluster_desc;
  cluster_desc = esphome_zb_default_cluster_dscr_create(cluster_id, role_mask);
  return ezb_af_endpoint_add_cluster_desc(ep_desc, cluster_desc);
}

ezb_af_ep_desc_t esphome_zb_zha_default_ep_desc_create(uint8_t ep_id, uint16_t device_id, uint8_t power_source) {
  ezb_af_ep_desc_t ep_desc;
  switch (device_id) {
#ifdef USE_ZB_DEVICE_ON_OFF_SWITCH
    case EZB_ZHA_ON_OFF_SWITCH_DEVICE_ID: {
      ezb_zha_on_off_switch_config_t config = EZB_ZHA_ON_OFF_SWITCH_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_on_off_switch(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_CONFIGURATION_TOOL
    case EZB_ZHA_CONFIGURATION_TOOL_DEVICE_ID: {
      ezb_zha_configuration_tool_config_t config = EZB_ZHA_CONFIGURATION_TOOL_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_configuration_tool(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_MAINS_POWER_OUTLET
    case EZB_ZHA_MAINS_POWER_OUTLET_DEVICE_ID: {
      ezb_zha_mains_power_outlet_config_t config = EZB_ZHA_MAINS_POWER_OUTLET_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_mains_power_outlet(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_DOOR_LOCK
    case EZB_ZHA_DOOR_LOCK_DEVICE_ID: {
      ezb_zha_door_lock_config_t config = EZB_ZHA_DOOR_LOCK_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_door_lock(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_DOOR_LOCK_CONTROLLER
    case EZB_ZHA_DOOR_LOCK_CONTROLLER_DEVICE_ID: {
      ezb_zha_door_lock_controller_config_t config = EZB_ZHA_DOOR_LOCK_CONTROLLER_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_door_lock_controller(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_ON_OFF_LIGHT
    case EZB_ZHA_ON_OFF_LIGHT_DEVICE_ID: {
      ezb_zha_on_off_light_config_t config = EZB_ZHA_ON_OFF_LIGHT_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_on_off_light(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_DIMMABLE_LIGHT
    case EZB_ZHA_DIMMABLE_LIGHT_DEVICE_ID: {
      ezb_zha_dimmable_light_config_t config = EZB_ZHA_DIMMABLE_LIGHT_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_dimmable_light(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_COLOR_DIMMABLE_LIGHT
    case EZB_ZHA_COLOR_DIMMABLE_LIGHT_DEVICE_ID: {
      ezb_zha_color_dimmable_light_config_t config = EZB_ZHA_COLOR_DIMMABLE_LIGHT_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_color_dimmable_light(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_DIMMER_SWITCH
    case EZB_ZHA_DIMMER_SWITCH_DEVICE_ID: {
      ezb_zha_dimmer_switch_config_t config = EZB_ZHA_DIMMER_SWITCH_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_dimmer_switch(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_COLOR_DIMMER_SWITCH
    case EZB_ZHA_COLOR_DIMMER_SWITCH_DEVICE_ID: {
      ezb_zha_color_dimmer_switch_config_t config = EZB_ZHA_COLOR_DIMMER_SWITCH_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_color_dimmer_switch(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_LIGHT_SENSOR
    case EZB_ZHA_LIGHT_SENSOR_DEVICE_ID: {
      ezb_zha_light_sensor_config_t config = EZB_ZHA_LIGHT_SENSOR_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_light_sensor(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_SHADE
    case EZB_ZHA_SHADE_DEVICE_ID: {
      ezb_zha_shade_config_t config = EZB_ZHA_SHADE_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_shade(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_SHADE_CONTROLLER
    case EZB_ZHA_SHADE_CONTROLLER_DEVICE_ID: {
      ezb_zha_shade_controller_config_t config = EZB_ZHA_SHADE_CONTROLLER_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_shade_controller(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_WINDOW_COVERING
    case EZB_ZHA_WINDOW_COVERING_DEVICE_ID: {
      ezb_zha_window_covering_config_t config = EZB_ZHA_WINDOW_COVERING_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_window_covering(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_WINDOW_COVERING_CONTROLLER
    case EZB_ZHA_WINDOW_COVERING_CONTROLLER_DEVICE_ID: {
      ezb_zha_window_covering_controller_config_t config = EZB_ZHA_WINDOW_COVERING_CONTROLLER_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_window_covering_controller(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_THERMOSTAT
    case EZB_ZHA_THERMOSTAT_DEVICE_ID: {
      ezb_zha_thermostat_config_t config = EZB_ZHA_THERMOSTAT_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_thermostat(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_TEMPERATURE_SENSOR
    case EZB_ZHA_TEMPERATURE_SENSOR_DEVICE_ID: {
      ezb_zha_temperature_sensor_config_t config = EZB_ZHA_TEMPERATURE_SENSOR_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_temperature_sensor(ep_id, &config);
      break;
    }
#endif
#ifdef USE_ZB_DEVICE_CUSTOM_GATEWAY
    case EZB_ZHA_CUSTOM_GATEWAY_DEVICE_ID: {
      ezb_zha_custom_gateway_config_t config = EZB_ZHA_CUSTOM_GATEWAY_CONFIG();
      config.basic_cfg.power_source = power_source;
      ep_desc = ezb_zha_create_custom_gateway(ep_id, &config);
      break;
    }
#endif
    default: {
      // For other device IDs no macro exists, so we create an empty endpoint descriptor
      ezb_af_ep_config_t config = {
          .ep_id = ep_id,
          .app_profile_id = EZB_AF_HA_PROFILE_ID,
          .app_device_id = device_id,
          .app_device_version = 0,
      };
      ep_desc = ezb_af_create_endpoint_desc(&config);
      break;
    }
  }
  return ep_desc;
}

ezb_zcl_cluster_desc_t esphome_zb_default_cluster_dscr_create(uint16_t cluster_id, uint8_t role_mask) {
  switch (cluster_id) {
    case EZB_ZCL_CLUSTER_ID_BASIC:
      return ezb_zcl_basic_create_cluster_desc(NULL, role_mask);
#ifdef USE_ZB_CLUSTER_POWER_CONFIG
    case EZB_ZCL_CLUSTER_ID_POWER_CONFIG:
      return ezb_zcl_power_config_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_DEVICE_TEMP_CONFIG
    case EZB_ZCL_CLUSTER_ID_DEVICE_TEMP_CONFIG:
      return ezb_zcl_device_temp_config_create_cluster_desc(NULL, role_mask);
#endif
    case EZB_ZCL_CLUSTER_ID_IDENTIFY:
      return ezb_zcl_identify_create_cluster_desc(NULL, role_mask);
#ifdef USE_ZB_CLUSTER_GROUPS
    case EZB_ZCL_CLUSTER_ID_GROUPS:
      return ezb_zcl_groups_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_SCENES
    case EZB_ZCL_CLUSTER_ID_SCENES:
      return ezb_zcl_scenes_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_ON_OFF
    case EZB_ZCL_CLUSTER_ID_ON_OFF:
      return ezb_zcl_on_off_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_ON_OFF_SWITCH_CONFIG
    case EZB_ZCL_CLUSTER_ID_ON_OFF_SWITCH_CONFIG:
      return ezb_zcl_on_off_switch_config_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_LEVEL
    case EZB_ZCL_CLUSTER_ID_LEVEL:
      return ezb_zcl_level_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_ALARMS
    case EZB_ZCL_CLUSTER_ID_ALARMS:
      return ezb_zcl_alarms_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_TIME
    case EZB_ZCL_CLUSTER_ID_TIME:
      return ezb_zcl_time_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_ANALOG_INPUT
    case EZB_ZCL_CLUSTER_ID_ANALOG_INPUT:
      return ezb_zcl_analog_input_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_ANALOG_OUTPUT
    case EZB_ZCL_CLUSTER_ID_ANALOG_OUTPUT:
      return ezb_zcl_analog_output_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_ANALOG_VALUE
    case EZB_ZCL_CLUSTER_ID_ANALOG_VALUE:
      return ezb_zcl_analog_value_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_BINARY_INPUT
    case EZB_ZCL_CLUSTER_ID_BINARY_INPUT:
      return ezb_zcl_binary_input_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_BINARY_OUTPUT
    case EZB_ZCL_CLUSTER_ID_BINARY_OUTPUT:
      return ezb_zcl_binary_output_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_BINARY_VALUE
    case EZB_ZCL_CLUSTER_ID_BINARY_VALUE:
      return ezb_zcl_binary_value_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_MULTISTATE_INPUT
    case EZB_ZCL_CLUSTER_ID_MULTISTATE_INPUT:
      return ezb_zcl_multistate_input_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_MULTISTATE_OUTPUT
    case EZB_ZCL_CLUSTER_ID_MULTISTATE_OUTPUT:
      return ezb_zcl_multistate_output_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_MULTISTATE_VALUE
    case EZB_ZCL_CLUSTER_ID_MULTISTATE_VALUE:
      return ezb_zcl_multistate_value_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_OTA_UPGRADE
    case EZB_ZCL_CLUSTER_ID_OTA_UPGRADE:
      return ezb_zcl_ota_upgrade_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_POLL_CONTROL
    case EZB_ZCL_CLUSTER_ID_POLL_CONTROL:
      return ezb_zcl_poll_control_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_SHADE_CONFIG
    case EZB_ZCL_CLUSTER_ID_SHADE_CONFIG:
      return ezb_zcl_shade_config_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_DOOR_LOCK
    case EZB_ZCL_CLUSTER_ID_DOOR_LOCK:
      return ezb_zcl_door_lock_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_WINDOW_COVERING
    case EZB_ZCL_CLUSTER_ID_WINDOW_COVERING:
      return ezb_zcl_window_covering_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_THERMOSTAT
    case EZB_ZCL_CLUSTER_ID_THERMOSTAT:
      return ezb_zcl_thermostat_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_FAN_CONTROL
    case EZB_ZCL_CLUSTER_ID_FAN_CONTROL:
      return ezb_zcl_fan_control_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_DEHUMIDIFICATION_CONTROL
    case EZB_ZCL_CLUSTER_ID_DEHUMIDIFICATION_CONTROL:
      return ezb_zcl_dehumidification_control_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_THERMOSTAT_UI_CONFIG
    case EZB_ZCL_CLUSTER_ID_THERMOSTAT_UI_CONFIG:
      return ezb_zcl_thermostat_ui_config_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_COLOR_CONTROL
    case EZB_ZCL_CLUSTER_ID_COLOR_CONTROL:
      return ezb_zcl_color_control_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_ILLUMINANCE_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_ILLUMINANCE_MEASUREMENT:
      return ezb_zcl_illuminance_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_TEMPERATURE_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_TEMPERATURE_MEASUREMENT:
      return ezb_zcl_temperature_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_PRESSURE_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT:
      return ezb_zcl_pressure_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_FLOW_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_FLOW_MEASUREMENT:
      return ezb_zcl_flow_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_REL_HUMIDITY_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT:
      return ezb_zcl_rel_humidity_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_OCCUPANCY_SENSING
    case EZB_ZCL_CLUSTER_ID_OCCUPANCY_SENSING:
      return ezb_zcl_occupancy_sensing_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_PH_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_PH_MEASUREMENT:
      return ezb_zcl_ph_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_EC_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_EC_MEASUREMENT:
      return ezb_zcl_ec_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_WIND_SPEED_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_WIND_SPEED_MEASUREMENT:
      return ezb_zcl_wind_speed_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_CARBON_DIOXIDE_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_CARBON_DIOXIDE_MEASUREMENT:
      return ezb_zcl_carbon_dioxide_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_PM2_5_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_PM2_5_MEASUREMENT:
      return ezb_zcl_pm2_5_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_IAS_ZONE
    case EZB_ZCL_CLUSTER_ID_IAS_ZONE:
      return ezb_zcl_ias_zone_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_IAS_ACE
    case EZB_ZCL_CLUSTER_ID_IAS_ACE:
      return ezb_zcl_ias_ace_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_IAS_WD
    case EZB_ZCL_CLUSTER_ID_IAS_WD:
      return ezb_zcl_ias_wd_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_PRICE
    case EZB_ZCL_CLUSTER_ID_PRICE:
      return ezb_zcl_price_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_METERING
    case EZB_ZCL_CLUSTER_ID_METERING:
      return ezb_zcl_metering_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_METER_IDENTIFICATION
    case EZB_ZCL_CLUSTER_ID_METER_IDENTIFICATION:
      return ezb_zcl_meter_identification_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_ELECTRICAL_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_ELECTRICAL_MEASUREMENT:
      return ezb_zcl_electrical_measurement_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_DIAGNOSTICS
    case EZB_ZCL_CLUSTER_ID_DIAGNOSTICS:
      return ezb_zcl_diagnostics_create_cluster_desc(NULL, role_mask);
#endif
#ifdef USE_ZB_CLUSTER_TOUCHLINK_COMMISSIONING
    case EZB_ZCL_CLUSTER_ID_TOUCHLINK_COMMISSIONING:
      return ezb_zcl_touchlink_commissioning_create_cluster_desc(NULL, role_mask);
#endif
    default: {
      if (cluster_id < 0x8000) {
        // standard clusters are not supported by ezb_zcl_custom_create_cluster_desc
        ESP_LOGE(TAG, "Cluster 0x%04X has no helper; either not supported or missing USE_ZB_CLUSTER_* define?",
                 cluster_id);
      } else if (cluster_id < 0xFC00) {
        // reserved cluster id range not supported by ezb_zcl_custom_create_cluster_desc
        ESP_LOGE(TAG, "Cluster ID 0x%04X is in the reserved range 0x8000 to 0xFBFF", cluster_id);
      }
      ezb_zcl_custom_cluster_config_t config = {0};
      config.cluster_id = cluster_id;
      return ezb_zcl_custom_create_cluster_desc(&config, role_mask);
    }
  }
}

ezb_err_t esphome_zb_cluster_add_attr(uint16_t cluster_id, ezb_zcl_cluster_desc_t cluster_desc, uint16_t attr_id,
                                      const void *value_p) {
  switch (cluster_id) {
    case EZB_ZCL_CLUSTER_ID_BASIC:
      return ezb_zcl_basic_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#ifdef USE_ZB_CLUSTER_POWER_CONFIG
    case EZB_ZCL_CLUSTER_ID_POWER_CONFIG:
      return ezb_zcl_power_config_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_DEVICE_TEMP_CONFIG
    case EZB_ZCL_CLUSTER_ID_DEVICE_TEMP_CONFIG:
      return ezb_zcl_device_temp_config_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
    case EZB_ZCL_CLUSTER_ID_IDENTIFY:
      return ezb_zcl_identify_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#ifdef USE_ZB_CLUSTER_GROUPS
    case EZB_ZCL_CLUSTER_ID_GROUPS:
      return ezb_zcl_groups_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_SCENES
    case EZB_ZCL_CLUSTER_ID_SCENES:
      return ezb_zcl_scenes_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_ON_OFF
    case EZB_ZCL_CLUSTER_ID_ON_OFF:
      return ezb_zcl_on_off_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_ON_OFF_SWITCH_CONFIG
    case EZB_ZCL_CLUSTER_ID_ON_OFF_SWITCH_CONFIG:
      return ezb_zcl_on_off_switch_config_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_LEVEL
    case EZB_ZCL_CLUSTER_ID_LEVEL:
      return ezb_zcl_level_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_ALARMS
    case EZB_ZCL_CLUSTER_ID_ALARMS:
      return ezb_zcl_alarms_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_TIME
    case EZB_ZCL_CLUSTER_ID_TIME:
      return ezb_zcl_time_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_ANALOG_INPUT
    case EZB_ZCL_CLUSTER_ID_ANALOG_INPUT:
      return ezb_zcl_analog_input_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_ANALOG_OUTPUT
    case EZB_ZCL_CLUSTER_ID_ANALOG_OUTPUT:
      return ezb_zcl_analog_output_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_ANALOG_VALUE
    case EZB_ZCL_CLUSTER_ID_ANALOG_VALUE:
      return ezb_zcl_analog_value_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_BINARY_INPUT
    case EZB_ZCL_CLUSTER_ID_BINARY_INPUT:
      return ezb_zcl_binary_input_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_BINARY_OUTPUT
    case EZB_ZCL_CLUSTER_ID_BINARY_OUTPUT:
      return ezb_zcl_binary_output_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_BINARY_VALUE
    case EZB_ZCL_CLUSTER_ID_BINARY_VALUE:
      return ezb_zcl_binary_value_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_MULTISTATE_INPUT
    case EZB_ZCL_CLUSTER_ID_MULTISTATE_INPUT:
      return ezb_zcl_multistate_input_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_MULTISTATE_OUTPUT
    case EZB_ZCL_CLUSTER_ID_MULTISTATE_OUTPUT:
      return ezb_zcl_multistate_output_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_MULTISTATE_VALUE
    case EZB_ZCL_CLUSTER_ID_MULTISTATE_VALUE:
      return ezb_zcl_multistate_value_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_OTA_UPGRADE
    case EZB_ZCL_CLUSTER_ID_OTA_UPGRADE:
      return ezb_zcl_ota_upgrade_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_POLL_CONTROL
    case EZB_ZCL_CLUSTER_ID_POLL_CONTROL:
      return ezb_zcl_poll_control_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_SHADE_CONFIG
    case EZB_ZCL_CLUSTER_ID_SHADE_CONFIG:
      return ezb_zcl_shade_config_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_DOOR_LOCK
    case EZB_ZCL_CLUSTER_ID_DOOR_LOCK:
      return ezb_zcl_door_lock_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_WINDOW_COVERING
    case EZB_ZCL_CLUSTER_ID_WINDOW_COVERING:
      return ezb_zcl_window_covering_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_THERMOSTAT
    case EZB_ZCL_CLUSTER_ID_THERMOSTAT:
      return ezb_zcl_thermostat_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_FAN_CONTROL
    case EZB_ZCL_CLUSTER_ID_FAN_CONTROL:
      return ezb_zcl_fan_control_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_DEHUMIDIFICATION_CONTROL
    case EZB_ZCL_CLUSTER_ID_DEHUMIDIFICATION_CONTROL:
      return ezb_zcl_dehumidification_control_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_THERMOSTAT_UI_CONFIG
    case EZB_ZCL_CLUSTER_ID_THERMOSTAT_UI_CONFIG:
      return ezb_zcl_thermostat_ui_config_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_COLOR_CONTROL
    case EZB_ZCL_CLUSTER_ID_COLOR_CONTROL:
      return ezb_zcl_color_control_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_ILLUMINANCE_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_ILLUMINANCE_MEASUREMENT:
      return ezb_zcl_illuminance_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_TEMPERATURE_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_TEMPERATURE_MEASUREMENT:
      return ezb_zcl_temperature_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_PRESSURE_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT:
      return ezb_zcl_pressure_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_FLOW_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_FLOW_MEASUREMENT:
      return ezb_zcl_flow_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_REL_HUMIDITY_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT:
      return ezb_zcl_rel_humidity_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_OCCUPANCY_SENSING
    case EZB_ZCL_CLUSTER_ID_OCCUPANCY_SENSING:
      return ezb_zcl_occupancy_sensing_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_PH_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_PH_MEASUREMENT:
      return ezb_zcl_ph_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_EC_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_EC_MEASUREMENT:
      return ezb_zcl_ec_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_WIND_SPEED_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_WIND_SPEED_MEASUREMENT:
      return ezb_zcl_wind_speed_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_CARBON_DIOXIDE_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_CARBON_DIOXIDE_MEASUREMENT:
      return ezb_zcl_carbon_dioxide_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_PM2_5_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_PM2_5_MEASUREMENT:
      return ezb_zcl_pm2_5_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_IAS_ZONE
    case EZB_ZCL_CLUSTER_ID_IAS_ZONE:
      return ezb_zcl_ias_zone_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_IAS_ACE
    case EZB_ZCL_CLUSTER_ID_IAS_ACE:
      return ezb_zcl_ias_ace_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_IAS_WD
    case EZB_ZCL_CLUSTER_ID_IAS_WD:
      return ezb_zcl_ias_wd_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_PRICE
    case EZB_ZCL_CLUSTER_ID_PRICE:
      return ezb_zcl_price_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_METERING
    case EZB_ZCL_CLUSTER_ID_METERING:
      return ezb_zcl_metering_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_METER_IDENTIFICATION
    case EZB_ZCL_CLUSTER_ID_METER_IDENTIFICATION:
      return ezb_zcl_meter_identification_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_ELECTRICAL_MEASUREMENT
    case EZB_ZCL_CLUSTER_ID_ELECTRICAL_MEASUREMENT:
      return ezb_zcl_electrical_measurement_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_DIAGNOSTICS
    case EZB_ZCL_CLUSTER_ID_DIAGNOSTICS:
      return ezb_zcl_diagnostics_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
#ifdef USE_ZB_CLUSTER_TOUCHLINK_COMMISSIONING
    case EZB_ZCL_CLUSTER_ID_TOUCHLINK_COMMISSIONING:
      return ezb_zcl_touchlink_commissioning_cluster_desc_add_attr(cluster_desc, attr_id, value_p);
#endif
    default:
      return EZB_ERR_NOT_FOUND;
  }
}

#endif
#endif
