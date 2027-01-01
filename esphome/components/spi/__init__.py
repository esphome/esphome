from collections.abc import Callable, Coroutine
from dataclasses import dataclass
import re
from typing import Any

from esphome import pins
import esphome.codegen as cg
from esphome.components.esp32 import (
    KEY_ESP32,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32H2,
    VARIANT_ESP32H21,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
    only_on_variant,
    require_idf_version,
)
from esphome.components.psram import DOMAIN as PSRAM_DOMAIN
from esphome.components.zephyr import zephyr_add_overlay, zephyr_add_prj_conf
from esphome.config_helpers import filter_source_files_from_platform
import esphome.config_validation as cv
from esphome.const import (
    CONF_CLK_PIN,
    CONF_CS_PIN,
    CONF_DATA_PINS,
    CONF_DATA_RATE,
    CONF_ID,
    CONF_INVERTED,
    CONF_MISO_PIN,
    CONF_MOSI_PIN,
    CONF_NUMBER,
    CONF_SPI_ID,
    KEY_CORE,
    KEY_TARGET_PLATFORM,
    KEY_VARIANT,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_NRF52,
    PLATFORM_RP2,
    PlatformFramework,
)
from esphome.core import CORE, CoroPriority, coroutine_with_priority
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core", "@clydebarrow"]
DOMAIN = "spi"
spi_ns = cg.esphome_ns.namespace("spi")
SPIComponent = spi_ns.class_("SPIComponent", cg.Component)
QuadSPIComponent = spi_ns.class_("QuadSPIComponent", cg.Component)
OctalSPIComponent = spi_ns.class_("OctalSPIComponent", cg.Component)
SPIDevice = spi_ns.class_("SPIDevice")
SPIDataRate = spi_ns.enum("SPIDataRate")
SPIMode = spi_ns.enum("SPIMode")

PLATFORM_SPI_CLOCKS = {
    PLATFORM_ESP8266: 40e6,
    PLATFORM_ESP32: 80e6,
    # The highest rate of SPIM3 (spi3); final validation checks the rate against the device's bus
    PLATFORM_NRF52: 32e6,
    PLATFORM_RP2: 62.5e6,
}

# The SPIM peripherals only implement these discrete clock steps - unlike the other platforms
# they do not derive an arbitrary rate from a divisor of a max clock.
PLATFORM_NRF52_SPI_RATES = (125e3, 250e3, 500e3, 1e6, 2e6, 4e6, 8e6)
# The highest rate a software bus on the nRF52 accepts
NRF52_SOFTWARE_MAX_RATE = 8e6


@dataclass(frozen=True)
class Nrf52Spim:
    """One nRF52 hardware interface."""

    node: str  # Zephyr devicetree node label
    rates: tuple[float, ...]
    high_drive: bool = False
    rx_delay: bool = False


# By interface index. SPIM3, on the nRF52840 only, adds two faster steps, which need the pins at high drive
NRF52_SPIMS = (
    Nrf52Spim("spi2", PLATFORM_NRF52_SPI_RATES),
    Nrf52Spim(
        "spi3", (*PLATFORM_NRF52_SPI_RATES, 16e6, 32e6), high_drive=True, rx_delay=True
    ),
)

MAX_DATA_RATE_ERROR = 0.05  # Max allowable actual data rate difference from requested


def _render_hz(value: float) -> str:
    """Render a frequency in Hz as a human-readable string using Hz, KHz or MHz.

    Examples:
      500 -> "500 Hz"
      1500 -> "1.5 kHz"
      2000000 -> "2 MHz"
    """
    if value >= 1e6:
        unit = "MHz"
        num = value / 1e6
    elif value >= 1e3:
        unit = "kHz"
        num = value / 1e3
    else:
        unit = "Hz"
        num = value

    # Format with up to 2 decimal places, then strip unnecessary trailing zeros and dot
    formatted = f"{int(num)}" if unit == "Hz" else f"{num:.2f}".rstrip("0").rstrip(".")
    return formatted + unit


