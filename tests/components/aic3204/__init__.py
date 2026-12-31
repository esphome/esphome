import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_AIC3204_EQUALIZER")

    manifest.to_code = to_code_testing
    # The driver lives in the audio_dac platform, so pull in what it builds against
    manifest.dependencies = manifest.dependencies + ["audio_dac", "i2c"]
