"""Builds the current_based cover platform for its C++ unit tests."""

from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The cover header includes the sensor header
    manifest.dependencies = manifest.dependencies + ["sensor"]