def _frequency_validator(value: Any) -> float:
    platform = get_target_platform()
    frequency = PLATFORM_SPI_CLOCKS[platform]
    value = cv.frequency(value)
    if value > frequency:
        raise cv.Invalid(
            f"The configured SPI data rate ({_render_hz(value)}) exceeds the maximum for this platform ({_render_hz(frequency)})"
        )
    if value < 1000:
        raise cv.Invalid("The configured SPI data rate must be at least 1000Hz")
    if platform == PLATFORM_NRF52:
        # The step check needs the device's bus, which is only known in final validation
        return value
    divisor = round(frequency / value)
    actual = frequency / divisor
    error = abs(actual - value) / value
    if error > MAX_DATA_RATE_ERROR:
        raise cv.Invalid(
            f"The configured SPI data rate ({_render_hz(value)}) is not available for this chip - closest is {_render_hz(actual)}"
        )
    return value


SPI_DATA_RATE_SCHEMA = _frequency_validator


SPI_MODE_OPTIONS = {
    "MODE0": SPIMode.MODE0,
    "MODE1": SPIMode.MODE1,
    "MODE2": SPIMode.MODE2,
    "MODE3": SPIMode.MODE3,
    0: SPIMode.MODE0,
    1: SPIMode.MODE1,
    2: SPIMode.MODE2,
    3: SPIMode.MODE3,
    "0": SPIMode.MODE0,
    "1": SPIMode.MODE1,
    "2": SPIMode.MODE2,
    "3": SPIMode.MODE3,
}

CONF_SPI_MODE = "spi_mode"
CONF_FORCE_SW = "force_sw"
CONF_INTERFACE = "interface"
CONF_INTERFACE_INDEX = "interface_index"
CONF_RELEASE_DEVICE = "release_device"
CONF_PSRAM_DMA = "psram_dma"
CONF_RX_DELAY = "rx_delay"
TYPE_SINGLE = "single"
TYPE_QUAD = "quad"
TYPE_OCTAL = "octal"

TYPE_CLASS = {
    TYPE_SINGLE: SPIComponent,
    TYPE_QUAD: QuadSPIComponent,
    TYPE_OCTAL: OctalSPIComponent,
}


def _validate_psram_dma(value: Any) -> bool:
    value = cv.boolean(value)
    if not value:
        return value
    return cv.All(
        require_idf_version(cv.Version(5, 5, 3), "psram_dma"),
        only_on_variant(
            supported=[
                VARIANT_ESP32C5,
                VARIANT_ESP32C61,
                VARIANT_ESP32P4,
                VARIANT_ESP32S31,
                VARIANT_ESP32S3,
            ],
            msg_prefix="PSRAM DMA",
        ),
        cv.requires_component(PSRAM_DOMAIN),
    )(value)


# RP2040 SPI pin assignments are complicated;
# refer to GPIO function select table in https://datasheets.raspberrypi.com/rp2040/rp2040-datasheet.pdf

RP_SPI_PINSETS = [
    {
        CONF_MISO_PIN: [0, 4, 16, 20, -1],
        CONF_CLK_PIN: [2, 6, 18, 22],
        CONF_MOSI_PIN: [3, 7, 19, 23, -1],
    },
    {
        CONF_MISO_PIN: [8, 12, 24, 28, -1],
        CONF_CLK_PIN: [10, 14, 26],
        CONF_MOSI_PIN: [11, 15, 27, -1],
    },
]


def get_target_platform() -> str:
    return CORE.data[KEY_CORE][KEY_TARGET_PLATFORM]


def get_target_variant() -> str:
    return CORE.data[KEY_ESP32].get(KEY_VARIANT, "")


# Get a list of available hardware interfaces based on target and variant.
# The returned value is a list of lists of names
def get_hw_interface_list() -> list[list[str]]:
    target_platform = get_target_platform()
    if target_platform == PLATFORM_ESP8266:
        return [["spi", "hspi"]]
    if target_platform == PLATFORM_ESP32:
        if get_target_variant() in [
            VARIANT_ESP32C2,
            VARIANT_ESP32C3,
            VARIANT_ESP32C5,
            VARIANT_ESP32C6,
            VARIANT_ESP32C61,
            VARIANT_ESP32H2,
            VARIANT_ESP32H21,
        ]:
            return [["spi", "spi2"]]
        return [["spi", "spi2"], ["spi3"]]
    if target_platform == PLATFORM_RP2:
        return [["spi"], ["spi1"]]
    if target_platform == PLATFORM_NRF52:
        from esphome.components.nrf52.const import VARIANT_NRF52840
        from esphome.components.nrf52.framework import get_nrf52_variant

        if get_nrf52_variant() == VARIANT_NRF52840:
            return [["spi", "spi2"], ["spi3"]]
        return [["spi", "spi2"]]
    return []


