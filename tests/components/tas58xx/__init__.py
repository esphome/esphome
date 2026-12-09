import esphome.codegen as cg
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Both models, the raw biquad code and the EQ mode switch, so the tests can build each model's amplifier.
    manifest.dependencies = manifest.dependencies + ["audio_dac", "i2c", "switch"]

    async def to_code(config: ConfigType) -> None:
        cg.add_define("USE_TAS58XX_TAS5805M")
        cg.add_define("USE_TAS58XX_TAS5825M")
        cg.add_define("USE_TAS58XX_RAW_BIQUADS")
        # No switch is configured: count one to emit USE_SWITCH for the EQ mode switch code
        CORE.platform_counts["switch"] += 1
        cg.add_define("USE_TAS58XX_EQ_MODE")

    manifest.to_code = to_code
