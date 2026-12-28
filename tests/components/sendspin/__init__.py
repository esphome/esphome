"""Build only the header-only buffer size helpers of the sendspin media source on the host."""

import esphome.config_validation as cv
from esphome.loader import FileResource
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The hub and media source need sendspin-cpp and ESP-IDF; the tests use buffer_check.h and AudioStreamInfo
    manifest.dependencies = ["audio"]
    manifest.auto_load = []
    manifest.resources = [
        FileResource("esphome.components.sendspin", "media_source/buffer_check.h")
    ]
    manifest.multi_conf = False
    manifest.config_schema = cv.Schema({})
    manifest.final_validate_schema = None
