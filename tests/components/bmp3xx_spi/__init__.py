from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Pull in what the SPI driver and the base driver it wraps build against.
    manifest.dependencies = manifest.dependencies + ["bmp3xx_base", "sensor", "spi"]
