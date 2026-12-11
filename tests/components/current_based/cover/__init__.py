"""Builds the current_based cover platform for its C++ unit tests."""

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The cover header includes the sensor header
    manifest.dependencies = manifest.dependencies + ["sensor"]

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_CURRENT_BASED_MALFUNCTION_TRIGGER")

    manifest.to_code = to_code_testing
