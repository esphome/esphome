from collections.abc import Callable, Coroutine
from dataclasses import dataclass, field
import logging
import re
import sys
from typing import Any

from esphome import pins
import esphome.codegen as cg
from esphome.components import esp32
from esphome.components.esp32 import (
    VARIANT_ESP32,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32H2,
    VARIANT_ESP32H4,
    VARIANT_ESP32H21,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
    get_esp32_variant,
)
from esphome.components.esp32.gpio_esp32_c5 import esp32_c5_validate_lp_i2c
from esphome.components.esp32.gpio_esp32_c6 import esp32_c6_validate_lp_i2c
from esphome.components.esp32.gpio_esp32_p4 import esp32_p4_validate_lp_i2c
from esphome.components.esp32.gpio_esp32_s31 import esp32_s31_validate_lp_i2c
from esphome.components.libretiny import get_libretiny_family
from esphome.components.libretiny.const import FAMILY_RTL8720C
from esphome.components.zephyr import (
    zephyr_add_overlay,
    zephyr_add_prj_conf,
    zephyr_data,
)
from esphome.components.zephyr.const import KEY_BOARD
from esphome.config_helpers import filter_source_files_from_platform
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_DEVICE,
    CONF_FREQUENCY,
    CONF_I2C_ID,
    CONF_INVERTED,
    CONF_LOW_POWER_MODE,
    CONF_MODE,
    CONF_NUMBER,
    CONF_SCAN,
    CONF_SCL,
    CONF_SDA,
    CONF_TIMEOUT,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_HOST,
    PLATFORM_NRF52,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
    PlatformFramework,
)
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    core_data_accessor,
    coroutine_with_priority,
)
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

DOMAIN = "i2c"
LOGGER = logging.getLogger(__name__)
CODEOWNERS = ["@esphome/core"]
i2c_ns = cg.esphome_ns.namespace("i2c")
I2CBus = i2c_ns.class_("I2CBus")
InternalI2CBus = i2c_ns.class_("InternalI2CBus", I2CBus)
ArduinoI2CBus = i2c_ns.class_("ArduinoI2CBus", InternalI2CBus, cg.Component)
IDFI2CBus = i2c_ns.class_("IDFI2CBus", InternalI2CBus, cg.Component)
ZephyrI2CBus = i2c_ns.class_("ZephyrI2CBus", I2CBus, cg.Component)
HostI2CBus = i2c_ns.class_("HostI2CBus", I2CBus, cg.Component)
SoftwareI2CBus = i2c_ns.class_("SoftwareI2CBus", I2CBus, cg.Component)
RTL87xxI2CBus = i2c_ns.class_("RTL87xxI2CBus", InternalI2CBus, cg.Component)
I2CDevice = i2c_ns.class_("I2CDevice")

# SCL/SDA pin pairs routed to I2C0 on RTL8720C boards.
RTL8720C_I2C_PIN_PAIRS = {(2, 3), (11, 12), (15, 16), (19, 20)}

ESP32_I2C_CAPABILITIES = {
    # https://github.com/espressif/esp-idf/blob/master/components/soc/esp32/include/soc/soc_caps.h
    VARIANT_ESP32: {"NUM": 2, "HP": 2},
    VARIANT_ESP32C2: {"NUM": 1, "HP": 1},
    VARIANT_ESP32C3: {"NUM": 1, "HP": 1},
    VARIANT_ESP32C5: {"NUM": 2, "HP": 1, "LP": 1},
    VARIANT_ESP32C6: {"NUM": 2, "HP": 1, "LP": 1},
    VARIANT_ESP32C61: {"NUM": 1, "HP": 1},
    VARIANT_ESP32H2: {"NUM": 2, "HP": 2},
    VARIANT_ESP32H4: {"NUM": 2, "HP": 2},
    VARIANT_ESP32H21: {"NUM": 2, "HP": 2},
    VARIANT_ESP32P4: {"NUM": 3, "HP": 2, "LP": 1},
    VARIANT_ESP32S2: {"NUM": 2, "HP": 2},
    VARIANT_ESP32S3: {"NUM": 2, "HP": 2},
    VARIANT_ESP32S31: {"NUM": 3, "HP": 2, "LP": 1},
}
VALIDATE_LP_I2C = {
    VARIANT_ESP32C5: esp32_c5_validate_lp_i2c,
    VARIANT_ESP32C6: esp32_c6_validate_lp_i2c,
    VARIANT_ESP32P4: esp32_p4_validate_lp_i2c,
    VARIANT_ESP32S31: esp32_s31_validate_lp_i2c,
}
LP_I2C_VARIANT = list(VALIDATE_LP_I2C.keys())

