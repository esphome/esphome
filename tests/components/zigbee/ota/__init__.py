from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Builds the zigbee OTA platform's sources; the host OTA backend needs md5.
    manifest.dependencies = manifest.dependencies + ["md5"]
