from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The driver lives in the sensor platform.
    manifest.dependencies = manifest.dependencies + [
        "i2c",
        "sensor",
        "sensirion_common",
    ]
