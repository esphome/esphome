from dataclasses import dataclass, field
from pathlib import Path

import esphome.codegen as cg
from esphome.components import esp32, filesystem
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    EsphomeError,
    core_data_accessor,
    coroutine_with_priority,
)
from esphome.types import ConfigType

from . import DOMAIN

CODEOWNERS = ["@clydebarrow"]

fatfs_ns = cg.esphome_ns.namespace("fatfs")
FatFs = fatfs_ns.class_("FatFs", filesystem.Filesystem)

CONF_EXFAT = "exfat"


def _validate_exfat(config: ConfigType) -> ConfigType:
    if config[CONF_EXFAT] and not CORE.using_toolchain_esp_idf:
        raise cv.Invalid("exFAT needs 'toolchain: esp-idf'", path=[CONF_EXFAT])
    return config


CONFIG_SCHEMA = cv.All(
    filesystem.filesystem_schema(FatFs).extend(
        {cv.Optional(CONF_EXFAT, default=False): cv.boolean}
    ),
    cv.only_on_esp32,
    _validate_exfat,
)


def _final_validate(config: ConfigType) -> None:
    filesystem.final_validate_filesystem(config)
    if config[CONF_EXFAT] and esp32.configured_idf_component(DOMAIN) is not None:
        raise cv.Invalid(
            "exFAT needs the 'fatfs' component of ESP-IDF; remove it from 'components' of the framework",
            path=[CONF_EXFAT],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


@dataclass
class FatfsData:
    filesystems: list[ID] = field(default_factory=list)
    exfat: bool = False


_get_data = core_data_accessor(DOMAIN, FatfsData)


@coroutine_with_priority(CoroPriority.FINAL)
async def _set_lock_count() -> None:
    # FatFs refuses a second writer of a file, and removing or renaming an open file, only with one lock
    # entry per open file and directory on all its drives
    count = sum(sum(filesystem.pool_sizes(fs_id)) for fs_id in _get_data().filesystems)
    esp32.add_idf_sdkconfig_option("CONFIG_FATFS_FS_LOCK", count)


@coroutine_with_priority(CoroPriority.FINAL)
async def _check_long_file_names() -> None:
    if esp32.is_idf_sdkconfig_option_enabled("CONFIG_FATFS_LFN_NONE"):
        raise EsphomeError(
            f"'{CONF_EXFAT}' needs long file names; remove CONFIG_FATFS_LFN_NONE from sdkconfig_options"
        )


async def to_code(config: ConfigType) -> None:
    esp32.require_fatfs()
    # Use ESPHome's time zone for file times; see __wrap_get_fattime() in fatfs.cpp
    cg.add_build_flag("-Wl,--wrap=get_fattime")
    var = await filesystem.new_filesystem(config)
    await cg.register_component(var, config)
    if config[CONF_EXFAT]:
        cg.add(var.set_exfat(True))
    data = _get_data()
    if not data.filesystems:
        CORE.add_job(_set_lock_count)
    data.filesystems.append(config[CONF_ID])
    if config[CONF_EXFAT] and not data.exfat:
        data.exfat = True
        # The exFAT code in ff.c does not compile without this option
        esp32.add_idf_sdkconfig_option("CONFIG_FATFS_USE_LABEL", True)
        CORE.add_job(_check_long_file_names)
        # ESP-IDF has no option for exFAT, so the build uses a changed copy of its fatfs component. ESP-IDF may not be
        # installed yet, so CMake makes the copy
        esp32.add_extra_build_file(
            "exfat/fatfs/CMakeLists.txt", Path(__file__).parent / "exfat.cmake"
        )
        esp32.add_idf_component(
            name="fatfs", path=str(CORE.relative_build_path("exfat", "fatfs"))
        )
