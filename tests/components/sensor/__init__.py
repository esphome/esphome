from pathlib import Path

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride, add_define_with_own_sources


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # filter.cpp only compiles with the define the real to_code emits for configured filters
        cg.add_define("USE_SENSOR_FILTER")

    manifest.to_code = to_code_testing
    # value_dispatch_test.cpp stands in for both generated functions
    for define in ("USE_SENSOR_VALUE_DISPATCH", "USE_SENSOR_RAW_DISPATCH"):
        add_define_with_own_sources(manifest, Path(__file__).parent, define)
