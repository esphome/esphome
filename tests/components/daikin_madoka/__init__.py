"""Exercise the ESP32 Madoka driver on the host with a simulated BLE client."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = [*manifest.dependencies, "climate", "number"]
    manifest.config_schema = cv.Schema({})

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_build_flag(f"-I{CORE.relative_src_path('daikin_madoka', '__sdk')}")
        cg.add_define("USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS")
        cg.add_define("USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES")
        cg.add_define("USE_DAIKIN_MADOKA_TARGETS")

    manifest.to_code = to_code_testing
