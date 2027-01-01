import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # Set by the sensors in a real configuration
        cg.add_define("USE_MOTION_DATA_PUBLISHER")
        cg.add_define("USE_MOTION_TEMPERATURE_PUBLISHER")

    manifest.to_code = to_code_testing
    # icm426xx declares i2c on its motion platform, which the harness does not walk
    manifest.dependencies = manifest.dependencies + ["i2c", "motion"]
