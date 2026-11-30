import esphome.codegen as cg

ALLOWED_UNITS = "allowed_units"
DEVICE_TYPE = "device_type"
ROLE = "role"
CONF_CLUSTERS = "clusters"
CONF_ATTRIBUTES = "attributes"
CONF_ATTRIBUTE_ID = "attribute_id"
KEY_ZIGBEE_ATTRIBUTES = "zigbee_attributes"
CONNECT = "connect"
ACCESS = "access"
SCALE = "scale"
KEY_ZIGBEE_EP = "zigbee_ep"
KEY_ZIGBEE_EP_NO_NUM = "zigbee_ep_no_num"
KEY_ZIGBEE_FIRST_EP_CL = "zigbee_first_ep_cl"

DEVICE_ID = {
    "ON_OFF_OUTPUT": cg.RawExpression("EZB_ZHA_ON_OFF_OUTPUT_DEVICE_ID"),
    "RANGE_EXTENDER": cg.RawExpression("EZB_ZHA_RANGE_EXTENDER_DEVICE_ID"),
    "MAINS_POWER_OUTLET": cg.RawExpression("EZB_ZHA_MAINS_POWER_OUTLET_DEVICE_ID"),
    "SIMPLE_SENSOR": cg.RawExpression("EZB_ZHA_SIMPLE_SENSOR_DEVICE_ID"),
    "LIGHT_SENSOR": cg.RawExpression("EZB_ZHA_LIGHT_SENSOR_DEVICE_ID"),
    "OCCUPANCY_SENSOR": cg.RawExpression("EZB_ZHA_OCCUPANCY_SENSOR_DEVICE_ID"),
    "TEMPERATURE_SENSOR": cg.RawExpression("EZB_ZHA_TEMPERATURE_SENSOR_DEVICE_ID"),
    "PRESSURE_SENSOR": cg.RawExpression("EZB_ZHA_PRESSURE_SENSOR_DEVICE_ID"),
    "FLOW_SENSOR": cg.RawExpression("EZB_ZHA_FLOW_SENSOR_DEVICE_ID"),
    "CUSTOM_ATTR": 0xFFF2,
}
cluster_id = cg.esphome_ns.enum("ezb_zcl_cluster_id_e")
CLUSTER_ID = cluster_id.options(
    "BASIC",
    "POWER_CONFIG",
    "ON_OFF",
    "TIME",
    "ANALOG_INPUT",
    "ANALOG_OUTPUT",
    "BINARY_INPUT",
    "BINARY_OUTPUT",
    "ILLUMINANCE_MEASUREMENT",
    "TEMPERATURE_MEASUREMENT",
    "PRESSURE_MEASUREMENT",
    "FLOW_MEASUREMENT",
    "REL_HUMIDITY_MEASUREMENT",
    "OCCUPANCY_SENSING",
    "CARBON_DIOXIDE_MEASUREMENT",
    "PM2_5_MEASUREMENT",
    prefix="EZB_ZCL_CLUSTER_ID_",
)
CLUSTER_ID_VALUE = {
    "BASIC": 0x0000,
    "POWER_CONFIG": 0x0001,
    "ON_OFF": 0x0006,
    "TIME": 0x000A,
    "ANALOG_INPUT": 0x000C,
    "ANALOG_OUTPUT": 0x000D,
    "BINARY_INPUT": 0x000F,
    "BINARY_OUTPUT": 0x0010,
    "ILLUMINANCE_MEASUREMENT": 0x0400,
    "TEMPERATURE_MEASUREMENT": 0x0402,
    "PRESSURE_MEASUREMENT": 0x0403,
    "FLOW_MEASUREMENT": 0x0404,
    "REL_HUMIDITY_MEASUREMENT": 0x0405,
    "OCCUPANCY_SENSING": 0x0406,
    "CARBON_DIOXIDE_MEASUREMENT": 0x040D,
    "PM2_5_MEASUREMENT": 0x042A,
}
CLUSTER_ID_BY_VALUE = {value: name for name, value in CLUSTER_ID_VALUE.items()}
CLUSTER_ROLE = {
    "SERVER": cg.RawExpression("EZB_ZCL_CLUSTER_SERVER"),
    "CLIENT": cg.RawExpression("EZB_ZCL_CLUSTER_CLIENT"),
}
attr_type = cg.esphome_ns.enum("ezb_zcl_attr_type_e")
ATTR_TYPE = attr_type.options(
    "BOOL",
    "MAP8",
    "UINT8",
    "UINT16",
    "UINT32",
    "INT8",
    "INT16",
    "ENUM8",
    "ENUM16",
    "STRING",
    "SINGLE",
    "DOUBLE",
    prefix="EZB_ZCL_ATTR_TYPE_",
)

ATTR_ACCESS = {
    "READ": 1,
    "WRITE": 2,
    "REPORT": 4,
}
