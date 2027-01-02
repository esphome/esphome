"""Hardware limits of the RP2350 indexed scanout."""

from esphome.components import rp2, spi
from esphome.components.const import BYTE_ORDER_BIG, CONF_BYTE_ORDER
from esphome.components.mipi import (
    CONF_DE_PIN,
    CONF_HSYNC_BACK_PORCH,
    CONF_HSYNC_FRONT_PORCH,
    CONF_HSYNC_PULSE_WIDTH,
    CONF_PCLK_FREQUENCY,
    CONF_PCLK_PIN,
    CONF_VSYNC_BACK_PORCH,
    CONF_VSYNC_FRONT_PORCH,
    CONF_VSYNC_PULSE_WIDTH,
)
from esphome.components.rp2.const import VARIANT_RP2350
import esphome.config_validation as cv
from esphome.const import (
    CONF_BLUE,
    CONF_CLK_PIN,
    CONF_DATA_PINS,
    CONF_DC_PIN,
    CONF_DISPLAY,
    CONF_ENABLE_PIN,
    CONF_GREEN,
    CONF_HSYNC_PIN,
    CONF_INVERTED,
    CONF_MOSI_PIN,
    CONF_NUMBER,
    CONF_RED,
    CONF_SPI_ID,
    CONF_VSYNC_PIN,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import DOMAIN
from .models import RgbDriverChip


def validate_model(model: RgbDriverChip, config: ConfigType) -> None:
    rp2.only_on_variant(supported=VARIANT_RP2350)(config)
    board = rp2.get_board()
    if (required_board := model.get_default("rp2_board")) and board != required_board:
        raise cv.Invalid(f"{model.name} requires the {required_board} board")
    if not rp2.board_id_has_psram(board):
        raise cv.Invalid(f"{board} lacks the PSRAM support required by mipi_rgb")
    for key in model.get_default("fixed_options", ()):
        if key in config:
            raise cv.Invalid(f"{model.name} fixes {key}")


def validate_scanout(model: RgbDriverChip, config: ConfigType) -> None:
    if len(fv.platform_entries(domain=CONF_DISPLAY, platform=DOMAIN)) > 1:
        raise cv.Invalid("RP2 supports one mipi_rgb display")
    width, height, *padding = model.get_dimensions(config)
    if (width, height) != (480, 480) or any(padding):
        raise cv.Invalid("RP2 requires native 480x480 without offsets or padding")
    if config[CONF_PCLK_FREQUENCY] > 11_000_000:
        raise cv.Invalid("RP2350 indexed scanout supports at most 11 MHz")
    if config[CONF_BYTE_ORDER] != BYTE_ORDER_BIG:
        raise cv.Invalid("RP2 RGB565 requires big-endian byte_order")
    # Each phase takes three clocks plus the 14-bit delay in rgb_sync.
    for key in (CONF_HSYNC_FRONT_PORCH, CONF_HSYNC_PULSE_WIDTH, CONF_HSYNC_BACK_PORCH):
        if not 3 <= config[key] <= 16386:
            raise cv.Invalid("Horizontal timing exceeds the PIO phase limits")
    # The joined TX FIFO can queue two blank lines (eight words). Timing
    # DMA must finish after the last visible row because it restarts row DMA.
    if config[CONF_VSYNC_FRONT_PORCH] < 3:
        raise cv.Invalid("RP2 requires a vsync_front_porch of at least 3 lines")
    vertical = (
        config[CONF_VSYNC_FRONT_PORCH],
        config[CONF_VSYNC_PULSE_WIDTH],
        config[CONF_VSYNC_BACK_PORCH],
    )
    lines = height + sum(vertical)
    # The 2048-word DMA ring uses four or five phases per line.
    if min(vertical) < 1 or lines > 512:
        raise cv.Invalid(
            "RP2 needs positive vertical timings and at most 512 total lines"
        )

    data = config[CONF_DATA_PINS]
    if isinstance(data, dict):
        data = data[CONF_RED][::-1] + data[CONF_GREEN][::-1] + data[CONF_BLUE][::-1]
    else:
        # Raw lists are in framebuffer bit order, high byte first.
        data = data[7::-1] + data[15:7:-1]
    base = data[0][CONF_NUMBER]
    if [p[CONF_NUMBER] for p in data] != list(range(base, base + 16)):
        raise cv.Invalid("RP2 needs consecutive RGB565 pins from red MSB to blue LSB")
    controls = (CONF_HSYNC_PIN, CONF_VSYNC_PIN, CONF_DE_PIN, CONF_PCLK_PIN)
    if any(key not in config for key in controls):
        raise cv.Invalid("RP2 requires HSYNC, VSYNC, DE and PCLK")
    if config[CONF_VSYNC_PIN][CONF_NUMBER] != config[CONF_HSYNC_PIN][CONF_NUMBER] + 1:
        raise cv.Invalid("VSYNC must immediately follow HSYNC")
    pins = data + [config[key] for key in controls]
    if any(p[CONF_INVERTED] or p[CONF_NUMBER] >= 32 for p in pins):
        raise cv.Invalid("PIO1 requires non-inverted GPIO0 to GPIO31")

    # The shared display schema drops optional enable pins claimed elsewhere.
    # On the Presto these drive the two unused colour inputs low.
    if model.get_default("rp2_board") and len(config.get(CONF_ENABLE_PIN, [])) != len(
        model.get_default(CONF_ENABLE_PIN)
    ):
        raise cv.Invalid("Required panel pins are used in multiple places")
    if CONF_SPI_ID not in config:
        return

    def validate_bus(bus: ConfigType) -> ConfigType:
        if CONF_DC_PIN not in config and spi.CONF_INTERFACE_INDEX in bus:
            raise cv.Invalid("9-bit panel initialisation requires software SPI")
        for key in (CONF_CLK_PIN, CONF_MOSI_PIN):
            pin = model.get_default(key, None)
            if pin is not None and (
                key not in bus
                or bus[key][CONF_NUMBER] != pin
                or bus[key][CONF_INVERTED]
            ):
                raise cv.Invalid(f"{model.name} requires {key} on GPIO{pin}")
        return bus

    fv.id_declaration_match_schema(validate_bus)(config[CONF_SPI_ID])
