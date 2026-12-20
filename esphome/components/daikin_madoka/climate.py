import esphome.codegen as cg
from esphome.components import (
    binary_sensor,
    ble_client,
    button,
    climate,
    esp32_ble,
    number,
    select,
    sensor,
    text_sensor,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_POWER,
    CONF_UPDATE_INTERVAL,
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_TEMPERATURE_DELTA,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_BRIGHTNESS_6,
    ICON_FAN,
    ICON_TIMER,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_HOUR,
    __version__ as ESPHOME_VERSION,
)
from esphome.core import Version
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@Petapton"]
DEPENDENCIES = ["ble_client"]

CONF_ADAPTIVE_SETPOINTS = "adaptive_setpoints"
CONF_AUTO_TARGET = "auto_target"
CONF_CONTROLS = "controls"
CONF_COOL_TARGET = "cool_target"
CONF_HEAT_TARGET = "heat_target"
CONF_INITIAL_LAYOUT = "initial_layout"
CONF_READINGS = "readings"
CONF_RESET_FILTER = "reset_filter"
CONF_TEMPERATURE_PROFILE = "temperature_profile"


def AUTO_LOAD(config: ConfigType | None) -> list[str]:
    # The extended driver declares all six child entity types. Climate-only
    # configurations do not need any of their platform dependencies.
    if config is None or config.get(CONF_READINGS) or config.get(CONF_CONTROLS):
        return ["sensor", "binary_sensor", "text_sensor", "number", "select", "button"]
    return []


daikin_madoka_ns = cg.esphome_ns.namespace("daikin_madoka")
DaikinMadoka = daikin_madoka_ns.class_(
    "DaikinMadoka", climate.Climate, ble_client.BLEClientNode, cg.PollingComponent
)
MadokaTarget = daikin_madoka_ns.class_("MadokaTarget", number.Number)
MadokaDisplayLevel = daikin_madoka_ns.class_("MadokaDisplayLevel", number.Number)
MadokaFanSpeed = daikin_madoka_ns.class_("MadokaFanSpeed", select.Select)
MadokaFilterReset = daikin_madoka_ns.class_("MadokaFilterReset", button.Button)

