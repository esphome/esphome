from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Exercise ClimateCall validation without a BLE stack.
    manifest.dependencies = [*manifest.dependencies, "climate"]
