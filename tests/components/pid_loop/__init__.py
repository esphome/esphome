from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The platform's classes derive from the control_loop hub, which includes the sensor and output headers.
    manifest.dependencies = manifest.dependencies + ["control_loop", "sensor", "output"]
