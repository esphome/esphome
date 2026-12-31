import esphome.codegen as cg
from esphome.components import esp32_ble
from esphome.components.esp32 import request_bluetooth
from esphome.components.esp32_ble import CONF_BLE_ID
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TX_POWER, CONF_TYPE, CONF_UUID
from esphome.core import CORE
from esphome.types import ConfigType

AUTO_LOAD = ["esp32_ble"]
DEPENDENCIES = ["esp32"]
DOMAIN = "esp32_ble_beacon"

esp32_ble_beacon_ns = cg.esphome_ns.namespace("esp32_ble_beacon")
ESP32BLEBeacon = esp32_ble_beacon_ns.class_("ESP32BLEBeacon", cg.Component)
CONF_MAJOR = "major"
CONF_MINOR = "minor"
CONF_MIN_INTERVAL = "min_interval"
CONF_MAX_INTERVAL = "max_interval"
CONF_MEASURED_POWER = "measured_power"


# A controller on another chip sets its own transmit power
_EXTERNAL_CONTROLLERS = ("esp32_hosted", "ble_hci_uart")
_TX_POWER = cv.All(cv.decibel, cv.enum(esp32_ble.TX_POWER_LEVELS, int=True))


def validate_config(config: ConfigType) -> ConfigType:
    if config[CONF_MIN_INTERVAL] > config.get(CONF_MAX_INTERVAL):
        raise cv.Invalid("min_interval must be <= max_interval")
    external = next(
        (c for c in _EXTERNAL_CONTROLLERS if c in CORE.loaded_integrations), None
    )
    if external is None:
        config.setdefault(CONF_TX_POWER, _TX_POWER("3dBm"))
    elif CONF_TX_POWER in config:
        raise cv.Invalid(
            f"This option is not compatible with component {external}",
            path=[CONF_TX_POWER],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ESP32BLEBeacon),
            cv.GenerateID(CONF_BLE_ID): cv.use_id(esp32_ble.ESP32BLE),
            cv.Required(CONF_TYPE): cv.one_of("IBEACON", upper=True),
            cv.Required(CONF_UUID): cv.uuid,
            cv.Optional(CONF_MAJOR, default=10167): cv.uint16_t,
            cv.Optional(CONF_MINOR, default=61958): cv.uint16_t,
            cv.Optional(CONF_MIN_INTERVAL, default="100ms"): cv.time_period_range(
                cv.positive_time_period_milliseconds, min="20ms", max="10240ms"
            ),
            cv.Optional(CONF_MAX_INTERVAL, default="100ms"): cv.time_period_range(
                cv.positive_time_period_milliseconds, min="20ms", max="10240ms"
            ),
            cv.Optional(CONF_MEASURED_POWER, default=-59): cv.int_range(
                min=-128, max=0
            ),
            cv.Optional(CONF_TX_POWER): _TX_POWER,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    validate_config,
)

FINAL_VALIDATE_SCHEMA = esp32_ble.validate_variant


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_ESP32_BLE_UUID")

    uuid = config[CONF_UUID].hex
    uuid_arr = [
        cg.RawExpression(f"0x{uuid[i : i + 2]}") for i in range(0, len(uuid), 2)
    ]
    var = cg.new_Pvariable(config[CONF_ID], uuid_arr)

    parent = await cg.get_variable(config[esp32_ble.CONF_BLE_ID])
    esp32_ble.register_gap_event_handler(parent, var)

    await cg.register_component(var, config)
    cg.add(var.set_major(config[CONF_MAJOR]))
    cg.add(var.set_minor(config[CONF_MINOR]))
    cg.add(var.set_min_interval(config[CONF_MIN_INTERVAL]))
    cg.add(var.set_max_interval(config[CONF_MAX_INTERVAL]))
    cg.add(var.set_measured_power(config[CONF_MEASURED_POWER]))

    # TX power control only available on native Bluetooth (not ESP-Hosted)
    cg.add_optional(var.set_tx_power, config.get(CONF_TX_POWER))

    cg.add_define("USE_ESP32_BLE_ADVERTISING")

    request_bluetooth()