def one_of_interface_validator(additional_values: list[str] | None = None) -> Any:
    """Helper to create a one_of validator for SPI interfaces.

    This delays evaluation of get_hw_interface_list() until validation time,
    avoiding access to CORE.data during module import.

    Args:
        additional_values: List of additional valid values to include
    """
    if additional_values is None:
        additional_values = []

    def validator(value: Any) -> str:
        return cv.one_of(
            *sum(get_hw_interface_list(), additional_values),
            lower=True,
        )(value)

    return cv.All(cv.string, validator)


# Given an SPI name, return the index of it in the available list
def get_spi_index(name: str) -> int:
    for i, ilist in enumerate(get_hw_interface_list()):
        if name in ilist:
            return i
    # Should never get to here.
    raise cv.Invalid(f"{name} is not an available SPI")


# Check that pins are suitable for HW spi
# \param spi the config data for the spi instance
# \param index the selected hw interface number, -1 if not yet known
# TODO verify that the pins are internal
def validate_hw_pins(spi: ConfigType, index: int = -1) -> bool:
    clk_pin = spi[CONF_CLK_PIN]
    if clk_pin[CONF_INVERTED]:
        return False
    clk_pin_no = clk_pin[CONF_NUMBER]
    sdo_pin_no = -1
    sdi_pin_no = -1
    if CONF_MOSI_PIN in spi:
        sdo_pin = spi[CONF_MOSI_PIN]
        if sdo_pin[CONF_INVERTED]:
            return False
        sdo_pin_no = sdo_pin[CONF_NUMBER]
    if CONF_MISO_PIN in spi:
        sdi_pin = spi[CONF_MISO_PIN]
        if sdi_pin[CONF_INVERTED]:
            return False
        sdi_pin_no = sdi_pin[CONF_NUMBER]

    target_platform = get_target_platform()
    if target_platform == PLATFORM_ESP8266:
        if clk_pin_no == 6:
            return sdo_pin_no in (-1, 8) and sdi_pin_no in (-1, 7)
        if clk_pin_no == 14:
            return sdo_pin_no in (-1, 13) and sdi_pin_no in (-1, 12)
        return False

    if target_platform == PLATFORM_ESP32:
        return clk_pin_no >= 0

    if target_platform == PLATFORM_NRF52:
        # Expander pin numbers would be mapped into NRF_PSEL and route the bus to the wrong pads
        return all(
            pins.PIN_SCHEMA_REGISTRY.get_key(spi[key]) == PLATFORM_NRF52
            for key in (CONF_CLK_PIN, CONF_MOSI_PIN, CONF_MISO_PIN)
            if key in spi
        )

    if target_platform == PLATFORM_RP2:
        if index == -1:
            matches = list(
                filter(lambda s: clk_pin_no in s[CONF_CLK_PIN], RP_SPI_PINSETS)
            )
            if not matches:
                return False
            pin_set = matches[0]
        else:
            pin_set = RP_SPI_PINSETS[index]
        if pin_set is None:
            return False
        if sdo_pin_no not in pin_set[CONF_MOSI_PIN]:
            return False
        return sdi_pin_no in pin_set[CONF_MISO_PIN]
    return False


def get_hw_spi(config: ConfigType, available: list[int]) -> int | None:
    """Get an available hardware spi interface suitable for this config"""
    matching = list(filter(lambda idx: validate_hw_pins(config, idx), available))
    if len(matching) != 0:
        return matching[0]
    return None


