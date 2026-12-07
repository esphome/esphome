import esphome.codegen as cg
from esphome.components.logger import request_log_listener
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code_testing(config: ConfigType) -> None:
        # filter.cpp only compiles with the define the real to_code emits for configured filters
        cg.add_define("USE_SENSOR_FILTER")
        # The SUB_SENSORS dump tests read the log through a listener
        request_log_listener()

    manifest.to_code = to_code_testing
