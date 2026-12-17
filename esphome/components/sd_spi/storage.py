from esphome import pins
import esphome.codegen as cg
from esphome.components import spi, storage
import esphome.config_validation as cv
from esphome.const import CONF_DATA_RATE, CONF_ID
from esphome.types import ConfigType

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["spi"]

CONF_CARD_DETECT_PIN = "card_detect_pin"
CONF_WRITE_CACHE = "write_cache"

SECTOR_SIZE = 512
# The default speed; a faster clock needs the card switched to high speed, which the driver does not do
MAX_DATA_RATE = 25e6


def whole_sectors(value: int) -> int:
    """Validate that a size is a whole number of sectors."""
    if value % SECTOR_SIZE:
        raise cv.Invalid(f"The size must be a multiple of {SECTOR_SIZE} bytes")
    return value


def max_data_rate(value: float) -> float:
    """Validate that a data rate is within the default speed of an SD card."""
    if value > MAX_DATA_RATE:
        raise cv.Invalid("An SD card in SPI mode runs at no more than 25MHz")
    return value


def check_spi_mode(config: ConfigType) -> ConfigType:
    """SD cards sample data on the rising clock edge, which SPI modes 0 and 3 have."""
    mode = config.get(spi.CONF_SPI_MODE)
    if mode is not None and str(mode) not in ("MODE0", "MODE3", "0", "3"):
        raise cv.Invalid("SD cards need SPI mode 0 or 3", [spi.CONF_SPI_MODE])
    return config


sd_spi_ns = cg.esphome_ns.namespace("sd_spi")
SdSpi = sd_spi_ns.class_("SdSpi", storage.BlockDevice, cg.Component, spi.SPIDevice)

CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(SdSpi)
    .extend(
        {
            cv.Optional(CONF_CARD_DETECT_PIN): pins.gpio_input_pin_schema,
            # Whole sectors, at least two so that single sector writes are cached
            cv.Optional(CONF_WRITE_CACHE): cv.All(
                storage.storage_size_range(min_size=1024, max_size=65536),
                whole_sectors,
            ),
        }
    )
    .extend(spi.spi_device_schema(cs_pin_required=True))
    .extend(
        {
            # The hardware SPI interface of the nRF52 runs at no more than 8 MHz
            cv.SplitDefault(
                CONF_DATA_RATE,
                esp32="20MHz",
                esp8266="20MHz",
                rp2="20MHz",
                nrf52="8MHz",
            ): cv.All(spi.SPI_DATA_RATE_SCHEMA, max_data_rate),
        }
    ),
    check_spi_mode,
)

FINAL_VALIDATE_SCHEMA = spi.final_validate_device_schema(
    "sd_spi", require_mosi=True, require_miso=True
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await spi.register_spi_device(var, config)
    await cg.add_pin(var.set_card_detect_pin, config.get(CONF_CARD_DETECT_PIN))
    if (write_cache := config.get(CONF_WRITE_CACHE)) is not None:
        cg.add(var.set_write_cache(write_cache // SECTOR_SIZE))