def validate_spi_config(config: list[ConfigType]) -> list[ConfigType]:
    available = list(range(len(get_hw_interface_list())))
    for spi in config:
        interface = spi[CONF_INTERFACE]
        if interface == "software":
            pass
        elif interface == "any":
            if not validate_hw_pins(spi):
                spi[CONF_INTERFACE] = "software"
        elif interface == "hardware":
            index = get_hw_spi(spi, available)
            if index is None:
                raise cv.Invalid("No suitable hardware interface available")
            spi[CONF_INTERFACE_INDEX] = index
            available.remove(index)
        else:
            # Must be a specific name
            index = spi[CONF_INTERFACE_INDEX] = get_spi_index(interface)
            if index not in available:
                raise cv.Invalid(
                    f"interface '{interface}' not available here (may be already assigned)"
                )
            available.remove(index)

    # Second time around:
    # Any specific names and any 'hardware' requests will have already been filled,
    # so just need to assign remaining hardware to 'any' requests.
    for spi in config:
        if spi[CONF_INTERFACE] == "any":
            index = get_hw_spi(spi, available)
            if index is not None:
                spi[CONF_INTERFACE_INDEX] = index
                available.remove(index)
        if CONF_INTERFACE_INDEX in spi and not validate_hw_pins(
            spi, spi[CONF_INTERFACE_INDEX]
        ):
            raise cv.Invalid("Invalid pin selections for hardware SPI interface")
        if CONF_DATA_PINS in spi and CONF_INTERFACE_INDEX not in spi:
            raise cv.Invalid("Quad and octal modes requires a hardware interface")

    return config


# Given an SPI index, convert to a string that represents the C++ object for it.
def get_spi_interface(index: int) -> str:
    platform = get_target_platform()
    if platform == PLATFORM_ESP32:
        # ESP32 uses ESP-IDF SPI driver for both Arduino and IDF frameworks
        return ["SPI2_HOST", "SPI3_HOST"][index]
    # Arduino code follows
    if platform == PLATFORM_RP2:
        return ["&SPI", "&SPI1"][index]
    if platform == PLATFORM_NRF52:
        return f"DEVICE_DT_GET(DT_NODELABEL({NRF52_SPIMS[index].node}))"
    if index == 0:
        return "&SPI"
    return "new SPIClass(HSPI)"


SPI_SINGLE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SPIComponent),
            cv.Required(CONF_CLK_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_MISO_PIN): pins.gpio_input_pin_schema,
            cv.Optional(CONF_MOSI_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_FORCE_SW): cv.invalid(
                "force_sw is deprecated - use interface: software"
            ),
            cv.Optional(CONF_INTERFACE, default="any"): one_of_interface_validator(
                ["software", "hardware", "any"]
            ),
            cv.Optional(CONF_DATA_PINS): cv.invalid(
                "'data_pins' should be used with 'type: quad or octal' only"
            ),
        }
    ),
    cv.has_at_least_one_key(CONF_MISO_PIN, CONF_MOSI_PIN),
    cv.only_on([PLATFORM_ESP32, PLATFORM_ESP8266, PLATFORM_NRF52, PLATFORM_RP2]),
)


def spi_mode_schema(mode: str) -> cv.Schema:
    if mode == TYPE_SINGLE:
        return SPI_SINGLE_SCHEMA
    pin_count = 4 if mode == TYPE_QUAD else 8
    onlys = [cv.only_on([PLATFORM_ESP32])]
    if pin_count == 8:
        onlys.append(
            only_on_variant(
                supported=[VARIANT_ESP32P4, VARIANT_ESP32S2, VARIANT_ESP32S3]
            )
        )
    return cv.All(
        *onlys,
        cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(TYPE_CLASS[mode]),
                cv.Required(CONF_CLK_PIN): pins.gpio_output_pin_schema,
                cv.Required(CONF_DATA_PINS): cv.All(
                    cv.ensure_list(pins.internal_gpio_output_pin_number),
                    cv.Length(min=pin_count, max=pin_count),
                ),
                cv.Optional(
                    CONF_INTERFACE, default="hardware"
                ): one_of_interface_validator(["hardware"]),
                cv.Optional(CONF_MISO_PIN): cv.invalid(
                    f"'miso_pin' should not be used with {mode} SPI"
                ),
                cv.Optional(CONF_MOSI_PIN): cv.invalid(
                    f"'mosi_pin' should not be used with {mode} SPI"
                ),
            }
        ),
    )


