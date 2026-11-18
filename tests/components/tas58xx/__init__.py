import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Both models and the raw biquad code, so the tests can build each model's amplifier.
    manifest.dependencies = manifest.dependencies + ["audio_dac", "i2c"]

    async def to_code(config: ConfigType) -> None:
        cg.add_define("USE_TAS58XX_TAS5805M")
        cg.add_define("USE_TAS58XX_TAS5825M")
        cg.add_define("TAS58XX_RAW_BIQUAD_COUNT", 8)

    manifest.to_code = to_code
