import esphome.codegen as cg
from esphome.components import ethernet, text_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_DNS_ADDRESS,
    CONF_IP_ADDRESS,
    CONF_MAC_ADDRESS,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

DEPENDENCIES = ["ethernet"]

ethernet_info_ns = cg.esphome_ns.namespace("ethernet_info")
_request_ip_sensor_slot = cg.slot_counter("ETHERNET_INFO_IP_SENSOR_COUNT")

IPAddressEthernetInfo = ethernet_info_ns.class_(
    "IPAddressEthernetInfo", text_sensor.TextSensor, cg.Component
)

DNSAddressEthernetInfo = ethernet_info_ns.class_(
    "DNSAddressEthernetInfo", text_sensor.TextSensor, cg.Component
)

MACAddressEthernetInfo = ethernet_info_ns.class_(
    "MACAddressEthernetInfo", text_sensor.TextSensor, cg.Component
)

ADDRESS_KEYS = cv.numbered_keys("address_{}", 5, start=0)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_IP_ADDRESS): text_sensor.text_sensor_schema(
            IPAddressEthernetInfo, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ).extend(
            cv.indexed_keys(
                ADDRESS_KEYS,
                text_sensor.text_sensor_schema(
                    entity_category=ENTITY_CATEGORY_DIAGNOSTIC
                ),
            )
        ),
        cv.Optional(CONF_DNS_ADDRESS): text_sensor.text_sensor_schema(
            DNSAddressEthernetInfo, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
        cv.Optional(CONF_MAC_ADDRESS): text_sensor.text_sensor_schema(
            MACAddressEthernetInfo, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    # Request Ethernet IP state listener slots - one per sensor type
    if CONF_IP_ADDRESS in config:
        ethernet.request_ethernet_ip_state_listener()
    if CONF_DNS_ADDRESS in config:
        ethernet.request_ethernet_ip_state_listener()

    if conf := config.get(CONF_IP_ADDRESS):
        ip_info = await text_sensor.new_text_sensor(config[CONF_IP_ADDRESS])
        await cg.register_component(ip_info, config[CONF_IP_ADDRESS])
        indexes = [x for x, key in enumerate(ADDRESS_KEYS) if key in conf]
        # One shared array size: the largest highest index of any entry, so add_ip_sensors(x) stays in range
        for _ in range(max(indexes, default=-1) + 1):
            _request_ip_sensor_slot(str(ip_info))
        for x in indexes:
            sens = await text_sensor.new_text_sensor(conf[ADDRESS_KEYS[x]])
            cg.add(ip_info.add_ip_sensors(x, sens))
    if conf := config.get(CONF_DNS_ADDRESS):
        dns_info = await text_sensor.new_text_sensor(conf)
        await cg.register_component(dns_info, conf)
    if conf := config.get(CONF_MAC_ADDRESS):
        mac_info = await text_sensor.new_text_sensor(conf)
        await cg.register_component(mac_info, conf)
