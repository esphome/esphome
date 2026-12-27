"""Build only the header-only buffer size helpers of the sendspin media source on the host."""

from pathlib import Path

import esphome.codegen as cg
import esphome.components.sendspin as sendspin_component
import esphome.config_validation as cv
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The hub and media source need sendspin-cpp and ESP-IDF; the tests use only buffer_check.h
    manifest.dependencies = []
    manifest.auto_load = []
    manifest.resources = []
    manifest.multi_conf = False
    manifest.config_schema = cv.Schema({})
    manifest.final_validate_schema = None

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_build_flag(
            f"-I{Path(sendspin_component.__file__).parent / 'media_source'}"
        )

    manifest.to_code = to_code_testing