# Keep the keys in sync with the driver's set_<key>_<domain> setters.
_TEMPERATURE = {
    "device_class": DEVICE_CLASS_TEMPERATURE,
    "unit_of_measurement": UNIT_CELSIUS,
    "accuracy_decimals": 1,
}
_DIAGNOSTIC = {"entity_category": ENTITY_CATEGORY_DIAGNOSTIC}
SENSORS = {
    **{
        key: sensor.sensor_schema(
            device_class=DEVICE_CLASS_DURATION,
            unit_of_measurement=UNIT_HOUR,
            accuracy_decimals=0,
            icon=ICON_TIMER,
            **_DIAGNOSTIC,
        )
        for key in ("indoor_hours", "fan_hours", "power_hours")
    },
    "room_temperature": sensor.sensor_schema(
        **_TEMPERATURE, state_class=STATE_CLASS_MEASUREMENT
    ),
    "heating_target": sensor.sensor_schema(**_TEMPERATURE),
    "cooling_target": sensor.sensor_schema(**_TEMPERATURE),
    **{
        f"{mode}_{limit}": sensor.sensor_schema(**_TEMPERATURE, **_DIAGNOSTIC)
        for mode in ("heating", "cooling")
        for limit in ("minimum", "maximum")
    },
    "minimum_gap": sensor.sensor_schema(
        device_class=DEVICE_CLASS_TEMPERATURE_DELTA,
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=0,
        **_DIAGNOSTIC,
    ),
    **{
        key: sensor.sensor_schema(icon=icon, accuracy_decimals=0, **_DIAGNOSTIC)
        for key, icon in {
            "setpoint_mode": "mdi:tune",
            "display_contrast": "mdi:contrast",
            "display_brightness": ICON_BRIGHTNESS_6,
            "ring_brightness": "mdi:circle-outline",
        }.items()
    },
}
BINARY_SENSORS = {
    "controller_connected": binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_CONNECTIVITY, **_DIAGNOSTIC
    ),
    CONF_POWER: binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_POWER),
    **{
        key: binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_PROBLEM)
        for key in (
            "filter_cleaning",
            "filter_replacement",
            "error",
            "warning",
            "alarm",
        )
    },
    **{
        key: binary_sensor.binary_sensor_schema(icon=icon, **_DIAGNOSTIC)
        for key, icon in {
            "forced_thermo_off": "mdi:thermostat-off",
            "backup_operation": "mdi:backup-restore",
            "commissioning": "mdi:wrench",
            "quick_start": "mdi:rocket-launch-outline",
            "test_operation": "mdi:test-tube",
            "duty_rotation": "mdi:rotate-right",
            "clean_element": "mdi:air-filter",
            "self_cleaning_filter": "mdi:air-filter",
            "dustbox": "mdi:delete-outline",
            "centralized_control": "mdi:remote",
            "range_enabled": "mdi:thermometer-lines",
        }.items()
    },
    "defrost_hot_start": binary_sensor.binary_sensor_schema(icon="mdi:snowflake-melt"),
    "setback_active": binary_sensor.binary_sensor_schema(
        icon="mdi:thermometer-chevron-down"
    ),
    "schedule_enabled": binary_sensor.binary_sensor_schema(icon="mdi:calendar-clock"),
    "holiday_enabled": binary_sensor.binary_sensor_schema(icon="mdi:calendar-star"),
}
TEXT_SENSORS = {
    CONF_TEMPERATURE_PROFILE: text_sensor.text_sensor_schema(
        icon="mdi:thermostat-auto"
    ),
    "command_status": text_sensor.text_sensor_schema(
        icon="mdi:message-check-outline", **_DIAGNOSTIC
    ),
    "last_fault": text_sensor.text_sensor_schema(icon="mdi:history", **_DIAGNOSTIC),
    "active_fault": text_sensor.text_sensor_schema(icon="mdi:alert-circle-outline"),
    "heating_fan": text_sensor.text_sensor_schema(icon=ICON_FAN),
    "cooling_fan": text_sensor.text_sensor_schema(icon=ICON_FAN),
    **{
        key: text_sensor.text_sensor_schema(**_DIAGNOSTIC)
        for key in (
            "heating_fan_mask",
            "cooling_fan_mask",
            "firmware_version",
            "ble_version",
            "api_version",
            "capability_flags",
            "maintenance_flags",
        )
    },
}
READINGS_SCHEMA = cv.Schema(
    {
        cv.Optional(key): schema
        for group in (SENSORS, BINARY_SENSORS, TEXT_SENSORS)
        for key, schema in group.items()
    }
)

# Each writable field has a protocol tag and, where required, a readback.
TEMPERATURE_TARGETS = {
    CONF_AUTO_TARGET: 0,
    CONF_HEAT_TARGET: 0x21,
    CONF_COOL_TARGET: 0x20,
}
DISPLAY_FIELDS = {
    "screen_contrast": (0x31, "display_contrast", "mdi:contrast"),
    "screen_brightness": (0x32, "display_brightness", ICON_BRIGHTNESS_6),
    "led_ring": (0x33, "ring_brightness", "mdi:circle-outline"),
}
FAN_FIELDS = {
    "cooling_speed": (0x20, "cooling_fan"),
    "heating_speed": (0x21, "heating_fan"),
}
CONTROLS_SCHEMA = cv.All(
    cv.Schema(
        {
            **{
                cv.Optional(key): number.number_schema(
                    MadokaTarget,
                    device_class=DEVICE_CLASS_TEMPERATURE,
                    unit_of_measurement=UNIT_CELSIUS,
                    icon="mdi:thermostat",
                )
                for key in TEMPERATURE_TARGETS
            },
            **{
                cv.Optional(key): number.number_schema(
                    MadokaDisplayLevel,
                    icon=icon,
                    entity_category=ENTITY_CATEGORY_CONFIG,
                )
                for key, (_, _, icon) in DISPLAY_FIELDS.items()
            },
            **{
                cv.Optional(key): select.select_schema(MadokaFanSpeed, icon=ICON_FAN)
                for key in FAN_FIELDS
            },
            cv.Optional(CONF_RESET_FILTER): button.button_schema(
                MadokaFilterReset,
                icon="mdi:air-filter",
                entity_category=ENTITY_CATEGORY_CONFIG,
            ),
        }
    ),
    cv.key_requires(CONF_AUTO_TARGET, CONF_HEAT_TARGET, CONF_COOL_TARGET),
)


