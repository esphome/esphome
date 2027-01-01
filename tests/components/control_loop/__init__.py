from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # control_loop.h includes the sensor and output headers; the test build has neither component.
    manifest.dependencies = manifest.dependencies + ["sensor", "output"]