CONF_SDA_PULLUP_ENABLED = "sda_pullup_enabled"
CONF_SCL_PULLUP_ENABLED = "scl_pullup_enabled"
MULTI_CONF = True


def validate_device(value: Any) -> str:
    value = cv.string(value)
    if not re.match(r"^/(?:[^/]+/)*[^/]+$", value):
        raise cv.Invalid("Device must be an absolute device path (e.g., /dev/i2c-0)")
    return value


def _is_rtl8720c() -> bool:
    return CORE.is_libretiny and get_libretiny_family() == FAMILY_RTL8720C


def _bus_declare_type(value: Any) -> ID:
    if CORE.is_esp32:
        return cv.declare_id(IDFI2CBus)(value)
    if CORE.is_libretiny:
        return cv.declare_id(RTL87xxI2CBus if _is_rtl8720c() else SoftwareI2CBus)(
            value
        )
    if CORE.using_arduino:
        return cv.declare_id(ArduinoI2CBus)(value)
    if CORE.using_zephyr:
        return cv.declare_id(ZephyrI2CBus)(value)
    if CORE.is_host:
        return cv.declare_id(HostI2CBus)(value)
    raise NotImplementedError


def _rp2040_i2c_controller(pin: int) -> int:
    """Return the I2C controller number (0 or 1) for a given RP2040/RP2350 GPIO pin.

    See RP2040 datasheet Table 2 (section 1.4.3, "GPIO Functions"):
    https://datasheets.raspberrypi.com/rp2040/rp2040-datasheet.pdf
    See RP2350 datasheet Table 7 (section 9.4, "Function Select"):
    https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf
    """
    return (pin // 2) % 2


def _rtl8720c_pin_number(value: Any) -> int:
    # The LibreTiny pin schema does not allow input+output mode, so validate the pin
    # as an output pin and keep only its number.
    if isinstance(value, dict):
        if CONF_MODE in value or CONF_INVERTED in value:
            raise cv.Invalid(
                "This variable only supports pin numbers, not full pin schemas "
                "(with inverted and mode)."
            )
        value = value[CONF_NUMBER]
    return pins.gpio_output_pin_schema(value)[CONF_NUMBER]


def _i2c_pin_number(value: Any) -> Any:
    if CORE.is_libretiny:
        if _is_rtl8720c():
            # The hardware controller uses fixed pin pairs and does not support pin options.
            return _rtl8720c_pin_number(value)
        # The software bus on LibreTiny drives the pins through the GPIO pin objects and
        # switches them between input with pull-up and output at runtime.
        return pins.internal_gpio_input_pullup_pin_schema(value)
    return pins.internal_gpio_pin_number(value)


def _validate_pins_in_bus_domain(config: ConfigType) -> None:
    """Reject nRF54L bus pins outside its power domain, or on two different ports.

    The datasheet lets a peripheral use only the GPIO ports of its own power domain, and all its pins
    must be on one port.
    """
    from esphome.components.nrf52.const import VARIANT_I2C
    from esphome.components.nrf52.framework import get_nrf52_variant

    if (bus := VARIANT_I2C.get(get_nrf52_variant())) is None:
        return
    port_pins = {key: divmod(config[key], 32) for key in (CONF_SDA, CONF_SCL)}
    for key, (port, pin) in port_pins.items():
        if port not in bus.ports:
            ports = " or ".join(f"P{p}" for p in bus.ports)
            raise cv.Invalid(
                f"P{port}.{pin:02d} is not in the power domain of the I2C bus; "
                f"use a pin on {ports}",
                [key],
            )
    (sda_port, sda_pin), (scl_port, scl_pin) = port_pins.values()
    if sda_port != scl_port:
        raise cv.Invalid(
            f"SDA P{sda_port}.{sda_pin:02d} and SCL P{scl_port}.{scl_pin:02d} must be on the same GPIO port",
            [CONF_SCL],
        )


def validate_config(config: ConfigType) -> ConfigType:
    if CORE.is_libretiny:
        # no default pins on LibreTiny
        for key in (CONF_SDA, CONF_SCL):
            if key not in config:
                raise cv.Invalid(f"'{key}' is required on this platform", [key])
        if _is_rtl8720c():
            frequency = int(config[CONF_FREQUENCY])
            if frequency < 1000:
                raise cv.Invalid(
                    "The frequency must be at least 1000Hz on RTL8720C",
                    [CONF_FREQUENCY],
                )
            scl = config[CONF_SCL]
            sda = config[CONF_SDA]
            if (scl, sda) not in RTL8720C_I2C_PIN_PAIRS:
                raise cv.Invalid(
                    f"Invalid I2C pins on RTL8720C: SCL=PA{scl}, SDA=PA{sda}. "
                    "Supported pairs are SCL PA2/SDA PA3, SCL PA11/SDA PA12, "
                    "SCL PA15/SDA PA16, and SCL PA19/SDA PA20.",
                    [CONF_SCL, CONF_SDA],
                )
        else:
            if int(config[CONF_FREQUENCY]) < 1:
                raise cv.Invalid("The frequency must be at least 1Hz", [CONF_FREQUENCY])
            for key in (CONF_SDA, CONF_SCL):
                if config[key].get(CONF_INVERTED):
                    # the software bus pulls a line low by writing a low level to the pin
                    raise cv.Invalid(
                        f"'{CONF_INVERTED}' is not supported on the I2C pins",
                        [key, CONF_INVERTED],
                    )
    if CORE.is_nrf52:
        _validate_pins_in_bus_domain(config)
    if CORE.is_rp2:
        sda_controller = _rp2040_i2c_controller(config[CONF_SDA])
        scl_controller = _rp2040_i2c_controller(config[CONF_SCL])
        if sda_controller != scl_controller:
            raise cv.Invalid(
                f"SDA pin GPIO{config[CONF_SDA]} is on I2C{sda_controller} but "
                f"SCL pin GPIO{config[CONF_SCL]} is on I2C{scl_controller}. "
                f"Both pins must be on the same I2C controller."
            )
    return config


def _host_is_linux() -> bool:
    """The host I2C bus needs Linux i2c-dev."""
    return sys.platform.lower().startswith("linux")


def validate_host_config(config: ConfigType) -> ConfigType:
    if CORE.is_host:
        # Host I2C is currently only supported on Linux
        if not _host_is_linux():
            raise cv.Invalid(
                "I2C is only supported on Linux for the host platform. "
                f"Current platform: {sys.platform}"
            )
        if CONF_SDA in config or CONF_SCL in config:
            raise cv.Invalid(
                "'sda' and 'scl' are not supported on host platform; use 'device' instead."
            )
        if CONF_SDA_PULLUP_ENABLED in config or CONF_SCL_PULLUP_ENABLED in config:
            raise cv.Invalid("Pull-up configuration is not supported on host platform.")
        if CONF_DEVICE not in config:
            raise cv.Invalid(
                "'device' is required for host platform (e.g., /dev/i2c-0)."
            )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): _bus_declare_type,
            cv.SplitDefault(
                CONF_SDA,
                esp32="SDA",
                esp8266="SDA",
                rp2="SDA",
                nrf52="SDA",
            ): _i2c_pin_number,
            cv.SplitDefault(CONF_SDA_PULLUP_ENABLED, esp32=True): cv.All(
                cv.only_on_esp32, cv.boolean
            ),
            cv.SplitDefault(
                CONF_SCL,
                esp32="SCL",
                esp8266="SCL",
                rp2="SCL",
                nrf52="SCL",
            ): _i2c_pin_number,
            cv.SplitDefault(CONF_SCL_PULLUP_ENABLED, esp32=True): cv.All(
                cv.only_on_esp32, cv.boolean
            ),
            cv.SplitDefault(
                CONF_FREQUENCY,
                esp32="50kHz",
                esp8266="50kHz",
                rp2="50kHz",
                nrf52="100kHz",
                host="50kHz",
                bk72xx="100kHz",
                rtl87xx="100kHz",
            ): cv.All(
                cv.frequency,
                cv.float_range(min=0, min_included=False),
            ),
            cv.Optional(CONF_TIMEOUT): cv.All(
                cv.only_with_framework(["arduino", "esp-idf"]),
                cv.positive_time_period,
            ),
            cv.Optional(CONF_SCAN, default=True): cv.boolean,
            cv.Optional(CONF_LOW_POWER_MODE): cv.All(
                cv.only_on_esp32,
                esp32.only_on_variant(
                    supported=LP_I2C_VARIANT, msg_prefix="Low power i2c"
                ),
                cv.boolean,
            ),
            cv.Optional(CONF_DEVICE): cv.All(
                cv.only_on(PLATFORM_HOST), validate_device
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(
        [
            PLATFORM_BK72XX,
            PLATFORM_ESP32,
            PLATFORM_ESP8266,
            PLATFORM_RP2,
            PLATFORM_RTL87XX,
            PLATFORM_NRF52,
            PLATFORM_HOST,
        ]
    ),
    validate_config,
    validate_host_config,
)


