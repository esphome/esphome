import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # The network list builds on the shared entry, which needs one Improv transport
        cg.add_define("USE_IMPROV_BLE")

    manifest.to_code = to_code_testing
