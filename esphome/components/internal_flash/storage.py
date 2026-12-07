import esphome.codegen as cg
from esphome.components import esp32, storage
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PLATFORM, CONF_SIZE
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@clydebarrow"]

CONF_PARTITION = "partition"
FLASH_SECTOR_SIZE = 0x1000

internal_flash_ns = cg.esphome_ns.namespace("internal_flash")
InternalFlash = internal_flash_ns.class_(
    "InternalFlash", storage.BlockDevice, cg.Component
)


def _validate_size(value: int) -> int:
    if value % FLASH_SECTOR_SIZE != 0:
        raise cv.Invalid(
            f"The size must be a multiple of the flash sector size ({FLASH_SECTOR_SIZE} bytes)"
        )
    return value


def _validate_label(value: str) -> str:
    # The label is written into the partition table CSV, which splits on commas, strips spaces and skips "#" lines
    if (
        value != value.strip()
        or value.startswith("#")
        or any(c in value for c in ",\r\n")
    ):
        raise cv.Invalid(
            "A partition label cannot contain a comma or a line break, start with '#', or start or end with a space"
        )
    return value


def _validate_partition_name(config: ConfigType) -> ConfigType:
    if CONF_SIZE in config and config[CONF_PARTITION] in esp32.RESERVED_PARTITION_NAMES:
        raise cv.Invalid(
            f"Partition '{config[CONF_PARTITION]}' already exists; remove '{CONF_SIZE}' to use it",
            path=[CONF_PARTITION],
        )
    return config


CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(InternalFlash).extend(
        {
            cv.Optional(CONF_PARTITION, default="storage"): cv.All(
                cv.string_strict,
                cv.Length(min=1),
                cv.ByteLength(max=16),
                _validate_label,
            ),
            cv.Optional(CONF_SIZE): cv.All(
                storage.storage_size_range(min_size=2 * FLASH_SECTOR_SIZE),
                _validate_size,
            ),
        }
    ),
    _validate_partition_name,
    cv.only_on_esp32,
)


def _final_validate(config: ConfigType) -> ConfigType:
    users = fv.platform_entries(
        domain="storage",
        platform="internal_flash",
        match={CONF_PARTITION: config[CONF_PARTITION]},
    )
    if len(users) > 1:
        raise cv.Invalid(
            f"Partition '{config[CONF_PARTITION]}' is used by more than one {CONF_PLATFORM}: internal_flash",
            path=[CONF_PARTITION],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID], config[CONF_PARTITION])
    await cg.register_component(var, config)
    if (size := config.get(CONF_SIZE)) is not None:
        esp32.add_partition(config[CONF_PARTITION], "data", "undefined", size)
