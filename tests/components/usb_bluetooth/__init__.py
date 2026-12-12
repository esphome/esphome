from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The unit tests cover hci.h, which needs neither a USB host nor an ESP32
    manifest.dependencies = []
    manifest.auto_load = []
