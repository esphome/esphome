import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # ClimateIR derives from climate::Climate without declaring it as a dependency.
    manifest.dependencies = manifest.dependencies + ["climate"]

    # ClimateIR::setup() always restores; new_climate() emits this in real builds
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_CLIMATE_PREFERENCES")

    manifest.to_code = to_code_testing