CONFIG_SCHEMA = cv.All(
    cv.ensure_list(
        cv.typed_schema(
            {k: spi_mode_schema(k) for k in TYPE_CLASS},
            default_type=TYPE_SINGLE,
        )
    ),
    validate_spi_config,
)


def _add_nrf52_spi_overlay(spi: ConfigType, spim: Nrf52Spim) -> None:
    """Route the SPIM to the configured pins; a board file may leave it on the legacy non-DMA driver."""
    zephyr_add_prj_conf("SPI", True)
    signals = [("SCK", spi[CONF_CLK_PIN])]
    if (mosi := spi.get(CONF_MOSI_PIN)) is not None:
        signals.append(("MOSI", mosi))
    if (miso := spi.get(CONF_MISO_PIN)) is not None:
        signals.append(("MISO", miso))
    psels = ", ".join(
        f"<NRF_PSEL(SPIM_{signal}, {pin[CONF_NUMBER] // 32}, {pin[CONF_NUMBER] % 32})>"
        for signal, pin in signals
    )
    node = spim.node
    drive = (
        "\n                        nordic,drive-mode = <NRF_DRIVE_H0H1>;"
        if spim.high_drive
        else ""
    )
    zephyr_add_overlay(
        f"""
            &pinctrl {{
                {node}_default: {node}_default {{
                    group1 {{
                        psels = {psels};{drive}
                    }};
                }};
                {node}_sleep: {node}_sleep {{
                    group1 {{
                        psels = {psels};
                        low-power-enable;
                    }};
                }};
            }};
            &{node} {{
                compatible = "nordic,nrf-spim";
                status = "okay";
                pinctrl-0 = <&{node}_default>;
                pinctrl-1 = <&{node}_sleep>;
                pinctrl-names = "default", "sleep";
                overrun-character = <0>;
            }};
        """
    )


@coroutine_with_priority(CoroPriority.BUS)
async def to_code(configs: list[ConfigType]) -> None:
    cg.add_define("USE_SPI")
    cg.add_global(spi_ns.using)
    if CORE.using_arduino and not CORE.is_esp32:
        cg.add_library("SPI", None)
    for spi in configs:
        var = await cg.new_component(spi)
        await cg.add_pin(var.set_clk, spi[CONF_CLK_PIN])
        await cg.add_pin(var.set_miso, spi.get(CONF_MISO_PIN))
        await cg.add_pin(var.set_mosi, spi.get(CONF_MOSI_PIN))
        if data_pins := spi.get(CONF_DATA_PINS):
            cg.add(var.set_data_pins(data_pins))
        if (index := spi.get(CONF_INTERFACE_INDEX)) is None:
            cg.add_define("USE_SPI_SOFTWARE")
        else:
            interface = get_spi_interface(index)
            cg.add(var.set_interface(cg.RawExpression(interface)))
            if CORE.using_zephyr:
                spim = NRF52_SPIMS[index]
                _add_nrf52_spi_overlay(spi, spim)
                cg.add(var.set_interface_name(spim.node))
            else:
                cg.add(
                    var.set_interface_name(
                        re.sub(r"\W", "", interface.replace("new SPIClass", ""))
                    )
                )


