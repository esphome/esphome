from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The I2C variant builds on the shared as3935 driver.
    manifest.dependencies = manifest.dependencies + ["as3935", "i2c"]
