"""Builds the endstop cover platform for its C++ unit tests."""

from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The cover header includes the binary_sensor header
    manifest.dependencies = manifest.dependencies + ["binary_sensor"]
