from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The total daily energy sensor builds against the sensor and time components.
    manifest.dependencies = manifest.dependencies + ["sensor", "time"]
