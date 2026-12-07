import esphome.codegen as cg
from esphome.components import esp32, storage
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_SIZE
from esphome.core import CORE, EsphomeError
from esphome.coroutine import CoroPriority, coroutine_with_priority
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
    # The label is written into the partition table CSV, which splits on commas, strips spaces and skips "#" lines.
    # ESP-IDF stops a label at a null byte.
    if (
        value != value.strip()
        or value.startswith("#")
        or any(c == "," or ord(c) < 0x20 for c in value)
    ):
        raise cv.Invalid(
            "A partition label cannot contain a comma or a control character, start with '#', or start or end with a "
            "space"
        )
    return value


def _validate_partition_name(value: str) -> str:
    if value in esp32.RESERVED_PARTITION_NAMES:
        raise cv.Invalid(f"Partition '{value}' is used by the system")
    return value


CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(InternalFlash).extend(
        {
            cv.Optional(CONF_PARTITION, default="storage"): cv.All(
                cv.string_strict,
                cv.Length(min=1),
                cv.ByteLength(max=16),
                _validate_label,
                _validate_partition_name,
            ),
            cv.Optional(CONF_SIZE): cv.All(
                storage.storage_size_range(min_size=2 * FLASH_SECTOR_SIZE),
                _validate_size,
            ),
        }
    ),
    cv.only_on_esp32,
)


FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain="storage",
    platform="internal_flash",
    keys=(CONF_PARTITION,),
    message="Partition '{partition}' is used by more than one platform: internal_flash",
)


@coroutine_with_priority(CoroPriority.FINAL)
async def _check_partition_exists(label: str) -> None:
    labels = esp32.partition_table_labels()
    if labels is not None and label not in labels:
        raise EsphomeError(
            f"internal_flash: Partition '{label}' is not in the partition table. Set '{CONF_SIZE}' to add it, or "
            "list it under 'partitions' in 'esp32'."
        )


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID], config[CONF_PARTITION])
    await cg.register_component(var, config)
    if "ota" in CORE.loaded_integrations:
        from esphome.components import ota

        ota.request_partition_table_callback()
    if (size := config.get(CONF_SIZE)) is not None:
        try:
            esp32.add_partition(config[CONF_PARTITION], "data", "undefined", size)
        except ValueError as err:
            raise EsphomeError(
                f"internal_flash: {err} Remove '{CONF_SIZE}' to use the existing partition."
            ) from err
    else:
        CORE.add_job(_check_partition_exists, config[CONF_PARTITION])
