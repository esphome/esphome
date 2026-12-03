import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config):
        # The gamma LUT API is behind this define; the tuya light tests set their own tables
        cg.add_define("USE_LIGHT_GAMMA_LUT")

    manifest.to_code = to_code_testing
