import esphome.codegen as cg
from esphome.components import storage
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_SIZE
from esphome.core import CORE
from esphome.types import ConfigType

swapdisk_ns = cg.esphome_ns.namespace("swapdisk")
SwapDisk = swapdisk_ns.class_("SwapDisk", storage.BlockDevice, cg.Component)
CONF_NOINIT = "noinit"


def _validate(config: ConfigType) -> ConfigType:
    if config[CONF_NOINIT] and not CORE.is_esp32:
        raise cv.Invalid("noinit is ESP32 only")
    if config[CONF_SIZE] % 512 or config[CONF_SIZE] < 9 * 512:
        raise cv.Invalid(
            "size must be a multiple of 512, at least 4608 (fakefs needs 9 blocks)"
        )
    return config


CONFIG_SCHEMA = cv.All(
    storage.block_device_schema(SwapDisk).extend(
        {
            cv.Required(CONF_SIZE): storage.storage_size,
            cv.Optional(CONF_NOINIT, default=False): cv.boolean,
        }
    ),
    _validate,
)


async def to_code(config: ConfigType) -> None:
    size = config[CONF_SIZE]
    noinit = config[CONF_NOINIT]
    if noinit:
        cg.add_define("SWAPDISK_NOINIT_SIZE", size)
    var = cg.new_Pvariable(config[CONF_ID], 512, size // 512, noinit)
    await cg.register_component(var, config)