def spi_device_schema(
    cs_pin_required: bool = True,
    default_data_rate: Any = cv.UNDEFINED,
    default_mode: Any = cv.UNDEFINED,
    mode: str = TYPE_SINGLE,
) -> cv.Schema:
    """Create a schema for an SPI device.
    :param cs_pin_required: If true, make the CS_PIN required in the config.
    :param default_data_rate: Optional data_rate to use as default
    :param default_mode Optional. The default SPI mode to use.
    :param mode Choose single, quad or octal mode.
    :return: The SPI device schema, `extend` this in your config schema.
    """
    cs_pin_option = cv.Required if cs_pin_required else cv.Optional
    return cv.Schema(
        {
            cv.GenerateID(CONF_SPI_ID): cv.use_id(TYPE_CLASS[mode]),
            cv.Optional(
                CONF_DATA_RATE, default=default_data_rate
            ): SPI_DATA_RATE_SCHEMA,
            cv.Optional(CONF_SPI_MODE, default=default_mode): cv.enum(
                SPI_MODE_OPTIONS, upper=True
            ),
            cv.Optional(CONF_RELEASE_DEVICE): cv.All(cv.boolean, cv.only_on_esp32),
            cv.Optional(CONF_PSRAM_DMA): _validate_psram_dma,
            # In periods of the 64 MHz clock; without it Zephyr's default of 2 applies
            cv.Optional(CONF_RX_DELAY): cv.All(
                cv.only_on([PLATFORM_NRF52]), cv.int_range(min=0, max=7)
            ),
            cs_pin_option(CONF_CS_PIN): pins.gpio_output_pin_schema,
        }
    )


async def register_spi_device(
    var: cg.MockObj,
    config: ConfigType,
    write_only: bool = False,
    *,
    three_wire: bool = False,
) -> None:
    """Attach a device to its bus.

    :param three_wire: The device answers on the MOSI line. Pass it to final_validate_device_schema() too.
    """
    await cg.add_variable(var.set_spi_parent, config[CONF_SPI_ID])
    if write_only:
        cg.add(var.set_write_only(True))
    if three_wire:
        cg.add_define("USE_SPI_THREE_WIRE")
        cg.add(var.set_three_wire(True))
    await cg.add_pin(var.set_cs_pin, config.get(CONF_CS_PIN))
    if data_rate := config.get(CONF_DATA_RATE):
        cg.add(var.set_data_rate(data_rate))
    if spi_mode := config.get(CONF_SPI_MODE):
        cg.add(var.set_mode(spi_mode))
    if release_device := config.get(CONF_RELEASE_DEVICE):
        cg.add(var.set_release_device(release_device))
    if psram_dma := config.get(CONF_PSRAM_DMA):
        cg.add_define("USE_SPI_PSRAM_DMA")
        cg.add(var.set_psram_dma(psram_dma))
    if (rx_delay := config.get(CONF_RX_DELAY)) is not None:
        cg.add_define("USE_SPI_RX_DELAY")
        cg.add(var.set_rx_delay(rx_delay))


def new_spi_component(
    config: ConfigType, *args: Any
) -> Coroutine[Any, Any, cg.MockObj]:
    """Create a component on an SPI bus: construct, register, attach to the bus.

    Extra args go to the constructor. Devices that need write_only or three_wire
    call register_spi_device themselves.
    """
    return cg.new_bus_component(register_spi_device, config, *args)


def _chip_pin_validator(name: str) -> Callable[[ConfigType], ConfigType]:
    def validate(pin: ConfigType) -> ConfigType:
        # Some expander pins can only be outputs, such as those of the SN74HC595
        if pins.PIN_SCHEMA_REGISTRY.get_key(pin) != CORE.target_platform:
            raise cv.Invalid(
                f"Component {name} requires a mosi_pin of the chip itself, not of an I/O expander"
            )
        return pin

    return validate


def final_validate_device_schema(
    name: str, *, require_mosi: bool, require_miso: bool, three_wire: bool = False
) -> cv.Schema:
    hub_schema = {}
    if three_wire:
        hub_schema[cv.Optional(CONF_INTERFACE_INDEX)] = cv.invalid(
            f"Component {name} requires this spi bus to use 'interface: software'"
        )
    if require_miso:
        hub_schema[
            cv.Required(
                CONF_MISO_PIN,
                msg=f"Component {name} requires this spi bus to declare a miso_pin",
            )
        ] = cv.valid
    if require_mosi or three_wire:
        hub_schema[
            cv.Required(
                CONF_MOSI_PIN,
                msg=f"Component {name} requires this spi bus to declare a mosi_pin",
            )
        ] = _chip_pin_validator(name) if three_wire else cv.valid

    return cv.Schema(
        {cv.Required(CONF_SPI_ID): fv.id_declaration_match_schema(hub_schema)},
        extra=cv.ALLOW_EXTRA,
    )


