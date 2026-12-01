import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config):
        # The light's gamma table, which the tuya light tests correct and uncorrect through
        cg.add_define("USE_LIGHT_GAMMA_LUT")

    manifest.to_code = to_code_testing
