import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # One empty config entry so to_code runs and compiles the sensor and status entity paths.
    manifest.multi_conf = False
    manifest.dependencies = manifest.dependencies + ["i2c", "sensor", "text_sensor"]

    async def to_code(config: ConfigType) -> None:
        cg.add_define("USE_SENSOR")
        cg.add_define("USE_TEXT_SENSOR")
        cg.add_define("USE_AXP2101_SENSOR")
        cg.add_define("USE_AXP2101_STATUS_PUBLISHER")

    manifest.to_code = to_code
