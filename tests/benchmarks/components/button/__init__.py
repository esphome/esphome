from pathlib import Path

import esphome.codegen as cg
from esphome.const import CONF_ESPHOME, CONF_INCLUDES
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride

BENCHMARKS_DIR = Path(__file__).parent


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.enable_codegen()
    original_to_code = manifest.to_code

    async def to_code(config: ConfigType) -> None:
        await original_to_code(config)
        # bench_button.cpp defines button_press_dispatch(); only add the define when it is compiled
        if any(
            Path(p) == BENCHMARKS_DIR for p in CORE.config[CONF_ESPHOME][CONF_INCLUDES]
        ):
            cg.add_define("USE_BUTTON_PRESS_DISPATCH")

    manifest.to_code = to_code
