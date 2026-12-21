from esphome import pins
import esphome.codegen as cg
from esphome.components.const import CONF_HOLD_STATE, CONF_HOST
from esphome.components.esp32 import (
    add_idf_sdkconfig_option,
    get_esp32_variant,
    variant_filtered_enum,
)
from esphome.components.esp32.const import (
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
)
from esphome.components.spi import CONF_SPI_MODE
import esphome.config_validation as cv
from esphome.const import (
    CONF_CLK_PIN,
    CONF_CS_PIN,
    CONF_ID,
    CONF_INVERTED,
    CONF_MISO_PIN,
    CONF_MODE,
    CONF_MOSI_PIN,
    CONF_OPEN_DRAIN,
    CONF_OUTPUT,
    CONF_PULLDOWN,
    CONF_PULLUP,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@linkedupbits"]
DEPENDENCIES = ["esp32"]
DOMAIN = "spi_peripheral"
MULTI_CONF = True

CONF_TRANSACTION_SIZE = "transaction_size"
CONF_QUEUE_DEPTH = "queue_depth"
CONF_RX_QUEUE_SIZE = "rx_queue_size"
CONF_CLK_GLITCH_FILTER = "clk_glitch_filter"
# The smallest SOC_SPI_MAXIMUM_BUFFER_SIZE (hardware buffer, bytes) of any variant.
SLOT_SIZE_MAX = 64

# SPI1_HOST belongs to flash and PSRAM. SPI3_HOST exists where SOC_SPI_PERIPH_NUM > 2 in the chip's
# soc_caps.h, which includes the ESP32-H4 but not the other H variants.
_TWO_HOST_VARIANTS = (
    VARIANT_ESP32,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32H4,
    VARIANT_ESP32P4,
    VARIANT_ESP32S31,
)
_ONE_HOST_VARIANTS = (
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32H2,
    VARIANT_ESP32H21,
)
SPI_HOSTS_BY_VARIANT = {
    **{variant: ["SPI2_HOST", "SPI3_HOST"] for variant in _TWO_HOST_VARIANTS},
    **{variant: ["SPI2_HOST"] for variant in _ONE_HOST_VARIANTS},
}

_validate_host = cv.All(
    cv.only_on_esp32, variant_filtered_enum(SPI_HOSTS_BY_VARIANT, upper=True)
)

spi_peripheral_ns = cg.esphome_ns.namespace("spi_peripheral")
SPIPeripheralComponent = spi_peripheral_ns.class_(
    "SPIPeripheralComponent", cg.Component
)
Slot = spi_peripheral_ns.struct("Slot")

SPIMode = spi_peripheral_ns.enum("SPIMode", is_class=True)
SPI_MODE_OPTIONS = {
    "MODE0": SPIMode.SPI_MODE_0,
    "MODE1": SPIMode.SPI_MODE_1,
    "MODE2": SPIMode.SPI_MODE_2,
    "MODE3": SPIMode.SPI_MODE_3,
    # cv.enum() matches the value as a string, so `spi_mode: 0` needs string keys.
    "0": SPIMode.SPI_MODE_0,
    "1": SPIMode.SPI_MODE_1,
    "2": SPIMode.SPI_MODE_2,
    "3": SPIMode.SPI_MODE_3,
}


def _not_inverted(pin: ConfigType) -> ConfigType:
    # The driver routes the SPI signals itself and would ignore the pin's inversion.
    if pin.get(CONF_INVERTED):
        raise cv.Invalid("SPI peripheral pins cannot be inverted")
    return pin


def _no_hold(pin: ConfigType) -> None:
    # The pin's own setup() would latch the pad before the SPI driver sets it up.
    if pin.get(CONF_HOLD_STATE):
        raise cv.Invalid(
            f"The SPI driver sets this pin up itself and would ignore '{CONF_HOLD_STATE}'",
            path=[CONF_HOLD_STATE],
        )


def _input_pin(pin: ConfigType) -> ConfigType:
    # The controller drives these lines; an output here would fight it.
    _not_inverted(pin)
    _no_hold(pin)
    if pin[CONF_MODE][CONF_OUTPUT]:
        raise cv.Invalid(
            "The controller drives this pin, so it cannot be an output; leave out 'mode'",
            path=[CONF_MODE],
        )
    return pin


def _data_pin(pin: ConfigType) -> ConfigType:
    # The driver sets the pin up itself and ignores pulls and open drain; a mode without
    # output would hide an input-only pin.
    _not_inverted(pin)
    mode = pin[CONF_MODE]
    if not mode[CONF_OUTPUT]:
        raise cv.Invalid(
            "SPI peripheral data pins must be able to drive the line; leave out 'mode'",
            path=[CONF_MODE],
        )
    for flag in (CONF_PULLUP, CONF_PULLDOWN, CONF_OPEN_DRAIN):
        if mode.get(flag):
            raise cv.Invalid(
                f"The SPI driver sets this pin up itself and would ignore '{flag}'; leave out 'mode'",
                path=[CONF_MODE, flag],
            )
    _no_hold(pin)
    return pin


def _validate_transaction_size(config: ConfigType) -> ConfigType:
    # A transfer that fills the hardware buffer ends before CS rises on the original ESP32 and
    # leaves an empty transaction behind, which takes the next reply.
    if (
        get_esp32_variant() == VARIANT_ESP32
        and config[CONF_TRANSACTION_SIZE] >= SLOT_SIZE_MAX
    ):
        raise cv.Invalid(
            f"transaction_size must be at most {SLOT_SIZE_MAX - 1} on the original ESP32",
            path=[CONF_TRANSACTION_SIZE],
        )
    return config


def _validate_clk_glitch_filter(config: ConfigType) -> ConfigType:
    if config[CONF_CLK_GLITCH_FILTER] and get_esp32_variant() == VARIANT_ESP32:
        raise cv.Invalid(
            "The original ESP32 has no glitch filter",
            path=[CONF_CLK_GLITCH_FILTER],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SPIPeripheralComponent),
            # ESP-IDF also routes an output signal to MOSI, so an input-only pin fails there.
            cv.Required(CONF_MOSI_PIN): cv.All(
                pins.internal_gpio_output_pin_schema, _data_pin
            ),
            cv.Required(CONF_MISO_PIN): cv.All(
                pins.internal_gpio_output_pin_schema, _data_pin
            ),
            cv.Required(CONF_CLK_PIN): cv.All(
                pins.internal_gpio_input_pin_schema, _input_pin
            ),
            cv.Required(CONF_CS_PIN): cv.All(
                pins.internal_gpio_input_pin_schema, _input_pin
            ),
            cv.Optional(CONF_SPI_MODE, default="MODE0"): cv.enum(
                SPI_MODE_OPTIONS, upper=True
            ),
            # 1 for a controller that toggles CS per byte, more for one that holds it per frame.
            cv.Optional(CONF_TRANSACTION_SIZE, default=1): cv.int_range(
                min=1, max=SLOT_SIZE_MAX
            ),
            # The interrupt requeues a slot once the next one is loaded, so at least 2.
            cv.Optional(CONF_QUEUE_DEPTH, default=4): cv.int_range(min=2, max=16),
            # Received transactions held until the main loop passes them to the device.
            cv.Optional(CONF_RX_QUEUE_SIZE, default=32): cv.int_range(min=2, max=1024),
            cv.Optional(CONF_HOST, default="SPI2_HOST"): _validate_host,
            # Drops clock pulses shorter than 25 to 50 ns (by variant), so it is off for fast controllers.
            cv.Optional(CONF_CLK_GLITCH_FILTER, default=False): cv.boolean,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    _validate_transaction_size,
    _validate_clk_glitch_filter,
    # Arduino's SPIClass has no peripheral mode.
    cv.only_with_framework("esp-idf"),
)


