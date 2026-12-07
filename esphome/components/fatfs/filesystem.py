from dataclasses import dataclass, field

import esphome.codegen as cg
from esphome.components import esp32, filesystem
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    core_data_accessor,
    coroutine_with_priority,
)
from esphome.types import ConfigType

from . import DOMAIN

CODEOWNERS = ["@clydebarrow"]

fatfs_ns = cg.esphome_ns.namespace("fatfs")
FatFs = fatfs_ns.class_("FatFs", filesystem.Filesystem)

CONFIG_SCHEMA = cv.All(filesystem.filesystem_schema(FatFs), cv.only_on_esp32)
FINAL_VALIDATE_SCHEMA = filesystem.final_validate_filesystem


@dataclass
class FatfsData:
    filesystems: list[ID] = field(default_factory=list)


_get_data = core_data_accessor(DOMAIN, FatfsData)


@coroutine_with_priority(CoroPriority.FINAL)
async def _set_lock_count() -> None:
    # FatFs refuses a second writer of a file, and removing or renaming an open file, only with one lock
    # entry per open file and directory on all its drives
    count = sum(sum(filesystem.pool_sizes(fs_id)) for fs_id in _get_data().filesystems)
    esp32.add_idf_sdkconfig_option("CONFIG_FATFS_FS_LOCK", count)


async def to_code(config: ConfigType) -> None:
    esp32.require_fatfs()
    # Use ESPHome's time zone for file times; see __wrap_get_fattime() in fatfs.cpp
    cg.add_build_flag("-Wl,--wrap=get_fattime")
    var = await filesystem.new_filesystem(config)
    await cg.register_component(var, config)
    filesystems = _get_data().filesystems
    if not filesystems:
        CORE.add_job(_set_lock_count)
    filesystems.append(config[CONF_ID])
