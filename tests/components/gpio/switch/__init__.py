import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The gtest binary has no YAML switch to emit this define, so define it here.
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_GPIO_SWITCH_INTERLOCK")

    manifest.to_code = to_code_testing