def _final_validate(config: ConfigType) -> None:
    full_config = fv.full_config.get()[DOMAIN]
    if CORE.using_zephyr and len(full_config) > 1:
        raise cv.Invalid("Second i2c is not implemented on Zephyr yet")
    if _is_rtl8720c() and len(full_config) > 1:
        raise cv.Invalid("The maximum number of I2C interfaces for RTL8720C is 1")
    if CORE.is_rp2:
        if len(full_config) > 2:
            raise cv.Invalid(
                "The maximum number of I2C interfaces for RP2040/RP2350 is 2"
            )
        if len(full_config) > 1:
            controllers = [
                _rp2040_i2c_controller(conf[CONF_SDA]) for conf in full_config
            ]
            if len(set(controllers)) != len(controllers):
                raise cv.Invalid(
                    "Multiple I2C buses are configured to use the same I2C controller. "
                    "Each bus must use pins on a different controller. "
                    "The I2C controller is determined by (gpio / 2) % 2: "
                    "even pin pairs (0-1, 4-5, 8-9, ...) use I2C0, "
                    "odd pin pairs (2-3, 6-7, 10-11, ...) use I2C1."
                )
    if CORE.is_esp32 and get_esp32_variant() in ESP32_I2C_CAPABILITIES:
        variant = get_esp32_variant()
        max_num = ESP32_I2C_CAPABILITIES[variant]["NUM"]
        if len(full_config) > max_num:
            raise cv.Invalid(
                f"The maximum number of i2c interfaces for {variant} is {max_num}"
            )
        if variant in LP_I2C_VARIANT:
            max_lp_num = ESP32_I2C_CAPABILITIES[variant]["LP"]
            max_hp_num = ESP32_I2C_CAPABILITIES[variant]["HP"]
            lp_num = sum(bool(conf.get(CONF_LOW_POWER_MODE)) for conf in full_config)
            hp_num = len(full_config) - lp_num
            if config.get(CONF_LOW_POWER_MODE):
                VALIDATE_LP_I2C[variant](config)
            if lp_num > max_lp_num:
                raise cv.Invalid(
                    f"The maximum number of low power i2c interfaces for {variant} is {max_lp_num}"
                )
            if hp_num > max_hp_num:
                raise cv.Invalid(
                    f"The maximum number of high power i2c interfaces for {variant} is {max_hp_num}"
                )


