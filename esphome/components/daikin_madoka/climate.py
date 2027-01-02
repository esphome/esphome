import esphome.codegen as cg
from esphome.components import ble_client, climate, esp32_ble
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["ble_client"]

CONF_SYNC_FAN_SPEEDS = "sync_fan_speeds"


def AUTO_LOAD(config: ConfigType | None) -> list[str]:
    return (
        ["number", "select", "text_sensor"]
        if config is None or config.get(CONF_SYNC_FAN_SPEEDS)
        else []
    )


daikin_madoka_ns = cg.esphome_ns.namespace("daikin_madoka")
DaikinMadoka = daikin_madoka_ns.class_(
    "DaikinMadoka", climate.Climate, ble_client.BLEClientNode, cg.PollingComponent
)

CONFIG_SCHEMA = (
    climate.climate_schema(DaikinMadoka)
    .extend(ble_client.BLE_CLIENT_SCHEMA)
    .extend({cv.Optional(CONF_SYNC_FAN_SPEEDS, default=False): cv.boolean})
    .extend(cv.polling_component_schema("10s"))
)

# IO capabilities that can confirm a numeric comparison pairing
_NUMERIC_COMPARISON_CAPABILITIES = ("display_yes_no", "keyboard_display")


def _final_validate(config: ConfigType) -> None:
    # Pairing uses numeric comparison (NC_REQ). The esp32_ble default ("none")
    # cannot satisfy the MITM encryption request and fails silently at runtime.
    io_capability = fv.full_config.get()[esp32_ble.DOMAIN][esp32_ble.CONF_IO_CAPABILITY]
    if io_capability not in _NUMERIC_COMPARISON_CAPABILITIES:
        raise cv.Invalid(
            "daikin_madoka requires MITM-capable BLE pairing (numeric comparison), "
            "set 'esp32_ble' 'io_capability' to 'display_yes_no' or 'keyboard_display' "
            f"(found '{io_capability}')"
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = await ble_client.new_ble_node_component(config)
    await climate.register_climate(var, config, preferences=False)
    if config[CONF_SYNC_FAN_SPEEDS]:
        cg.add_define("USE_DAIKIN_MADOKA_CONTROLS")
        cg.add(var.enable_fan_sync())
