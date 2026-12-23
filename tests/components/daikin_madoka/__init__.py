from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Use the climate types without a BLE stack.
    manifest.dependencies = [*manifest.dependencies, "climate"]
