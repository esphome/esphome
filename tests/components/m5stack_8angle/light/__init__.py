from tests.testing_helpers import ComponentManifestOverride

import esphome.codegen as cg
from esphome.types import ConfigType


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_M5STACK_8ANGLE_VIRTUAL_LIGHTS")
        cg.add_define("USE_LIGHT_BRIGHTNESS")

    manifest.to_code = to_code_testing
