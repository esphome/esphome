"""Run loopback with the speaker tests' FreeRTOS queue."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = ["speaker", "microphone"]
    manifest.config_schema = cv.Schema({})

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_build_flag(f"-I{CORE.relative_src_path('loopback', '__sdk')}")
        cg.add_define("LOOPBACK_MERGED_COUNT", 2)

    manifest.to_code = to_code_testing
