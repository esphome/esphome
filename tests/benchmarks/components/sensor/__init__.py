from pathlib import Path

import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride, add_define_with_own_sources


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Sensor filter benchmarks need USE_SENSOR_FILTER defined.
    # We use a custom to_code instead of enable_codegen() to avoid
    # pulling in the full sensor component setup.
    async def to_code(config):
        cg.add_define("USE_SENSOR_FILTER")

    manifest.to_code = to_code
    # bench_sensor_publish.cpp stands in for both generated functions
    for define in ("USE_SENSOR_VALUE_DISPATCH", "USE_SENSOR_RAW_DISPATCH"):
        add_define_with_own_sources(manifest, Path(__file__).parent, define)
