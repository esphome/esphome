from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Exercise the reply decoder with real entities, without a BLE stack.
    manifest.dependencies = [
        *manifest.dependencies,
        "binary_sensor",
        "sensor",
        "text_sensor",
    ]
