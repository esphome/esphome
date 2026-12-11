from esphome import pins
import esphome.codegen as cg
from esphome.components import spi, storage
import esphome.config_validation as cv
from esphome.const import CONF_DATA_RATE, CONF_ID
from esphome.core import CORE
from esphome.types import ConfigType

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["spi"]

CONF_HOLD_PIN = "hold_pin"
CONF_WP_PIN = "wp_pin"

nor_flash_ns = cg.esphome_ns.namespace("nor_flash")
NorFlash = nor_flash_ns.class_(
    "NorFlash", storage.BlockDevice, cg.Component, spi.SPIDevice
)


def check_spi_mode(config: ConfigType) -> ConfigType:
    """NOR flash chips sample on the rising clock edge, so only modes 0 and 3 work."""
    mode = config.get(spi.CONF_SPI_MODE)
    if mode is not None and str(mode) not in ("MODE0", "MODE3", "0", "3"):
        raise cv.Invalid("NOR flash chips need SPI mode 0 or 3", [spi.CONF_SPI_MODE])
    return config


CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(NorFlash)
    .extend(
        {
            # Held high, so that the chip is not write protected or paused
            cv.Optional(CONF_WP_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_HOLD_PIN): pins.gpio_output_pin_schema,
        }
    )
    .extend(spi.spi_device_schema(cs_pin_required=True))
    .extend(
        {
            # ESP-IDF's full-duplex limit on GPIO matrix pins is below 40 MHz;
            # every nRF52 hardware SPI interface can run at 8 MHz
            cv.SplitDefault(
                CONF_DATA_RATE,
                esp32="20MHz",
                esp8266="20MHz",
                rp2="20MHz",
                nrf52="8MHz",
            ): spi.SPI_DATA_RATE_SCHEMA,
        }
    ),
    check_spi_mode,
)

FINAL_VALIDATE_SCHEMA = spi.final_validate_device_schema(
    "nor_flash", require_mosi=True, require_miso=True
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await spi.register_spi_device(var, config)
    await cg.add_pin(var.set_wp_pin, config.get(CONF_WP_PIN))
    await cg.add_pin(var.set_hold_pin, config.get(CONF_HOLD_PIN))
    if CORE.is_nrf52:
        from esphome.components.zephyr import zephyr_add_prj_conf

        # A board's own QSPI flash driver would keep the QSPI block, and the pins, after it fails to find its chip
        zephyr_add_prj_conf("NORDIC_QSPI_NOR", False)
