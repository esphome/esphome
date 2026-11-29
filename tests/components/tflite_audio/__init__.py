"""Host tests cover the detection window, which is plain C++."""

import esphome.config_validation as cv
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = ["host"]
    manifest.auto_load = []
    manifest.config_schema = cv.Schema({})
    # A multi_conf component gets an empty list in the test build, so to_code would not run
    manifest.multi_conf = False

    async def to_code_testing(config: ConfigType) -> None:
        pass

    manifest.to_code = to_code_testing
