"""Compile only the pixel conversion for the host: it needs neither TFLite nor the runtime."""

import esphome.config_validation as cv
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = ["host"]
    manifest.auto_load = []
    manifest.config_schema = cv.Schema({})
    # A multi_conf component gets an empty list in the test build
    manifest.multi_conf = False
