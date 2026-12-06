import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config):
        # The accessor that splits each LED's level with the global brightness
        cg.add_define("USE_SPI_LED_STRIP_GLOBAL_BRIGHTNESS")
        # The gamma table the corrections in the tests use
        cg.add_define("USE_LIGHT_GAMMA_LUT")

    manifest.to_code = to_code_testing
    manifest.dependencies = manifest.dependencies + ["light"]
