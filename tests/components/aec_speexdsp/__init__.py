from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The host tests exercise the DSP without the ESP32 I2S driver.
    manifest.dependencies = []