FINAL_VALIDATE_SCHEMA = _final_validate


@coroutine_with_priority(CoroPriority.BUS)
async def to_code(config: ConfigType) -> None:
    cg.add_global(i2c_ns.using)
    cg.add_define("USE_I2C")
    if CORE.is_esp32:
        from esphome.components.esp32 import include_builtin_idf_component

        # Re-enable the I2C driver (excluded by default to save compile time)
        include_builtin_idf_component("esp_driver_i2c")
        if get_esp32_variant() == VARIANT_ESP32:
            # ACK_ERR interrupt storm after a NACK; see i2c_bus_esp_idf.cpp
            cg.add_define("USE_I2C_ISR_GUARD")
            cg.add_build_flag("-Wl,--wrap=esp_intr_alloc_intrstatus")
    if CORE.is_host:
        var = await cg.new_component(config)
        cg.add(var.set_device(config[CONF_DEVICE]))
        cg.add(var.set_frequency(int(config[CONF_FREQUENCY])))
        cg.add(var.set_scan(config[CONF_SCAN]))
    elif CORE.using_zephyr:
        from esphome.components.nrf52.const import VARIANT_I2C
        from esphome.components.nrf52.framework import get_nrf52_variant

        zephyr_add_prj_conf("I2C", True)
        if (variant_bus := VARIANT_I2C.get(get_nrf52_variant())) is not None:
            i2c = variant_bus.label
        else:
            i2c = "i2c1" if zephyr_data()[KEY_BOARD] == "xiao_ble" else "i2c0"
        zephyr_add_overlay(
            f"""
                &pinctrl {{
                    {i2c}_default: {i2c}_default {{
                        group1 {{
                            psels = <NRF_PSEL(TWIM_SDA, {config[CONF_SDA] // 32}, {config[CONF_SDA] % 32})>,
                                <NRF_PSEL(TWIM_SCL, {config[CONF_SCL] // 32}, {config[CONF_SCL] % 32})>;
                            bias-pull-up;
                        }};
                    }};
                    {i2c}_sleep: {i2c}_sleep {{
                        group1 {{
                            psels = <NRF_PSEL(TWIM_SDA, {config[CONF_SDA] // 32}, {config[CONF_SDA] % 32})>,
                                <NRF_PSEL(TWIM_SCL, {config[CONF_SCL] // 32}, {config[CONF_SCL] % 32})>;
                            low-power-enable;
                        }};
                    }};
                }};
            """
        )
        if variant_bus is not None:
            # VariantI2C: the board leaves this bus disabled and without pins
            zephyr_add_overlay(
                f"""
                    &{i2c} {{
                        status = "okay";
                        pinctrl-0 = <&{i2c}_default>;
                        pinctrl-1 = <&{i2c}_sleep>;
                        pinctrl-names = "default", "sleep";
                    }};
                """
            )
        var = await cg.new_component(
            config, MockObj(f"DEVICE_DT_GET(DT_NODELABEL({i2c}))")
        )

        cg.add(var.set_sda_pin(config[CONF_SDA]))
        cg.add_optional(var.set_sda_pullup_enabled, config.get(CONF_SDA_PULLUP_ENABLED))
        cg.add(var.set_scl_pin(config[CONF_SCL]))
        cg.add_optional(var.set_scl_pullup_enabled, config.get(CONF_SCL_PULLUP_ENABLED))

        cg.add(var.set_frequency(int(config[CONF_FREQUENCY])))
        cg.add(var.set_scan(config[CONF_SCAN]))
        if (timeout := config.get(CONF_TIMEOUT)) is not None:
            cg.add(var.set_timeout(int(timeout.total_microseconds)))
        cg.add_optional(var.set_lp_mode, config.get(CONF_LOW_POWER_MODE))
    elif CORE.is_libretiny:
        var = await cg.new_component(config)

        if _is_rtl8720c():
            cg.add(var.set_sda_pin(config[CONF_SDA]))
            cg.add(var.set_scl_pin(config[CONF_SCL]))
        else:
            cg.add(var.set_sda_pin(await cg.gpio_pin_expression(config[CONF_SDA])))
            cg.add(var.set_scl_pin(await cg.gpio_pin_expression(config[CONF_SCL])))
        cg.add(var.set_frequency(int(config[CONF_FREQUENCY])))
        cg.add(var.set_scan(config[CONF_SCAN]))
        if (timeout := config.get(CONF_TIMEOUT)) is not None:
            cg.add(var.set_timeout(int(timeout.total_microseconds)))
    else:
        var = await cg.new_component(config)

        cg.add(var.set_sda_pin(config[CONF_SDA]))
        cg.add_optional(var.set_sda_pullup_enabled, config.get(CONF_SDA_PULLUP_ENABLED))
        cg.add(var.set_scl_pin(config[CONF_SCL]))
        cg.add_optional(var.set_scl_pullup_enabled, config.get(CONF_SCL_PULLUP_ENABLED))

        cg.add(var.set_frequency(int(config[CONF_FREQUENCY])))
        cg.add(var.set_scan(config[CONF_SCAN]))
        if (timeout := config.get(CONF_TIMEOUT)) is not None:
            cg.add(var.set_timeout(int(timeout.total_microseconds)))
        if CORE.using_arduino and not CORE.is_esp32:
            cg.add_library("Wire", None)
        cg.add_optional(var.set_lp_mode, config.get(CONF_LOW_POWER_MODE))


