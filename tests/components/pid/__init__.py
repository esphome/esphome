import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config):
        # test_presets.cpp builds controllers with presets
        cg.add_define("USE_PID_PRESETS")

    manifest.to_code = to_code_testing
    manifest.dependencies = manifest.dependencies + ["climate", "output", "sensor"]
