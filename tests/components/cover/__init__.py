import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Platforms such as apc_proteous restore unconditionally; new_cover() emits it in real builds
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_COVER_PREFERENCES")

    manifest.to_code = to_code_testing