def _validate_options(config: ConfigType) -> ConfigType:
    readings = config.get(CONF_READINGS, {})
    controls = config.get(CONF_CONTROLS, {})
    if CONF_INITIAL_LAYOUT in config and CONF_AUTO_TARGET not in controls:
        raise cv.Invalid(
            "initial_layout requires controls.auto_target", path=[CONF_INITIAL_LAYOUT]
        )
    required = {
        key: field[1] for key, field in {**DISPLAY_FIELDS, **FAN_FIELDS}.items()
    }
    required[CONF_RESET_FILTER] = "filter_cleaning"
    for key, reading in required.items():
        if key in controls and reading not in readings:
            raise cv.Invalid(
                f"{key} requires readings.{reading}", path=[CONF_CONTROLS, key]
            )

    if (
        CONF_TEMPERATURE_PROFILE in readings
        or TEMPERATURE_TARGETS.keys() & controls.keys()
    ):
        config[CONF_ADAPTIVE_SETPOINTS] = True
    if (
        config[CONF_ADAPTIVE_SETPOINTS]
        and config[CONF_UPDATE_INTERVAL].total_milliseconds >= 45000
    ):
        raise cv.Invalid(
            "adaptive_setpoints requires an update_interval shorter than 45s",
            path=[CONF_UPDATE_INTERVAL],
        )
    return config


CONFIG_SCHEMA = cv.All(
    climate.climate_schema(DaikinMadoka)
    .extend(ble_client.BLE_CLIENT_SCHEMA)
    .extend(
        {
            cv.Optional(CONF_ADAPTIVE_SETPOINTS, default=False): cv.boolean,
            cv.Optional(CONF_READINGS): READINGS_SCHEMA,
            cv.Optional(CONF_CONTROLS): CONTROLS_SCHEMA,
            cv.Optional(CONF_INITIAL_LAYOUT): cv.one_of(
                "linked", "independent", lower=True
            ),
        }
    )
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

    readings = config.get(CONF_READINGS, {})
    controls = config.get(CONF_CONTROLS, {})
    if config[CONF_ADAPTIVE_SETPOINTS] or readings or controls:
        cg.add_define("USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS")
    if config[CONF_ADAPTIVE_SETPOINTS]:
        cg.add(var.enable_adaptive_setpoints())
    if not (readings or controls):
        return
    cg.add_define("USE_DAIKIN_MADOKA_EXTENDED")

    if readings:
        for group, domain, create in (
            (SENSORS, "sensor", sensor.sub_sensors(readings)),
            (
                BINARY_SENSORS,
                "binary_sensor",
                binary_sensor.sub_binary_sensors(readings),
            ),
            (TEXT_SENSORS, "text_sensor", text_sensor.sub_text_sensors(readings)),
        ):
            for key in group:
                await create(key, getattr(var, f"set_{key}_{domain}"))
        cg.add(var.enable_readings())

    if CONF_INITIAL_LAYOUT in config:
        cg.add(
            var.set_initial_independent(config[CONF_INITIAL_LAYOUT] == "independent")
        )
    numbers = number.sub_numbers(controls)
    for key, tag in TEMPERATURE_TARGETS.items():
        await numbers(
            key,
            getattr(var, f"set_{key}_number"),
            var,
            tag,
            min_value=16,
            max_value=32,
            step=1,
        )
    for key, (tag, _, _) in DISPLAY_FIELDS.items():
        await numbers(
            key,
            getattr(var, f"set_{key}_number"),
            var,
            tag,
            min_value=0,
            max_value=19,
            step=1,
        )
    speeds = select.sub_selects(controls)
    for key, (tag, _) in FAN_FIELDS.items():
        await speeds(
            key,
            getattr(var, f"set_{key}_select"),
            var,
            tag,
            options=["Auto", "Low", "Medium", "High"],
        )
    await button.sub_buttons(controls)(CONF_RESET_FILTER, None, var)
