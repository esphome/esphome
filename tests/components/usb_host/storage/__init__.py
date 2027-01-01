from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The SCSI part of the driver does not need the USB host, which only exists on an ESP32
    manifest.dependencies = ["storage"]
    manifest.auto_load = []