def i2c_device_schema(default_address: int | None) -> cv.Schema:
    """Create a schema for a i2c device.

    :param default_address: The default address of the i2c device, can be None to represent
      a required option.
    :return: The i2c device schema, `extend` this in your config schema.
    """
    schema = {
        cv.GenerateID(CONF_I2C_ID): cv.use_id(I2CBus),
    }
    if default_address is None:
        schema[cv.Required(CONF_ADDRESS)] = cv.i2c_address
    else:
        schema[cv.Optional(CONF_ADDRESS, default=default_address)] = cv.i2c_address
    return cv.Schema(schema)


async def register_i2c_device(var: MockObj, config: ConfigType) -> None:
    """Register an i2c device with the given config.

    Sets the i2c bus to use and the i2c address.

    This is a coroutine, you need to await it with an 'await' expression!
    """
    await cg.add_variable(var.set_i2c_bus, config[CONF_I2C_ID])
    cg.add(var.set_i2c_address(config[CONF_ADDRESS]))


def new_i2c_component(
    config: ConfigType, *args: Any
) -> Coroutine[Any, Any, cg.MockObj]:
    """Create a component on an i2c bus: construct, register, attach to the bus.

    Extra args go to the constructor.
    """
    return cg.new_bus_component(register_i2c_device, config, *args)


@dataclass
class I2CData:
    # (port, the hub it belongs to, the bus the hub is on), in the order they were declared.
    ports: list[tuple[ID, ID, ID]] = field(default_factory=list)


_get_data = core_data_accessor(DOMAIN, I2CData)


def inherit_settings(port_id: ID, hub_id: ID, bus_id: ID) -> None:
    """Check the devices on port_id, a bus of the multiplexer hub_id on bus_id, against the settings it runs with.

    A port uses its own setting, else the multiplexer's, else that of bus_id. When bus_id is itself a
    port, a setting there or on its multiplexer wins. Call it from CONFIG_SCHEMA: the devices' final
    validation can run before that of the caller.
    """
    _get_data().ports.append((port_id, hub_id, bus_id))


def _setting_owner(bus_id: ID, key: str) -> ID:
    """Return the ID whose configuration holds the value of key that applies on bus_id."""

    def is_set(owner_id: ID) -> bool:
        return key in fv.get_declaring_config(owner_id)

    # By name: a generated id is named only after the schemas ran.
    ports = {str(port): (hub, bus) for port, hub, bus in _get_data().ports}
    owner = None
    # pop() ends the walk on a loop.
    while (parents := ports.pop(str(bus_id), None)) is not None:
        hub_id, upstream_id = parents
        # The multiplexer nearest to the hardware bus sets the speed of the transfer
        owner = next(filter(is_set, (bus_id, hub_id)), owner)
        bus_id = upstream_id
    return bus_id if owner is None else owner


