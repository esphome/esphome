import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config):
        # The strip's power supply requester is behind this define
        cg.add_define("USE_POWER_SUPPLY")

    manifest.to_code = to_code_testing
    manifest.dependencies = manifest.dependencies + ["light", "power_supply"]
