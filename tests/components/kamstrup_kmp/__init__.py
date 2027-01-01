from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Only the sensor platform declares what the component's header includes
    manifest.dependencies = manifest.dependencies + ["sensor", "uart"]
