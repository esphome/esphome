from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Reading the reports does not need the USB host, which only exists on an ESP32
    manifest.dependencies = []
    manifest.auto_load = []
