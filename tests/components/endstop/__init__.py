from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The cover lives in a platform file, so pull in what it builds against.
    manifest.dependencies = manifest.dependencies + ["binary_sensor", "cover"]
