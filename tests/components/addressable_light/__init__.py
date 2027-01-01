import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # The tests attach effects with add_effects()
        cg.add_define("USE_LIGHT_EFFECTS")
        cg.add_define("USE_LIGHT_BRIGHTNESS")

    manifest.to_code = to_code_testing
    manifest.dependencies = manifest.dependencies + ["display", "light"]
