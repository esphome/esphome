import esphome.codegen as cg
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Both models, the raw biquad code, the activate and EQ mode switches and the mixer select, so the tests can build
    # each model's amplifier.
    manifest.dependencies = manifest.dependencies + [
        "audio_dac",
        "i2c",
        "select",
        "switch",
    ]

    async def to_code(config: ConfigType) -> None:
        cg.add_define("USE_TAS58XX_TAS5805M")
        cg.add_define("USE_TAS58XX_TAS5825M")
        cg.add_define("USE_TAS58XX_RAW_BIQUADS")
        cg.add_define("USE_TAS58XX_EQ_MODE")
        # No select or switch is configured: count one of each to emit USE_SELECT and USE_SWITCH
        CORE.platform_counts["select"] += 1
        CORE.platform_counts["switch"] += 1

    manifest.to_code = to_code