def _final_validate(config: ConfigType) -> None:
    # A second instance on the same host would only fail at boot.
    host = config[CONF_HOST]
    for other in fv.full_config.get()[DOMAIN]:
        if other[CONF_ID] == config[CONF_ID]:
            return
        if other[CONF_HOST] == host:
            raise cv.Invalid(
                f"SPI host '{host}' is already used by '{other[CONF_ID]}' - each "
                "spi_peripheral instance needs its own host",
                path=[CONF_HOST],
            )


FINAL_VALIDATE_SCHEMA = _final_validate


def _slot_size(variant: str, transaction_size: int) -> int:
    """Return the buffer bytes of one slot, larger than the transaction where possible.

    ESP-IDF reports a transfer that is one bit short of a full slot as complete, and reads
    transmit buffers 4 bytes at a time.
    """
    # The original ESP32 ends a transaction when the slot is full, not when CS goes
    # high: a full slot leaves an empty transaction behind and a longer transfer
    # spills into the next one. Slots the size of the hardware buffer avoid that.
    if variant == VARIANT_ESP32:
        return SLOT_SIZE_MAX
    return min((transaction_size // 4 + 1) * 4, SLOT_SIZE_MAX)


async def to_code(config: ConfigType) -> None:
    mosi = await cg.gpio_pin_expression(config[CONF_MOSI_PIN])
    miso = await cg.gpio_pin_expression(config[CONF_MISO_PIN])
    clk = await cg.gpio_pin_expression(config[CONF_CLK_PIN])
    cs = await cg.gpio_pin_expression(config[CONF_CS_PIN])
    transaction_size = config[CONF_TRANSACTION_SIZE]
    queue_depth = config[CONF_QUEUE_DEPTH]
    slot_size = _slot_size(get_esp32_variant(), transaction_size)
    slots = cg.static_storage(config[CONF_ID], Slot, queue_depth)
    # One record more than the queue holds: a full ring keeps one record free.
    rx_records = config[CONF_RX_QUEUE_SIZE] + 1
    # The bit count, then the bytes, rounded up to 4 like SPIPeripheralComponent::record_size().
    record_size = (4 + transaction_size + 3) & ~3
    # Receive and transmit slots, the staged and the restart bytes, then the receive records.
    pool = cg.static_buffer(
        config[CONF_ID],
        cg.uint8,
        2 * slot_size * queue_depth + 2 * transaction_size + rx_records * record_size,
    )
    var = cg.new_Pvariable(
        config[CONF_ID],
        mosi,
        miso,
        clk,
        cs,
        config[CONF_SPI_MODE],
        transaction_size,
        slot_size,
        queue_depth,
        rx_records,
        cg.RawExpression(config[CONF_HOST]),
        slots,
        pool,
    )
    await cg.register_component(var, config)
    if config[CONF_CLK_GLITCH_FILTER]:
        cg.add_define("USE_SPI_PERIPHERAL_CLK_GLITCH_FILTER")
        cg.add(var.set_clk_glitch_filter(True))
    # The default, but the bus asks for an interrupt that keeps running while flash is busy.
    add_idf_sdkconfig_option("CONFIG_SPI_SLAVE_ISR_IN_IRAM", True)  # NOLINT
