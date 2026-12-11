import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: object) -> None:
        # The tests cover restoring the average after a reboot
        cg.add_define("USE_EXPONENTIAL_MOVING_AVERAGE_PREFERENCES")

    manifest.to_code = to_code_testing
