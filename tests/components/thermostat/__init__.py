import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = manifest.dependencies + ["climate", "sensor"]

    # The preset tests set presets and a temperature change automation from C++,
    # so compile in the code that codegen would enable for them.
    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_THERMOSTAT_PRESETS")
        cg.add_define("USE_THERMOSTAT_TEMPERATURE_CHANGE_TRIGGER")

    manifest.to_code = to_code_testing
