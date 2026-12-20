import esphome.codegen as cg
from esphome.components import ble_client, climate, esp32_ble
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL, __version__ as ESPHOME_VERSION
from esphome.core import Version
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["ble_client"]

CONF_ADAPTIVE_SETPOINTS = "adaptive_setpoints"

SETPOINT_EXPIRY_MS = 45_000
# Leave time for queued commands, BLE retries and the setpoint reply.
MAX_ADAPTIVE_INTERVAL_MS = SETPOINT_EXPIRY_MS - 15_000

daikin_madoka_ns = cg.esphome_ns.namespace("daikin_madoka")
DaikinMadoka = daikin_madoka_ns.class_(
    "DaikinMadoka", climate.Climate, ble_client.BLEClientNode, cg.PollingComponent
)


def _validate_options(config: ConfigType) -> ConfigType:
    if (
        config[CONF_ADAPTIVE_SETPOINTS]
        and config[CONF_UPDATE_INTERVAL].total_milliseconds > MAX_ADAPTIVE_INTERVAL_MS
    ):
        raise cv.Invalid(
            "adaptive_setpoints requires an update_interval of "
            f"{MAX_ADAPTIVE_INTERVAL_MS // 1000}s or less",
            path=[CONF_UPDATE_INTERVAL],
        )
    return config


CONFIG_SCHEMA = cv.All(
    climate.climate_schema(DaikinMadoka)
    .extend(ble_client.BLE_CLIENT_SCHEMA)
    .extend({cv.Optional(CONF_ADAPTIVE_SETPOINTS, default=False): cv.boolean})
    .extend(cv.polling_component_schema("10s")),
    _validate_options,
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
    # Older builders do not accept the preferences keyword.
    if Version.parse(ESPHOME_VERSION) < Version(2027, 1, 0):
        await climate.register_climate(var, config)
    else:
        await climate.register_climate(var, config, preferences=False)

    if config[CONF_ADAPTIVE_SETPOINTS]:
        cg.add_define("USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS")
        cg.add_define("DAIKIN_MADOKA_SETPOINT_EXPIRY_MS", SETPOINT_EXPIRY_MS)
        cg.add(var.enable_adaptive_setpoints())
