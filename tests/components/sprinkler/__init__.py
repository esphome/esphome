import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # Room for the one other controller the shared pump test links
        cg.add_define("SPRINKLER_OTHER_CONTROLLER_COUNT", 1)

    manifest.to_code = to_code_testing
