from typing import Final

import esphome.codegen as cg

BOOTLOADER_MCUBOOT = "mcuboot"

KEY_BOOTLOADER: Final = "bootloader"
KEY_EXTRA_BUILD_FILES: Final = "extra_build_files"
KEY_OVERLAY: Final = "overlay"
KEY_OVERLAY_BUILDER: Final = "overlay_builder"
KEY_PM_STATIC: Final = "pm_static"
KEY_KCONFIG: Final = "kconfig"
KEY_PRJ_CONF: Final = "prj_conf"
KEY_ZEPHYR = "zephyr"
KEY_BOARD: Final = "board"
KEY_SYSBUILD: Final = "sysbuild"
KEY_SYSBUILD_CONF: Final = "sysbuild_conf"
KEY_VARIANT_RESOLVED: Final = "variant_resolved"
KEY_BOARD_EDT_CACHE: Final = "board_edt_cache"
KEY_BOARD_LOOKUP_CACHE: Final = "board_lookup_cache"

# `framework: version: recommended`, the same as leaving `version:` out
VERSION_RECOMMENDED: Final = "recommended"

zephyr_ns = cg.esphome_ns.namespace("zephyr")
