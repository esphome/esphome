"""Builds the time_based cover platform for its C++ unit tests."""

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # new_cover() emits it in real builds; setup() restores the state
        cg.add_define("USE_COVER_PREFERENCES")

    manifest.to_code = to_code_testing
