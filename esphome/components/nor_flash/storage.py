from esphome import pins
import esphome.codegen as cg
from esphome.components import spi, storage
import esphome.config_validation as cv
from esphome.const import CONF_DATA_RATE, CONF_ID, CONF_OFFSET, CONF_SIZE
from esphome.core import CORE
from esphome.types import ConfigType

from . import register_partition

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["spi"]

CONF_HOLD_PIN = "hold_pin"
CONF_PARTITIONS = "partitions"
CONF_WP_PIN = "wp_pin"

# The chip's erase unit, which is one block
SECTOR_SIZE = 4096
# Three address bytes reach 16 MiB
MAX_ADDRESS = 16 * 1024 * 1024

nor_flash_ns = cg.esphome_ns.namespace("nor_flash")
NorFlash = nor_flash_ns.class_(
    "NorFlash", storage.BlockDevice, cg.Component, spi.SPIDevice
)
NorFlashPartition = nor_flash_ns.class_("NorFlashPartition", storage.BlockDevice)

PARTITION_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.declare_id(NorFlashPartition),
        # 0, or a size such as 4MB; it follows the previous partition when left out
        cv.Optional(CONF_OFFSET): cv.Any(
            cv.All(cv.int_, cv.one_of(0)), storage.storage_size
        ),
        # The last partition runs to the end of the chip when left out
        cv.Optional(CONF_SIZE): storage.storage_size,
    }
)


def check_spi_mode(config: ConfigType) -> ConfigType:
    """NOR flash chips sample on the rising clock edge, so only modes 0 and 3 work."""
    mode = config.get(spi.CONF_SPI_MODE)
    if mode is not None and str(mode) not in ("MODE0", "MODE3", "0", "3"):
        raise cv.Invalid("NOR flash chips need SPI mode 0 or 3", [spi.CONF_SPI_MODE])
    return config


def validate_partitions(config: ConfigType) -> ConfigType:
    """Check that the partitions are sector aligned, in order and apart, and give each its offset."""
    end = 0
    open_index = None
    for index, partition in enumerate(config.get(CONF_PARTITIONS, ())):
        path = [CONF_PARTITIONS, index]
        if open_index is not None:
            raise cv.Invalid(
                "Only the last partition can leave out its size",
                [CONF_PARTITIONS, open_index],
            )
        offset = partition.setdefault(CONF_OFFSET, end)
        if offset % SECTOR_SIZE:
            raise cv.Invalid(
                f"The offset must be a multiple of {SECTOR_SIZE} bytes",
                path + [CONF_OFFSET],
            )
        if offset < end:
            raise cv.Invalid(
                "Partitions must be listed in order and must not overlap",
                path + [CONF_OFFSET],
            )
        if (size := partition.get(CONF_SIZE)) is None:
            if offset >= MAX_ADDRESS:
                raise cv.Invalid(
                    "The offset must be below 16 MiB", path + [CONF_OFFSET]
                )
            open_index = index
            continue
        if size % SECTOR_SIZE:
            raise cv.Invalid(
                f"The size must be a multiple of {SECTOR_SIZE} bytes",
                path + [CONF_SIZE],
            )
        end = offset + size
        if end > MAX_ADDRESS:
            raise cv.Invalid("The partition must end within 16 MiB", path)
    return config


CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(NorFlash)
    .extend(
        {
            # Held high, so that the chip is not write protected or paused
            cv.Optional(CONF_WP_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_HOLD_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_PARTITIONS): cv.ensure_list(PARTITION_SCHEMA),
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
    validate_partitions,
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
    for partition in config.get(CONF_PARTITIONS, ()):
        part = cg.new_Pvariable(
            partition[CONF_ID],
            var,
            partition[CONF_OFFSET] // SECTOR_SIZE,
            partition.get(CONF_SIZE, 0) // SECTOR_SIZE,
        )
        cg.add(register_partition(var, part))
    if CORE.is_nrf52:
        from esphome.components.zephyr import zephyr_add_prj_conf

        # A board's own QSPI flash driver would keep the QSPI block, and the pins, after it fails to find its chip
        zephyr_add_prj_conf("NORDIC_QSPI_NOR", False)