def _bus_settings_schema(
    limits: dict[str, Callable[[Any], Any]],
) -> Callable[[ID], ID]:
    """Check each limit where the setting that applies to the bus is written."""
    checks = {
        key: fv.id_declaration_match_schema({cv.Required(key): limit})
        for key, limit in limits.items()
    }

    def validator(bus_id: ID) -> ID:
        for key, check in checks.items():
            check(_setting_owner(bus_id, key))
        return bus_id

    return validator


def final_validate_device_schema(
    name: str,
    *,
    min_frequency: Any = None,
    max_frequency: Any = None,
    min_timeout: Any = None,
    max_timeout: Any = None,
) -> cv.Schema:
    limits: dict[str, Callable[[Any], Any]] = {}
    if (min_frequency is not None) and (max_frequency is not None):
        limits[CONF_FREQUENCY] = cv.Range(
            min=cv.frequency(min_frequency),
            min_included=True,
            max=cv.frequency(max_frequency),
            max_included=True,
            msg=f"Component {name} requires a frequency between {min_frequency} and {max_frequency} for the I2C bus",
        )
    elif min_frequency is not None:
        limits[CONF_FREQUENCY] = cv.Range(
            min=cv.frequency(min_frequency),
            min_included=True,
            msg=f"Component {name} requires a minimum frequency of {min_frequency} for the I2C bus",
        )
    elif max_frequency is not None:
        limits[CONF_FREQUENCY] = cv.Range(
            max=cv.frequency(max_frequency),
            max_included=True,
            msg=f"Component {name} cannot be used with a frequency of over {max_frequency} for the I2C bus",
        )

    if (min_timeout is not None) and (max_timeout is not None):
        limits[CONF_TIMEOUT] = cv.Range(
            min=cv.time_period(min_timeout),
            min_included=True,
            max=cv.time_period(max_timeout),
            max_included=True,
            msg=f"Component {name} requires a timeout between {min_timeout} and {max_timeout} for the I2C bus",
        )
    elif min_timeout is not None:
        limits[CONF_TIMEOUT] = cv.Range(
            min=cv.time_period(min_timeout),
            min_included=True,
            msg=f"Component {name} requires a minimum timeout of {min_timeout} for the I2C bus",
        )
    elif max_timeout is not None:
        limits[CONF_TIMEOUT] = cv.Range(
            max=cv.time_period(max_timeout),
            max_included=True,
            msg=f"Component {name} cannot be used with a timeout of over {max_timeout} for the I2C bus",
        )

    return cv.Schema(
        {cv.Required(CONF_I2C_ID): _bus_settings_schema(limits)},
        extra=cv.ALLOW_EXTRA,
    )


_platform_filter = filter_source_files_from_platform(
    {
        "i2c_bus_arduino.cpp": {
            PlatformFramework.ESP8266_ARDUINO,
            PlatformFramework.RP2_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "i2c_bus_esp_idf.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
        },
        "i2c_bus_software.cpp": {
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
        },
        "i2c_bus_rtl87xx.cpp": {PlatformFramework.RTL87XX_ARDUINO},
        "i2c_bus_zephyr.cpp": {PlatformFramework.NRF52_ZEPHYR},
        "i2c_bus_host.cpp": {PlatformFramework.HOST_NATIVE},
    }
)


def FILTER_SOURCE_FILES() -> list[str]:
    excluded = _platform_filter()
    # RTL8720C uses the hardware I2C controller; RTL8710B has no I2C hardware.
    if excluded and CORE.is_libretiny:
        if _is_rtl8720c():
            if "i2c_bus_software.cpp" not in excluded:
                excluded.append("i2c_bus_software.cpp")
        elif "i2c_bus_rtl87xx.cpp" not in excluded:
            excluded.append("i2c_bus_rtl87xx.cpp")
    # An empty list means the target isn't known yet. Otherwise the host bus is
    # only kept for the host platform, and it needs Linux i2c-dev
    # (validate_host_config rejects host I2C elsewhere). Leaving it out lets host
    # builds without a bus, like the C++ unit tests with their fake bus, build on
    # macOS too.
    if excluded and "i2c_bus_host.cpp" not in excluded and not _host_is_linux():
        excluded.append("i2c_bus_host.cpp")
    return excluded
