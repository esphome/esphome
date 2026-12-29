"""Compile the model loader's file and HTTP readers on the host."""

import esphome.config_validation as cv
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = ["host"]
    # The download test fakes the response only, so it needs the real client base classes
    manifest.auto_load = ["http_request"]
    manifest.config_schema = cv.Schema({})
    manifest.multi_conf = False

    async def to_code_testing(config) -> None:
        return None

    manifest.to_code = to_code_testing