def _walk_config(value: Any, path: tuple[Any, ...] = ()):
    if isinstance(value, dict):
        yield value, path
        for key, child in value.items():
            yield from _walk_config(child, (*path, key))
    elif isinstance(value, list):
        for index, child in enumerate(value):
            yield from _walk_config(child, (*path, index))


def _validate_nrf52_hw_data_rate(value: float, rates: tuple[float, ...]) -> None:
    lowest = rates[0]
    if value < lowest:
        raise cv.Invalid(
            f"The configured SPI data rate ({_render_hz(value)}) is below {_render_hz(lowest)}, "
            "the lowest rate of the nRF52 hardware SPI interface"
        )
    # The SPIM driver runs at the highest step not above the request
    actual = max(rate for rate in rates if rate <= value)
    if abs(actual - value) / value > MAX_DATA_RATE_ERROR:
        raise cv.Invalid(
            f"The configured SPI data rate ({_render_hz(value)}) is not available for this chip - closest is {_render_hz(actual)}"
        )


def _final_validate(config: Any) -> None:
    buses = config if isinstance(config, list) else [config]
    software_bus_ids = {
        bus[CONF_ID] for bus in buses if CONF_INTERFACE_INDEX not in bus
    }
    is_nrf52 = get_target_platform() == PLATFORM_NRF52
    nrf52_spims = (
        {
            bus[CONF_ID]: NRF52_SPIMS[bus[CONF_INTERFACE_INDEX]]
            for bus in buses
            if CONF_INTERFACE_INDEX in bus
        }
        if is_nrf52
        else {}
    )
    if not software_bus_ids and not nrf52_spims:
        return
    for candidate, path in _walk_config(fv.full_config.get()):
        if (spi_id := candidate.get(CONF_SPI_ID)) is None:
            continue
        if candidate.get(CONF_PSRAM_DMA) and spi_id in software_bus_ids:
            with cv.prepend_path([cv.ROOT_CONFIG_PATH, *path, CONF_PSRAM_DMA]):
                raise cv.Invalid("psram_dma requires a hardware SPI interface")
        spim = nrf52_spims.get(spi_id)
        if not is_nrf52 or (spim is None and spi_id not in software_bus_ids):
            continue
        if (data_rate := candidate.get(CONF_DATA_RATE)) is not None:
            with cv.prepend_path([cv.ROOT_CONFIG_PATH, *path, CONF_DATA_RATE]):
                if spim is not None:
                    _validate_nrf52_hw_data_rate(data_rate, spim.rates)
                elif data_rate > NRF52_SOFTWARE_MAX_RATE:
                    raise cv.Invalid(
                        f"The configured SPI data rate ({_render_hz(data_rate)}) is above "
                        f"{_render_hz(NRF52_SOFTWARE_MAX_RATE)}, the highest rate of a software SPI bus"
                    )
        if CONF_RX_DELAY in candidate and (spim is None or not spim.rx_delay):
            used = spim.node if spim is not None else "a software interface"
            nodes = ", ".join(s.node for s in NRF52_SPIMS if s.rx_delay)
            with cv.prepend_path([cv.ROOT_CONFIG_PATH, *path, CONF_RX_DELAY]):
                raise cv.Invalid(
                    f"'{CONF_RX_DELAY}' is only available on {nodes}, but this device's bus uses {used}"
                )


FINAL_VALIDATE_SCHEMA = _final_validate


FILTER_SOURCE_FILES = filter_source_files_from_platform(
    {
        "spi_arduino.cpp": {
            PlatformFramework.ESP8266_ARDUINO,
            PlatformFramework.RP2_ARDUINO,
            PlatformFramework.BK72XX_ARDUINO,
            PlatformFramework.RTL87XX_ARDUINO,
            PlatformFramework.LN882X_ARDUINO,
        },
        "spi_esp_idf.cpp": {
            PlatformFramework.ESP32_ARDUINO,
            PlatformFramework.ESP32_IDF,
        },
        "spi_zephyr.cpp": {PlatformFramework.NRF52_ZEPHYR},
    }
)
