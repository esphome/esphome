from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The test drives the hub directly, so pull in what it builds against.
    manifest.dependencies = manifest.dependencies + ["i2c"]
