import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The gtest binary has no YAML switch to emit these defines, so define them here.
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_SWITCH_STORAGE")
        cg.add_define("USE_SWITCH_PREFERENCES")

    manifest.to_code = to_code_testing
