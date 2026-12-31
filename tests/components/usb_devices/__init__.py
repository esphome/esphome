"""Test only the descriptor parsing, which builds without the ESP32 USB Host stack."""

from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = []
